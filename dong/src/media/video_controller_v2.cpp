#include "video_controller_v2.hpp"
#include "video_provider_platform.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_set>

namespace dong::media {
namespace {

bool eqCI(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::string resolveMediaUrl(std::string_view resource_root, std::string_view raw) {
    if (raw.empty()) return {};
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    if (raw.empty()) return {};

    // Preserve URL schemes (http://, https://, file://, etc.)
    if (raw.find("://") != std::string_view::npos) {
        return std::string(raw);
    }
    const bool is_abs = (raw[0] == '/' || raw[0] == '\\') ||
                        (raw.size() >= 2u && raw[1] == ':');
    if (is_abs || resource_root.empty()) {
        return std::string(raw);
    }
    std::string joined(resource_root);
    if (!joined.empty() && joined.back() != '/' && joined.back() != '\\') {
        joined.push_back('/');
    }
    joined.append(raw);
    return joined;
}

std::string findVideoSrc(const dom::DOMArena& arena, DongNodeHandle video_node) {
    std::string_view attr;
    if (arena.getAttr(video_node, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &attr) == DONG_RESULT_OK &&
        !attr.empty()) {
        return std::string(attr);
    }
    // Fall back to first <source src="..."> child.
    DongNodeHandle ch = arena.firstChild(video_node);
    while (arena.isAlive(ch)) {
        if (const auto* el = arena.getElement(ch)) {
            const std::string_view tag_name = arena.atoms().resolve(el->tag);
            if (eqCI(tag_name, "source")) {
                if (arena.getAttr(ch, static_cast<DongAtomId>(dom::BuiltinAtom::Src), &attr) == DONG_RESULT_OK &&
                    !attr.empty()) {
                    return std::string(attr);
                }
            }
        }
        ch = arena.nextSibling(ch);
    }
    return {};
}

bool hasAttrCI(dom::DOMArena& arena, DongNodeHandle node, const char* name) {
    const DongAtomId atom = arena.atoms().internAsciiLower(name);
    std::string_view v;
    return arena.getAttr(node, atom, &v) == DONG_RESULT_OK;
}

std::string_view getAttrCI(dom::DOMArena& arena, DongNodeHandle node, const char* name) {
    const DongAtomId atom = arena.atoms().internAsciiLower(name);
    std::string_view v;
    if (arena.getAttr(node, atom, &v) == DONG_RESULT_OK) return v;
    return {};
}

void setAttrStr(dom::DOMArena& arena, DongNodeHandle node, const char* name, std::string_view val) {
    const DongAtomId atom = arena.atoms().intern(name);
    (void)arena.setAttr(node, atom, val);
}

void collectVideosRecursive(const dom::DOMArena& arena,
                            DongNodeHandle node,
                            std::vector<DongNodeHandle>& out) {
    if (!arena.isAlive(node)) return;
    if (const auto* el = arena.getElement(node)) {
        if (el->tag == static_cast<DongAtomId>(dom::BuiltinAtom::Video)) {
            out.push_back(node);
            return;
        }
    }
    DongNodeHandle ch = arena.firstChild(node);
    while (arena.isAlive(ch)) {
        collectVideosRecursive(arena, ch, out);
        ch = arena.nextSibling(ch);
    }
}

bool isValidProvider(const DongVideoProvider& p) noexcept {
    return p.vtable &&
           p.vtable->api_version == DONG_VIDEO_PROVIDER_API_VERSION &&
           p.vtable->open && p.vtable->close &&
           p.vtable->acquire_frame && p.vtable->release_frame;
}

} // namespace

VideoControllerV2::~VideoControllerV2() {
    reset();
}

void VideoControllerV2::setProvider(const DongVideoProvider* provider) {
    reset();
    if (provider && isValidProvider(*provider)) {
        custom_provider_ = *provider;
        has_custom_provider_ = true;
    } else {
        custom_provider_ = DongVideoProvider{nullptr, nullptr};
        has_custom_provider_ = false;
    }
}

DongVideoProvider VideoControllerV2::activeProvider() const noexcept {
    if (has_custom_provider_) return custom_provider_;
    return defaultPlatformVideoProvider();
}

void VideoControllerV2::closeStream(StreamState& st) {
    if (st.decoder && st.provider.vtable && st.provider.vtable->close) {
        st.provider.vtable->close(st.decoder);
    }
    st.decoder = nullptr;
    st.provider = DongVideoProvider{nullptr, nullptr};
    st.playing = false;
    st.ended = false;
    st.meta_ready = false;
    st.loaded_data_sent = false;
    st.error_sent = false;
    st.open_attempted = false;
    st.frame = VideoFrameSnapshot{};
}

void VideoControllerV2::reset() {
    for (auto& kv : streams_) {
        closeStream(kv.second);
    }
    streams_.clear();
}

void VideoControllerV2::syncStateAttrs(StreamState& st, dom::DOMArena& arena) {
    if (!arena.isAlive(st.node)) return;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.4f", st.current_time);
    setAttrStr(arena, st.node, "__dong_video_currentTime", buf);
    std::snprintf(buf, sizeof(buf), "%.4f", st.duration);
    setAttrStr(arena, st.node, "__dong_video_duration", buf);
    setAttrStr(arena, st.node, "__dong_video_paused", st.playing ? "0" : "1");
    setAttrStr(arena, st.node, "__dong_video_ended", st.ended ? "1" : "0");
}

bool VideoControllerV2::pullFrame(StreamState& st,
                                  uint64_t target_pts_us,
                                  dom::DOMArena& arena,
                                  MediaEventEmitFn emit_fn,
                                  void* emit_user) {
    if (!st.decoder || !st.provider.vtable || !st.provider.vtable->acquire_frame) {
        return false;
    }

    DongVideoFrameDesc desc{};
    const DongVideoResult res = st.provider.vtable->acquire_frame(st.decoder, target_pts_us, &desc);
    if (res == DONG_VIDEO_EOF) {
        if (st.loop && st.provider.vtable->seek) {
            st.current_time = 0.0;
            st.ended = false;
            (void)st.provider.vtable->seek(st.decoder, 0ULL);
            return false;
        }
        if (!st.ended) {
            st.ended = true;
            st.playing = false;
            if (st.duration > 0.0) st.current_time = st.duration;
            syncStateAttrs(st, arena);
            if (emit_fn) emit_fn(emit_user, st.node, DONG_EVT_MEDIA_ENDED, st.current_time, st.duration);
        }
        return false;
    }

    if (res != DONG_VIDEO_OK || desc.width == 0u || desc.height == 0u) {
        return false;
    }

    st.frame.width = desc.width;
    st.frame.height = desc.height;
    st.frame.format = desc.format;
    st.frame.color_space = desc.color_space;
    st.frame.color_range = desc.color_range;
    st.frame.flags = desc.flags;
    st.frame.plane_count = std::min<uint32_t>(desc.plane_count, DONG_VIDEO_MAX_PLANES);
    st.frame.pts_us = desc.pts_us;
    st.frame.external_texture = desc.external_texture;
    for (uint32_t i = 0; i < st.frame.plane_count; ++i) {
        const auto& src_p = desc.planes[i];
        auto& dst_p = st.frame.planes[i];
        dst_p.stride = src_p.stride;
        dst_p.width = src_p.width;
        dst_p.height = src_p.height;
        const size_t copy_bytes = src_p.size > 0u
                                      ? src_p.size
                                      : (static_cast<size_t>(src_p.stride) * src_p.height);
        dst_p.data.resize(copy_bytes);
        if (copy_bytes > 0u && src_p.data) {
            std::memcpy(dst_p.data.data(), src_p.data, copy_bytes);
        }
    }
    st.frame.serial++;

    if (st.provider.vtable->release_frame) {
        st.provider.vtable->release_frame(st.decoder, &desc);
    }

    if (!st.loaded_data_sent) {
        st.loaded_data_sent = true;
        if (emit_fn) {
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_LOADED_DATA, st.current_time, st.duration);
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_CAN_PLAY, st.current_time, st.duration);
        }
    }

    return true;
}

bool VideoControllerV2::openStream(StreamState& st,
                                   dom::DOMArena& arena,
                                   MediaEventEmitFn emit_fn,
                                   void* emit_user) {
    st.open_attempted = true;
    const DongVideoProvider prov = activeProvider();
    if (!isValidProvider(prov)) {
        if (!st.error_sent) {
            st.error_sent = true;
            if (emit_fn) emit_fn(emit_user, st.node, DONG_EVT_MEDIA_ERROR, 0.0, 0.0);
        }
        return false;
    }

    DongVideoDecoder* dec = nullptr;
    const DongVideoResult r = prov.vtable->open(prov.ctx, st.resolved_url.c_str(), &dec);
    if (r != DONG_VIDEO_OK || !dec) {
        if (!st.error_sent) {
            st.error_sent = true;
            if (emit_fn) emit_fn(emit_user, st.node, DONG_EVT_MEDIA_ERROR, 0.0, 0.0);
        }
        return false;
    }

    st.provider = prov;
    st.decoder = dec;
    st.current_time = 0.0;
    st.ended = false;

    if (prov.vtable->set_looping) {
        (void)prov.vtable->set_looping(dec, st.loop ? 1u : 0u);
    }
    if (prov.vtable->get_info) {
        DongVideoStreamInfo info{};
        if (prov.vtable->get_info(dec, &info) == DONG_VIDEO_OK) {
            st.info = info;
            st.duration = static_cast<double>(info.duration_us) * 1e-6;
            st.meta_ready = true;
            if (emit_fn) {
                emit_fn(emit_user, st.node, DONG_EVT_MEDIA_LOADED_METADATA, st.current_time, st.duration);
            }
        }
    }

    if (st.preload || st.autoplay) {
        // Attempt an immediate non-blocking frame pull (decoder may still be warming up on worker thread).
        (void)pullFrame(st, 0ULL, arena, emit_fn, emit_user);
    }

    if (st.autoplay) {
        st.playing = true;
        if (prov.vtable->set_paused) prov.vtable->set_paused(dec, 0u);
        if (emit_fn) {
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_PLAY, st.current_time, st.duration);
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_PLAYING, st.current_time, st.duration);
        }
    } else {
        st.playing = false;
        if (prov.vtable->set_paused) prov.vtable->set_paused(dec, 1u);
    }

    syncStateAttrs(st, arena);
    return true;
}

void VideoControllerV2::syncDom(dom::DOMArena& arena,
                                DongNodeHandle root,
                                std::string_view resource_root,
                                MediaEventEmitFn emit_fn,
                                void* emit_user) {
    std::vector<DongNodeHandle> videos;
    collectVideosRecursive(arena, root, videos);

    std::unordered_set<uint32_t> live_slots;
    live_slots.reserve(videos.size());

    for (DongNodeHandle vh : videos) {
        live_slots.insert(vh.index);
        auto& st = streams_[vh.index];
        if (st.node.index != vh.index || st.node.generation != vh.generation) {
            closeStream(st);
            st.node = vh;
        }

        st.autoplay = hasAttrCI(arena, vh, "autoplay");
        st.loop = hasAttrCI(arena, vh, "loop");
        st.muted = hasAttrCI(arena, vh, "muted");
        st.controls = hasAttrCI(arena, vh, "controls");
        const std::string_view preload_v = getAttrCI(arena, vh, "preload");
        st.preload = !eqCI(preload_v, "none");

        const std::string raw_src = findVideoSrc(arena, vh);
        const std::string resolved = resolveMediaUrl(resource_root, raw_src);

        if (resolved != st.resolved_url) {
            closeStream(st);
            st.node = vh;
            st.resolved_url = resolved;
        }

        if (!st.resolved_url.empty() && !st.decoder && !st.open_attempted) {
            (void)openStream(st, arena, emit_fn, emit_user);
        } else if (st.decoder && st.provider.vtable && st.provider.vtable->set_looping) {
            (void)st.provider.vtable->set_looping(st.decoder, st.loop ? 1u : 0u);
        }

        // Support attribute-driven commands from scripts (__dong_video_seek, __dong_video_playing).
        const std::string_view seek_req = getAttrCI(arena, vh, "__dong_video_seek");
        if (!seek_req.empty()) {
            std::string tmp(seek_req);
            char* end = nullptr;
            const double t = std::strtod(tmp.c_str(), &end);
            (void)arena.removeAttr(vh, arena.atoms().intern("__dong_video_seek"));
            if (end && end != tmp.c_str()) {
                (void)seek(vh, t, arena, emit_fn, emit_user);
            }
        }
        const std::string_view play_req = getAttrCI(arena, vh, "__dong_video_playing");
        if (!play_req.empty()) {
            const bool want_play = (play_req == "1" || eqCI(play_req, "true"));
            if (want_play != st.playing) {
                if (want_play) (void)play(vh, arena, emit_fn, emit_user);
                else (void)pause(vh, arena, emit_fn, emit_user);
            }
        }
    }

    for (auto it = streams_.begin(); it != streams_.end();) {
        if (live_slots.find(it->first) == live_slots.end()) {
            closeStream(it->second);
            it = streams_.erase(it);
        } else {
            ++it;
        }
    }
}

bool VideoControllerV2::tick(double dt_seconds,
                             dom::DOMArena& arena,
                             MediaEventEmitFn emit_fn,
                             void* emit_user) {
    if (streams_.empty()) return false;
    const double dt = std::clamp(dt_seconds, 0.0, 0.25);
    bool any_updated = false;

    for (auto& kv : streams_) {
        auto& st = kv.second;
        if (!st.decoder || !arena.isAlive(st.node)) continue;

        // If preloading paused stream hasn't got its first frame yet, keep polling until frame 0 arrives.
        if (!st.playing) {
            if (st.preload && st.frame.serial == 0u) {
                if (pullFrame(st, 0ULL, arena, emit_fn, emit_user)) {
                    syncStateAttrs(st, arena);
                    any_updated = true;
                }
            }
            continue;
        }

        if (st.ended) continue;

        st.current_time += dt;
        if (st.duration > 0.0 && st.current_time >= st.duration) {
            if (st.loop) {
                st.current_time = std::fmod(st.current_time, st.duration);
            } else {
                st.current_time = st.duration;
            }
        }

        const uint64_t target_pts_us = static_cast<uint64_t>(std::max(0.0, st.current_time) * 1e6);
        if (pullFrame(st, target_pts_us, arena, emit_fn, emit_user)) {
            any_updated = true;
        }

        if (st.last_timeupdate_emit < 0.0 ||
            std::fabs(st.current_time - st.last_timeupdate_emit) >= 0.25) {
            st.last_timeupdate_emit = st.current_time;
            syncStateAttrs(st, arena);
            if (emit_fn) {
                emit_fn(emit_user, st.node, DONG_EVT_MEDIA_TIME_UPDATE, st.current_time, st.duration);
            }
        }
    }

    return any_updated;
}

bool VideoControllerV2::play(DongNodeHandle video_node,
                             dom::DOMArena& arena,
                             MediaEventEmitFn emit_fn,
                             void* emit_user) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    auto& st = it->second;
    if (!st.decoder) return false;

    if (st.ended) {
        st.ended = false;
        st.current_time = 0.0;
        if (st.provider.vtable && st.provider.vtable->seek) {
            (void)st.provider.vtable->seek(st.decoder, 0ULL);
        }
    }
    if (!st.playing) {
        st.playing = true;
        if (st.provider.vtable && st.provider.vtable->set_paused) {
            st.provider.vtable->set_paused(st.decoder, 0u);
        }
        syncStateAttrs(st, arena);
        if (emit_fn) {
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_PLAY, st.current_time, st.duration);
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_PLAYING, st.current_time, st.duration);
        }
    }
    return true;
}

bool VideoControllerV2::pause(DongNodeHandle video_node,
                              dom::DOMArena& arena,
                              MediaEventEmitFn emit_fn,
                              void* emit_user) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    auto& st = it->second;
    if (!st.decoder) return false;

    if (st.playing) {
        st.playing = false;
        if (st.provider.vtable && st.provider.vtable->set_paused) {
            st.provider.vtable->set_paused(st.decoder, 1u);
        }
        syncStateAttrs(st, arena);
        if (emit_fn) {
            emit_fn(emit_user, st.node, DONG_EVT_MEDIA_PAUSE, st.current_time, st.duration);
        }
    }
    return true;
}

bool VideoControllerV2::togglePlayPause(DongNodeHandle video_node,
                                        dom::DOMArena& arena,
                                        MediaEventEmitFn emit_fn,
                                        void* emit_user) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    if (it->second.playing) {
        return pause(video_node, arena, emit_fn, emit_user);
    }
    return play(video_node, arena, emit_fn, emit_user);
}

bool VideoControllerV2::seek(DongNodeHandle video_node,
                             double seconds,
                             dom::DOMArena& arena,
                             MediaEventEmitFn emit_fn,
                             void* emit_user) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    auto& st = it->second;
    if (!st.decoder) return false;

    double t = std::max(0.0, seconds);
    if (st.duration > 0.0) t = std::min(t, st.duration);
    st.current_time = t;
    st.ended = false;
    st.last_timeupdate_emit = -1.0;

    if (emit_fn) {
        emit_fn(emit_user, st.node, DONG_EVT_MEDIA_SEEKING, st.current_time, st.duration);
    }
    if (st.provider.vtable && st.provider.vtable->seek) {
        (void)st.provider.vtable->seek(st.decoder, static_cast<uint64_t>(t * 1e6));
    }
    (void)pullFrame(st, static_cast<uint64_t>(t * 1e6), arena, emit_fn, emit_user);
    syncStateAttrs(st, arena);
    if (emit_fn) {
        emit_fn(emit_user, st.node, DONG_EVT_MEDIA_SEEKED, st.current_time, st.duration);
    }
    return true;
}

bool VideoControllerV2::hasPlayingStreams() const noexcept {
    for (const auto& kv : streams_) {
        const auto& st = kv.second;
        if (st.decoder && ((st.playing && !st.ended) || (st.preload && st.frame.serial == 0u))) {
            return true;
        }
    }
    return false;
}

void VideoControllerV2::activeStreamSlots(std::vector<uint32_t>& out_slots) const {
    out_slots.clear();
    out_slots.reserve(streams_.size());
    for (const auto& kv : streams_) {
        out_slots.push_back(kv.first);
    }
}

const VideoFrameSnapshot* VideoControllerV2::latestFrame(uint32_t node_slot) const noexcept {
    auto it = streams_.find(node_slot);
    if (it == streams_.end() || it->second.frame.serial == 0u ||
        it->second.frame.width == 0u || it->second.frame.height == 0u) {
        return nullptr;
    }
    return &it->second.frame;
}

bool VideoControllerV2::getPlaybackInfo(uint32_t node_slot, VideoPlaybackInfo& out_info) const noexcept {
    auto it = streams_.find(node_slot);
    if (it == streams_.end()) return false;
    const auto& st = it->second;
    out_info.video_width = st.frame.width > 0u ? st.frame.width : st.info.width;
    out_info.video_height = st.frame.height > 0u ? st.frame.height : st.info.height;
    out_info.current_time = st.current_time;
    out_info.duration = st.duration;
    out_info.paused = !st.playing;
    out_info.ended = st.ended;
    out_info.has_frame = (st.frame.serial > 0u && st.frame.width > 0u && st.frame.height > 0u);
    out_info.has_controls = st.controls;
    out_info.muted = st.muted;
    out_info.loop = st.loop;
    return true;
}

} // namespace dong::media
