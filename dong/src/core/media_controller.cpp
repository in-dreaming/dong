#include "media_controller.hpp"
#include "hit_tester.hpp"
#include "log.h"

#include "dong_platform.h"
#include "dong_gpu_driver.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace dong {

namespace {

std::string resolveVideoUrlForPlugin(const std::string& src, const std::string& resource_root) {
    if (src.empty()) return {};
    if (src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0 || src.rfind("data:", 0) == 0) {
        return {};
    }
    std::string path = src;
    if (path.rfind("file://", 0) == 0) {
        path = path.substr(std::string("file://").size());
        if (path.size() >= 3 && path[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':') {
            path.erase(path.begin());
        }
    }
    if (isAbsolutePath(path)) {
        return path;
    }
    if (!resource_root.empty()) {
        try {
            namespace fs = std::filesystem;
            fs::path resolved = fs::path(resource_root) / fs::path(path);
            return resolved.lexically_normal().string();
        } catch (...) {
        }
    }
    return path;
}

bool debug_video_enabled() {
    static int s_cached = -1;
    if (s_cached != -1) return s_cached != 0;
    const char* v = std::getenv("DONG_DEBUG_VIDEO");
    s_cached = (v && v[0] && v[0] != '0') ? 1 : 0;
    return s_cached != 0;
}

} // namespace

void EngineView::Impl::setPlugin(const dong_plugin_vtable_t* new_plugin, void* new_plugin_user) {
    plugin = new_plugin;
    plugin_user = new_plugin_user;
    if (!videoCapable()) {
        clearVideoStates();
    }
}

bool EngineView::Impl::videoCapable() const {
    return plugin &&
        (plugin->info.capabilities & DONG_PLUGIN_CAP_VIDEO) &&
        plugin->video_open && plugin->video_close && plugin->video_read_frame;
}

void EngineView::Impl::clearVideoStates() {
    for (auto& kv : video_states) {
        closeVideo(kv.second);
    }
    video_states.clear();
    video_dom_scanned = false;
    video_dom_has_any = false;
}

void EngineView::Impl::closeVideo(VideoState& vs) {
    if (vs.player && plugin && plugin->video_close) {
        plugin->video_close(plugin_user, vs.player);
    }
    vs.player = nullptr;
    vs.meta_ready = false;
    vs.loadeddata_sent = false;
    vs.playing = false;
    vs.ended = false;
    vs.errored = false;
    vs.current_pts = 0.0;
    vs.last_timeupdate_pts = 0.0;
    vs.last_resync_wall = 0.0;
    vs.last_debug_log_pts = 0.0;
    vs.last_debug_pull_wall = 0.0;
    vs.last_debug_state_wall = 0.0;
    vs.debug_frames_logged = 0;
    vs.has_frame = false;
    vs.needs_upload = false;
    vs.frame_format = DONG_VIDEO_PIXEL_FORMAT_RGBA8;
    vs.plane_data[0] = nullptr;
    vs.plane_data[1] = nullptr;
    vs.plane_data[2] = nullptr;
    vs.plane_stride[0] = 0;
    vs.plane_stride[1] = 0;
    vs.plane_stride[2] = 0;
    vs.owned_frame.clear();
    vs.frame_w = 0;
    vs.frame_h = 0;
    vs.frame_stride = 0;
    if (vs.node && !vs.node->getAttribute("__dong_video_frame").empty()) {
        vs.node->setAttribute("__dong_video_frame", "");
        invalidate(InvalidationKind::Paint, nullptr, "video_frame");
    }
}

void EngineView::Impl::dispatchMediaEvent(VideoState& vs, const char* type_name) {
    if (!type_name || !type_name[0] || !script_bridge || !script_engine || !vs.node) return;
    ensureScriptBridgeInitialized();
    uint64_t node_id = script_bridge->getNodeIdFor(vs.node);
    if (!node_id) return;
    if (!script_bridge->hasEventListeners(node_id, type_name)) return;
    const double duration = vs.meta_ready ? vs.meta.duration_seconds : 0.0;
    script_bridge->dispatchMediaEvent(node_id, type_name, vs.current_pts, duration, nullptr);
}

void EngineView::Impl::dispatchMediaError(VideoState& vs, const char* message) {
    if (!script_bridge || !script_engine || !vs.node) return;
    ensureScriptBridgeInitialized();
    uint64_t node_id = script_bridge->getNodeIdFor(vs.node);
    if (!node_id) return;
    if (!script_bridge->hasEventListeners(node_id, "error")) return;
    const double duration = vs.meta_ready ? vs.meta.duration_seconds : 0.0;
    script_bridge->dispatchMediaEvent(node_id, "error", vs.current_pts, duration, message ? message : "");
}

void EngineView::Impl::toggleVideoPlayPause(VideoState& vs, double wall_time_sec) {
    if (!vs.player) return;
    if (!vs.playing) {
        if (vs.ended && plugin && plugin->video_seek) {
            plugin->video_seek(plugin_user, vs.player, 0.0);
            vs.current_pts = 0.0;
        }
        vs.playing = true;
        vs.ended = false;
        vs.wall_clock_start = wall_time_sec;
        vs.video_time_start = vs.current_pts;
        if (vs.node) {
            vs.node->setAttribute("__dong_video_playing", "1");
            vs.node->setAttribute("__dong_video_ended", "0");
            vs.node->setAttribute("__dong_video_seeking", "0");
            vs.node->setAttribute("__dong_video_currentTime", std::to_string(vs.current_pts));
        }
        dispatchMediaEvent(vs, "play");
        dispatchMediaEvent(vs, "playing");
    } else {
        vs.playing = false;
        if (vs.node) {
            vs.node->setAttribute("__dong_video_playing", "0");
            vs.node->setAttribute("__dong_video_seeking", "0");
            vs.node->setAttribute("__dong_video_currentTime", std::to_string(vs.current_pts));
        }
        dispatchMediaEvent(vs, "pause");
    }
}

void EngineView::Impl::updateVideoFrameFromDecoded(VideoState& vs, const dong_video_frame_t& f, bool copy_frame) {
    vs.frame_format = f.format;
    vs.frame_w = f.width;
    vs.frame_h = f.height;
    vs.frame_stride = f.stride_bytes;
    vs.plane_data[0] = f.plane_data[0];
    vs.plane_data[1] = f.plane_data[1];
    vs.plane_data[2] = f.plane_data[2];
    vs.plane_stride[0] = f.plane_stride_bytes[0];
    vs.plane_stride[1] = f.plane_stride_bytes[1];
    vs.plane_stride[2] = f.plane_stride_bytes[2];

    if (!copy_frame) {
        vs.owned_frame.clear();
        return;
    }

    vs.owned_frame.clear();
    if (f.format == DONG_VIDEO_PIXEL_FORMAT_RGBA8) {
        const size_t sz = static_cast<size_t>(f.stride_bytes) * static_cast<size_t>(f.height);
        if (sz > 0 && f.data) {
            vs.owned_frame.resize(sz);
            std::memcpy(vs.owned_frame.data(), f.data, sz);
            vs.plane_data[0] = vs.owned_frame.data();
            vs.plane_stride[0] = f.stride_bytes;
            vs.plane_data[1] = nullptr;
            vs.plane_data[2] = nullptr;
            vs.plane_stride[1] = 0;
            vs.plane_stride[2] = 0;
        }
    } else if (f.format == DONG_VIDEO_PIXEL_FORMAT_YUV420P) {
        const uint32_t w = f.width;
        const uint32_t h = f.height;
        const uint32_t cw = (w + 1u) / 2u;
        const uint32_t ch = (h + 1u) / 2u;
        const size_t y_size = static_cast<size_t>(w) * static_cast<size_t>(h);
        const size_t u_size = static_cast<size_t>(cw) * static_cast<size_t>(ch);
        const size_t v_size = u_size;
        vs.owned_frame.resize(y_size + u_size + v_size);

        uint8_t* dst_y = vs.owned_frame.data();
        uint8_t* dst_u = dst_y + y_size;
        uint8_t* dst_v = dst_u + u_size;

        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(dst_y + static_cast<size_t>(y) * w,
                        f.plane_data[0] + static_cast<size_t>(y) * f.plane_stride_bytes[0],
                        w);
        }
        for (uint32_t y = 0; y < ch; ++y) {
            std::memcpy(dst_u + static_cast<size_t>(y) * cw,
                        f.plane_data[1] + static_cast<size_t>(y) * f.plane_stride_bytes[1],
                        cw);
            std::memcpy(dst_v + static_cast<size_t>(y) * cw,
                        f.plane_data[2] + static_cast<size_t>(y) * f.plane_stride_bytes[2],
                        cw);
        }

        vs.plane_data[0] = dst_y;
        vs.plane_data[1] = dst_u;
        vs.plane_data[2] = dst_v;
        vs.plane_stride[0] = w;
        vs.plane_stride[1] = cw;
        vs.plane_stride[2] = cw;
        vs.frame_stride = w;
    }
}

void EngineView::Impl::updateVideoPlayback(VideoState& vs, double wall_time_sec) {
    if (!vs.player || !plugin || !plugin->video_read_frame) {
        return;
    }

    const double target_time = vs.video_time_start + (wall_time_sec - vs.wall_clock_start);

    if (debug_video_enabled() && (wall_time_sec - vs.last_debug_state_wall) >= 1.0) {
        vs.last_debug_state_wall = wall_time_sec;
        DONG_LOG_INFO("[Video] state playing=%d ended=%d ct=%.3f target=%.3f",
                     vs.playing ? 1 : 0,
                     vs.ended ? 1 : 0,
                     vs.current_pts,
                     target_time);
    }

    static const double kResyncLagSec = ([]() {
        const char* v = std::getenv("DONG_VIDEO_RESYNC_LAG_SEC");
        if (!v || !*v) return 0.50;
        return std::atof(v);
    })();
    static const double kResyncCooldownSec = ([]() {
        const char* v = std::getenv("DONG_VIDEO_RESYNC_COOLDOWN_SEC");
        if (!v || !*v) return 0.75;
        return std::atof(v);
    })();

    const double lag = target_time - vs.current_pts;
    if (plugin->video_seek && lag > kResyncLagSec && (wall_time_sec - vs.last_resync_wall) >= kResyncCooldownSec) {
        plugin->video_seek(plugin_user, vs.player, target_time);
        vs.wall_clock_start = wall_time_sec;
        vs.video_time_start = target_time;
        vs.last_resync_wall = wall_time_sec;
    }

    static const int kMaxFramePullPerTick = ([]() {
        const char* v = std::getenv("DONG_VIDEO_MAX_PULL_PER_TICK");
        if (!v || !*v) return 8;
        return std::atoi(v);
    })();

    static const bool kCopyVideoFrames = ([]() {
        const char* v = std::getenv("DONG_VIDEO_FRAME_COPY");
        return v && (std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0);
    })();

    int pulled = 0;
    while (pulled < kMaxFramePullPerTick) {
        dong_video_frame_t frame{};
        int r = plugin->video_read_frame(plugin_user, vs.player, &frame);
        if (r == 0) {
            if (vs.loop && plugin->video_seek) {
                plugin->video_seek(plugin_user, vs.player, 0.0);
                vs.wall_clock_start = wall_time_sec;
                vs.video_time_start = 0.0;
                vs.current_pts = 0.0;
                vs.ended = false;
            } else {
                vs.playing = false;
                vs.ended = true;
                if (vs.node) {
                    vs.node->setAttribute("__dong_video_playing", "0");
                    vs.node->setAttribute("__dong_video_ended", "1");
                    vs.node->setAttribute("__dong_video_currentTime", std::to_string(vs.current_pts));
                }
                dispatchMediaEvent(vs, "ended");
            }
            return;
        }
        if (r < 0) {
            if (debug_video_enabled() && (wall_time_sec - vs.last_debug_pull_wall) >= 0.5) {
                vs.last_debug_pull_wall = wall_time_sec;
                DONG_LOG_INFO("[Video] no_new_frame ct=%.3f target=%.3f", vs.current_pts, target_time);
            }
            break;
        }

        if (frame.plane_data[0] && frame.width > 0 && frame.height > 0) {
            updateVideoFrameFromDecoded(vs, frame, kCopyVideoFrames);
            vs.current_pts = frame.pts_seconds;
            vs.has_frame = true;
            vs.needs_upload = true;
            if (vs.node) {
                vs.node->setAttribute("__dong_video_currentTime", std::to_string(vs.current_pts));
            }
            if (debug_video_enabled() && vs.debug_frames_logged < 5) {
                ++vs.debug_frames_logged;
                DONG_LOG_INFO("[Video] decoded frame #%d pts=%.3f %ux%u fmt=%d",
                             vs.debug_frames_logged,
                             frame.pts_seconds,
                             frame.width,
                             frame.height,
                             static_cast<int>(frame.format));
            }
        }

        if (frame.pts_seconds + 1e-6 >= target_time) {
            break;
        }
        ++pulled;
    }

    if (vs.current_pts - vs.last_timeupdate_pts >= 0.25) {
        vs.last_timeupdate_pts = vs.current_pts;
        dispatchMediaEvent(vs, "timeupdate");
        if (debug_video_enabled() && (vs.current_pts - vs.last_debug_log_pts >= 0.25)) {
            vs.last_debug_log_pts = vs.current_pts;
            DONG_LOG_INFO("[Video] timeupdate ct=%.3f has_frame=%d needs_upload=%d",
                         vs.current_pts, vs.has_frame ? 1 : 0, vs.needs_upload ? 1 : 0);
        }
    }
}

bool EngineView::Impl::uploadPendingVideoFrames() {
    if (!use_gpu) {
        return false;
    }
    DongGPUDriver* driver = dong_platform_get_gpu_driver(dong_platform_get());
    if (!driver) {
        return false;
    }

    bool did_upload = false;
    for (auto& kv : video_states) {
        VideoState& vs = kv.second;
        if (!vs.needs_upload || !vs.has_frame || vs.frame_key.empty()) {
            continue;
        }
        if (vs.frame_w == 0 || vs.frame_h == 0) {
            vs.needs_upload = false;
            continue;
        }

        bool ok = false;
        if (vs.frame_format == DONG_VIDEO_PIXEL_FORMAT_RGBA8) {
            const uint8_t* src = vs.plane_data[0];
            if (!src && !vs.owned_frame.empty()) {
                src = vs.owned_frame.data();
            }
            if (!src) {
                vs.needs_upload = false;
                continue;
            }
            ok = dong_gpu_update_external_image_rgba(driver, vs.frame_key.c_str(), src, vs.frame_w, vs.frame_h, vs.frame_stride) != 0;
            did_upload = did_upload || ok;
        } else if (vs.frame_format == DONG_VIDEO_PIXEL_FORMAT_YUV420P) {
            const uint8_t* y = vs.plane_data[0];
            const uint8_t* u = vs.plane_data[1];
            const uint8_t* v = vs.plane_data[2];
            if (!y || !u || !v) {
                vs.needs_upload = false;
                continue;
            }
            ok = dong_gpu_update_external_image_yuv420p(
                driver,
                vs.frame_key.c_str(),
                y,
                vs.plane_stride[0],
                u,
                vs.plane_stride[1],
                v,
                vs.plane_stride[2],
                vs.frame_w,
                vs.frame_h
            ) != 0;
            did_upload = did_upload || ok;
        } else {
            vs.needs_upload = false;
            continue;
        }

        if (ok) {
            vs.needs_upload = false;
            if (vs.node && vs.node->getAttribute("__dong_video_frame").empty()) {
                vs.node->setAttribute("__dong_video_frame", vs.frame_key);
            }
            invalidate(InvalidationKind::Paint, nullptr, "video_frame");
            if (vs.node && cached_cmd_list) {
                const uint64_t layer_id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(vs.node.get()));
                cached_cmd_list->markIsolatedLayerDirty(layer_id);
            }
        }
    }
    return did_upload;
}

void EngineView::Impl::syncVideoElements(double wall_time_sec, bool dom_tree_dirty) {
    if (!videoCapable() || !dom_manager) {
        clearVideoStates();
        return;
    }

    std::vector<dom::DOMNodePtr> nodes;
    bool need_dom_scan = dom_tree_dirty || !video_dom_scanned;
    if (need_dom_scan) {
        nodes = dom_manager->getElementsByTagName("video");
        video_dom_scanned = true;
        video_dom_has_any = !nodes.empty();
    } else if (!video_dom_has_any && video_states.empty()) {
        return;
    } else {
        nodes.reserve(video_states.size());
        for (auto& kv : video_states) {
            if (kv.second.node) {
                nodes.push_back(kv.second.node);
            }
        }
    }

    std::unordered_set<void*> live;
    for (auto& n : nodes) {
        if (!n) continue;
        live.insert(n.get());

        VideoState& vs = video_states[n.get()];
        vs.node = n;
        if (vs.frame_key.empty()) {
            vs.frame_key = "video://" + std::to_string(reinterpret_cast<uintptr_t>(n.get()));
        }

        const std::string src = n->getAttribute("src");
        const bool autoplay = n->hasAttribute("autoplay");
        const bool loop = n->hasAttribute("loop");
        const bool controls = n->hasAttribute("controls");
        bool preload = true;
        {
            std::string p = n->getAttribute("preload");
            std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (p == "none") preload = false;
        }

        if (src.empty()) {
            if (vs.player) {
                closeVideo(vs);
            }
            vs.src.clear();
            continue;
        }

        const bool need_reopen = (!vs.player || vs.src != src);
        vs.autoplay = autoplay;
        vs.loop = loop;
        vs.controls = controls;
        vs.preload = preload;

        if (need_reopen) {
            if (vs.player) {
                closeVideo(vs);
            }
            vs.src = src;
            vs.errored = false;
            vs.ended = false;
            vs.current_pts = 0.0;
            vs.loadeddata_sent = false;
            vs.last_timeupdate_pts = 0.0;
            vs.last_debug_log_pts = 0.0;
            vs.last_debug_pull_wall = 0.0;
            vs.last_debug_state_wall = 0.0;
            vs.debug_frames_logged = 0;

            const std::string resolved = resolveVideoUrlForPlugin(src, resource_root);
            if (resolved.empty()) {
                vs.errored = true;
                dispatchMediaError(vs, "unsupported/invalid video src");
                continue;
            }

            if (debug_video_enabled()) {
                DONG_LOG_INFO("[Video] open src='%s' resolved='%s' autoplay=%d loop=%d preload=%d",
                             src.c_str(),
                             resolved.c_str(),
                             vs.autoplay ? 1 : 0,
                             vs.loop ? 1 : 0,
                             vs.preload ? 1 : 0);
            }

            vs.player = plugin->video_open(plugin_user, resolved.c_str());
            if (!vs.player) {
                vs.errored = true;
                dispatchMediaError(vs, "video_open failed");
                continue;
            }

            if (plugin->video_get_metadata) {
                dong_video_metadata_t md{};
                if (plugin->video_get_metadata(plugin_user, vs.player, &md) != 0) {
                    vs.meta = md;
                    vs.meta_ready = true;
                    if (vs.node) {
                        vs.node->setAttribute("__dong_video_duration", std::to_string(vs.meta.duration_seconds));
                    }
                    dispatchMediaEvent(vs, "loadedmetadata");
                }
            }

            if (vs.preload) {
                dong_video_frame_t f{};
                int rr = plugin->video_read_frame(plugin_user, vs.player, &f);
                if (rr == 1 && f.plane_data[0] && f.width > 0 && f.height > 0) {
                    static const bool kCopyVideoFrames = ([]() {
                        const char* v = std::getenv("DONG_VIDEO_FRAME_COPY");
                        return v && (std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0);
                    })();
                    updateVideoFrameFromDecoded(vs, f, kCopyVideoFrames);
                    vs.current_pts = f.pts_seconds;
                    vs.has_frame = true;
                    vs.needs_upload = true;
                    if (vs.node) {
                        vs.node->setAttribute("__dong_video_currentTime", std::to_string(vs.current_pts));
                        vs.node->setAttribute("__dong_video_seeking", "0");
                        vs.node->setAttribute("__dong_video_ended", "0");
                    }
                    if (!vs.loadeddata_sent) {
                        vs.loadeddata_sent = true;
                        dispatchMediaEvent(vs, "loadeddata");
                        dispatchMediaEvent(vs, "canplay");
                    }
                }
            }

            if (vs.autoplay) {
                vs.playing = true;
                vs.wall_clock_start = wall_time_sec;
                vs.video_time_start = vs.current_pts;
                dispatchMediaEvent(vs, "play");
                dispatchMediaEvent(vs, "playing");
            } else {
                vs.playing = false;
            }
        }

        const std::string seek_req = n->getAttribute("__dong_video_seek");
        if (!seek_req.empty() && plugin->video_seek) {
            n->removeAttribute("__dong_video_seek");
            char* end = nullptr;
            double t = std::strtod(seek_req.c_str(), &end);
            if (end && end != seek_req.c_str()) {
                if (t < 0.0) t = 0.0;
                if (vs.meta_ready && vs.meta.duration_seconds > 0.0) {
                    t = std::min(t, vs.meta.duration_seconds);
                }
                if (vs.node) {
                    vs.node->setAttribute("__dong_video_seeking", "1");
                    vs.node->setAttribute("__dong_video_ended", "0");
                    vs.node->setAttribute("__dong_video_currentTime", std::to_string(t));
                }
                plugin->video_seek(plugin_user, vs.player, t);
                vs.current_pts = t;
                vs.video_time_start = vs.current_pts;
                vs.wall_clock_start = wall_time_sec;
                vs.ended = false;
                dispatchMediaEvent(vs, "seeking");
            }
        }

        const std::string desired_play = n->getAttribute("__dong_video_playing");
        if (!desired_play.empty()) {
            const bool want_playing = (desired_play == "1" || desired_play == "true");
            if (want_playing != vs.playing) {
                toggleVideoPlayPause(vs, wall_time_sec);
            }
        } else {
            n->setAttribute("__dong_video_playing", vs.playing ? "1" : "0");
        }

        if (vs.playing && !vs.ended) {
            updateVideoPlayback(vs, wall_time_sec);
        }

        if (!vs.has_frame && vs.node && !vs.node->getAttribute("__dong_video_frame").empty()) {
            vs.node->setAttribute("__dong_video_frame", "");
            invalidate(InvalidationKind::Paint, nullptr, "video_frame");
        }
    }

    if (need_dom_scan) {
        for (auto it = video_states.begin(); it != video_states.end();) {
            if (live.find(it->first) == live.end()) {
                closeVideo(it->second);
                it = video_states.erase(it);
            } else {
                ++it;
            }
        }
    }
}

void EngineView::Impl::tickSyncVideos(double current_time) {
    bool dom_tree_dirty = false;
    if (dom_manager) {
        auto root_for_media = dom_manager->getRoot();
        dom_tree_dirty = (root_for_media && root_for_media->isLayoutDirty());
    }
    syncVideoElements(current_time, dom_tree_dirty);
}

void EngineView::Impl::tickUploadVideoFramesIfNeeded() {
    if (!use_gpu) return;
    video_uploaded_this_tick_ = uploadPendingVideoFrames();
}

} // namespace dong
