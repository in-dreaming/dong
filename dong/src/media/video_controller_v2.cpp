#include "video_controller_v2.hpp"
#include "video_provider_platform.hpp"
#include "../../include/dong_platform.h"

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

bool startsWithCI(std::string_view s, std::string_view prefix) noexcept {
    if (s.size() < prefix.size()) return false;
    return eqCI(s.substr(0, prefix.size()), prefix);
}

bool isNetworkUrl(std::string_view url) noexcept {
    return startsWithCI(url, "http://") ||
           startsWithCI(url, "https://") ||
           startsWithCI(url, "rtsp://") ||
           startsWithCI(url, "rtsps://");
}

bool isCustomVfsScheme(std::string_view url) noexcept {
    return startsWithCI(url, "vfs://") ||
           startsWithCI(url, "res://") ||
           startsWithCI(url, "pak://") ||
           startsWithCI(url, "asset://") ||
           startsWithCI(url, "mem://");
}

std::string stripFileSchemeAndQuery(std::string_view url) {
    if (startsWithCI(url, "file://")) {
        url.remove_prefix(7);
#if defined(_WIN32)
        if (url.size() >= 3 && url[0] == '/' &&
            std::isalpha(static_cast<unsigned char>(url[1])) && url[2] == ':') {
            url.remove_prefix(1);
        }
#endif
    }
    if (const size_t q = url.find_first_of("?#"); q != std::string_view::npos) {
        url = url.substr(0, q);
    }
    return std::string(url);
}

const char* guessMimeHint(std::string_view path) noexcept {
    if (const size_t q = path.find_first_of("?#"); q != std::string_view::npos) {
        path = path.substr(0, q);
    }
    const size_t dot = path.rfind('.');
    if (dot == std::string_view::npos) return nullptr;
    const std::string_view ext = path.substr(dot);
    if (eqCI(ext, ".mp4") || eqCI(ext, ".m4v")) return "video/mp4";
    if (eqCI(ext, ".mov")) return "video/quicktime";
    if (eqCI(ext, ".webm")) return "video/webm";
    if (eqCI(ext, ".mkv")) return "video/x-matroska";
    if (eqCI(ext, ".avi")) return "video/x-msvideo";
    if (eqCI(ext, ".wmv")) return "video/x-ms-wmv";
    if (eqCI(ext, ".ts")) return "video/mp2t";
    return nullptr;
}

std::string resolveMediaUrl(std::string_view resource_root, std::string_view raw) {
    if (raw.empty()) return {};
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.front()))) raw.remove_prefix(1);
    while (!raw.empty() && std::isspace(static_cast<unsigned char>(raw.back()))) raw.remove_suffix(1);
    if (raw.empty()) return {};

    // Preserve URL schemes (http://, https://, file://, vfs://, etc.)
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
    if (!p.vtable) return false;
    const uint32_t ver = p.vtable->api_version;
    if (ver != DONG_VIDEO_PROVIDER_API_VERSION_V1 && ver != DONG_VIDEO_PROVIDER_API_VERSION) {
        return false;
    }
    if (p.vtable->struct_size < DONG_VIDEO_DECODER_VTABLE_V1_SIZE) {
        return false;
    }
    const bool has_opener = (p.vtable->open != nullptr) || (p.vtable->open_memory != nullptr);
    return has_opener && p.vtable->close && p.vtable->acquire_frame && p.vtable->release_frame;
}

enum class VfsOpenStatus {
    Opened,
    NotFound,
    Failed,
    OpenMemoryUnsupported,
};

VfsOpenStatus tryOpenViaVfs(const DongVideoProvider& prov,
                            const std::string& resolved_url,
                            bool require_if_exists,
                            DongVideoDecoder** out_dec) {
    *out_dec = nullptr;
    if (!prov.vtable || isNetworkUrl(resolved_url)) {
        return VfsOpenStatus::Failed;
    }
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* fs = plat ? dong_platform_get_file_system(plat) : nullptr;
    if (!fs) return VfsOpenStatus::Failed;

    const std::string fs_path = stripFileSchemeAndQuery(resolved_url);
    const char* key_path = nullptr;
    if (dong_fs_exists(fs, fs_path.c_str())) {
        key_path = fs_path.c_str();
    } else if (fs_path != resolved_url && dong_fs_exists(fs, resolved_url.c_str())) {
        key_path = resolved_url.c_str();
    } else if (require_if_exists) {
        return VfsOpenStatus::NotFound;
    }

    if (!prov.vtable->open_memory) {
        return key_path ? VfsOpenStatus::OpenMemoryUnsupported : VfsOpenStatus::NotFound;
    }

    DongFileData fd{};
    DongFileSystemResult fr = DONG_FS_ERR_NOT_FOUND;
    if (key_path) {
        fr = dong_fs_read_all(fs, key_path, &fd);
    } else {
        key_path = fs_path.c_str();
        fr = dong_fs_read_all(fs, key_path, &fd);
        if (fr != DONG_FS_OK && fs_path != resolved_url) {
            key_path = resolved_url.c_str();
            fr = dong_fs_read_all(fs, key_path, &fd);
        }
    }
    if (fr != DONG_FS_OK || !fd.data || fd.size == 0u) {
        if (fd.data) dong_fs_free_data(fs, &fd);
        return (fr == DONG_FS_ERR_NOT_FOUND) ? VfsOpenStatus::NotFound : VfsOpenStatus::Failed;
    }

    const char* mime = guessMimeHint(key_path);
    DongVideoDecoder* dec = nullptr;
    const DongVideoResult r = prov.vtable->open_memory(prov.ctx, fd.data, fd.size, mime, &dec);
    dong_fs_free_data(fs, &fd);
    if (r == DONG_VIDEO_OK && dec) {
        *out_dec = dec;
        return VfsOpenStatus::Opened;
    }
    if (r == DONG_VIDEO_ERR_UNSUPPORTED) {
        return VfsOpenStatus::OpenMemoryUnsupported;
    }
    return VfsOpenStatus::Failed;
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

void VideoControllerV2::setAudioHostCallback(DongAudioHostMixCallbackV2 callback, void* user_data) {
    host_audio_cb_ = callback;
    host_audio_user_ = callback ? user_data : nullptr;
    for (auto& kv : streams_) {
        if (kv.second.audio_sink) {
            (void)dong_audio_sink_v2_set_host_callback(kv.second.audio_sink,
                                                       host_audio_cb_,
                                                       host_audio_user_);
        }
    }
}

void VideoControllerV2::closeStream(StreamState& st) {
    if (st.audio_sink) {
        dong_audio_sink_v2_destroy(st.audio_sink);
        st.audio_sink = nullptr;
    }
    if (st.decoder && st.provider.vtable && st.provider.vtable->close) {
        st.provider.vtable->close(st.decoder);
    }
    st.decoder = nullptr;
    st.provider = DongVideoProvider{nullptr, nullptr};
    st.audio_info = DongVideoAudioInfo{};
    st.audio_pull_buf.clear();
    st.playing = false;
    st.ended = false;
    st.meta_ready = false;
    st.loaded_data_sent = false;
    st.error_sent = false;
    st.open_attempted = false;
    st.using_audio_clock = false;
    st.audio_eof = false;
    st.last_audio_clock_us = 0;
    st.pending_audio_skip_until_us = 0;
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

void VideoControllerV2::initAudioSink(StreamState& st) {
    if (st.audio_sink) {
        dong_audio_sink_v2_destroy(st.audio_sink);
        st.audio_sink = nullptr;
    }
    st.audio_info = DongVideoAudioInfo{};
    st.using_audio_clock = false;
    st.audio_eof = false;
    if (!st.decoder || !st.provider.vtable) return;
    if (!dong_video_vtable_has_get_audio_info(st.provider.vtable) ||
        !dong_video_vtable_has_acquire_audio(st.provider.vtable)) {
        return;
    }
    DongVideoAudioInfo ainfo{};
    if (st.provider.vtable->get_audio_info(st.decoder, &ainfo) != DONG_VIDEO_OK ||
        ainfo.has_audio == 0u || ainfo.audio_sample_rate == 0u || ainfo.audio_channels == 0u) {
        return;
    }
    st.audio_info = ainfo;

    DongAudioSinkConfigV2 cfg{};
    cfg.sample_rate = ainfo.audio_sample_rate;
    cfg.channels = ainfo.audio_channels;
    cfg.ring_capacity_frames = ainfo.audio_sample_rate; // 1 second ring
    cfg.allow_virtual_fallback = 1u;
    st.audio_sink = dong_audio_sink_v2_create(&cfg);
    if (!st.audio_sink) return;

    if (host_audio_cb_) {
        (void)dong_audio_sink_v2_set_host_callback(st.audio_sink, host_audio_cb_, host_audio_user_);
    }
    (void)dong_audio_sink_v2_set_volume(st.audio_sink, st.volume);
    (void)dong_audio_sink_v2_set_muted(st.audio_sink, st.muted ? 1u : 0u);
    st.audio_pull_buf.resize(static_cast<size_t>(1024u) * ainfo.audio_channels);
}

void VideoControllerV2::pumpAudio(StreamState& st) {
    if (!st.audio_sink || !st.decoder || st.audio_eof ||
        !st.audio_info.has_audio || st.audio_info.audio_channels == 0u ||
        !dong_video_vtable_has_acquire_audio(st.provider.vtable)) {
        return;
    }

    const uint32_t sr = st.audio_info.audio_sample_rate;
    const uint32_t ch = st.audio_info.audio_channels;
    const uint32_t target_queued = std::max<uint32_t>(2048u, (sr * 350u) / 1000u);
    constexpr uint32_t kChunkFrames = 1024u;
    if (st.audio_pull_buf.size() < static_cast<size_t>(kChunkFrames) * ch) {
        st.audio_pull_buf.resize(static_cast<size_t>(kChunkFrames) * ch);
    }

    for (int iter = 0; iter < 12; ++iter) {
        if (dong_audio_sink_v2_queued_frames(st.audio_sink) >= target_queued) {
            break;
        }
        const uint32_t avail = dong_audio_sink_v2_available_frames(st.audio_sink);
        if (avail == 0u) break;
        const uint32_t req = std::min(kChunkFrames, avail);
        uint32_t got = 0u;
        uint64_t pts_us = 0ULL;
        const DongVideoResult r = st.provider.vtable->acquire_audio_frames(
            st.decoder, st.audio_pull_buf.data(), req, &got, &pts_us);
        if (r == DONG_VIDEO_EOF) {
            st.audio_eof = true;
            break;
        }
        if (r != DONG_VIDEO_OK || got == 0u) {
            break;
        }

        const float* write_ptr = st.audio_pull_buf.data();
        uint32_t write_frames = got;
        uint64_t write_pts_us = pts_us;

        if (st.pending_audio_skip_until_us > 0ULL && sr > 0u) {
            const uint64_t chunk_dur_us = (static_cast<uint64_t>(got) * 1000000ULL) / sr;
            const uint64_t chunk_end_us = pts_us + chunk_dur_us;
            if (chunk_end_us <= st.pending_audio_skip_until_us) {
                // Entire chunk strictly precedes unmute timestamp; discard smoothly.
                continue;
            }
            if (pts_us < st.pending_audio_skip_until_us) {
                const uint64_t skip_us = st.pending_audio_skip_until_us - pts_us;
                const uint32_t skip_frames = std::min<uint32_t>(
                    got, static_cast<uint32_t>((skip_us * sr) / 1000000ULL));
                if (skip_frames >= got) {
                    continue;
                }
                write_ptr += static_cast<size_t>(skip_frames) * ch;
                write_frames -= skip_frames;
                write_pts_us = st.pending_audio_skip_until_us;
            }
            st.pending_audio_skip_until_us = 0ULL;
        }

        uint32_t written = 0u;
        const DongAudioResult wr = dong_audio_sink_v2_write_pcm(
            st.audio_sink, write_ptr, write_frames, ch, sr, write_pts_us, &written);
        if (wr != DONG_AUDIO_OK || (written == 0u && dong_audio_sink_v2_available_frames(st.audio_sink) == 0u)) {
            break;
        }
    }
}

void VideoControllerV2::applyMuteTransition(StreamState& st, bool new_muted) {
    if (st.muted == new_muted) {
        if (st.audio_sink) {
            (void)dong_audio_sink_v2_set_muted(st.audio_sink, new_muted ? 1u : 0u);
        }
        return;
    }

    if (new_muted) {
        if (st.using_audio_clock && st.audio_sink) {
            const uint64_t audio_us = dong_audio_sink_v2_get_clock_us(st.audio_sink);
            st.last_audio_clock_us = audio_us;
            st.current_time = static_cast<double>(audio_us) * 1e-6;
        }
        st.muted = true;
        st.using_audio_clock = false;
        if (st.audio_sink) {
            (void)dong_audio_sink_v2_set_muted(st.audio_sink, 1u);
            (void)dong_audio_sink_v2_pause(st.audio_sink);
        }
    } else {
        st.muted = false;
        if (st.audio_sink) {
            const uint64_t cur_us = static_cast<uint64_t>(std::max(0.0, st.current_time) * 1e6);
            st.last_audio_clock_us = cur_us;
            st.audio_eof = false;
            st.pending_audio_skip_until_us = cur_us;
            (void)dong_audio_sink_v2_flush(st.audio_sink, cur_us);
            (void)dong_audio_sink_v2_set_muted(st.audio_sink, 0u);
            (void)dong_audio_sink_v2_set_volume(st.audio_sink, st.volume);
            if (st.playing && !st.ended) {
                pumpAudio(st);
                (void)dong_audio_sink_v2_start(st.audio_sink);
                st.using_audio_clock = true;
            }
        }
    }
}

bool VideoControllerV2::pullFrame(StreamState& st,
                                  uint64_t target_pts_us,
                                  dom::DOMArena& arena,
                                  MediaEventEmitFn emit_fn,
                                  void* emit_user) {
    if (!st.decoder || !st.provider.vtable || !st.provider.vtable->acquire_frame) {
        return false;
    }

    bool updated = false;
    uint64_t prev_pts = 0ULL;
    bool have_prev_pts = false;

    // Allow bounded catch-up drops when driven behind the audio master clock.
    for (int attempt = 0; attempt < 4; ++attempt) {
        DongVideoFrameDesc desc{};
        const DongVideoResult res = st.provider.vtable->acquire_frame(st.decoder, target_pts_us, &desc);
        if (res == DONG_VIDEO_EOF) {
            if (st.loop && st.provider.vtable->seek) {
                st.current_time = 0.0;
                st.ended = false;
                st.audio_eof = false;
                st.pending_audio_skip_until_us = 0ULL;
                st.last_audio_clock_us = 0ULL;
                if (st.audio_sink) {
                    (void)dong_audio_sink_v2_flush(st.audio_sink, 0ULL);
                }
                (void)st.provider.vtable->seek(st.decoder, 0ULL);
                if (st.using_audio_clock) {
                    pumpAudio(st);
                }
                return updated;
            }
            if (!st.ended) {
                st.ended = true;
                st.playing = false;
                st.using_audio_clock = false;
                if (st.audio_sink) {
                    (void)dong_audio_sink_v2_pause(st.audio_sink);
                }
                if (st.duration > 0.0) st.current_time = st.duration;
                syncStateAttrs(st, arena);
                if (emit_fn) emit_fn(emit_user, st.node, DONG_EVT_MEDIA_ENDED, st.current_time, st.duration);
            }
            return updated;
        }

        if (res != DONG_VIDEO_OK || desc.width == 0u || desc.height == 0u) {
            break;
        }

        const uint64_t desc_pts = desc.pts_us;
        const uint64_t desc_dur = desc.duration_us;
        const bool is_stale_catchup =
            st.using_audio_clock && desc_dur > 0ULL &&
            (desc_pts + desc_dur * 2ULL < target_pts_us) &&
            (!have_prev_pts || desc_pts > prev_pts) &&
            attempt < 3;

        if (!is_stale_catchup || !updated) {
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
            updated = true;
        }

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

        prev_pts = desc_pts;
        have_prev_pts = true;
        if (!is_stale_catchup) {
            break;
        }
    }

    return updated;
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
    DongPlatform* plat = dong_platform_get();
    DongFileSystem* fs = plat ? dong_platform_get_file_system(plat) : nullptr;
    const bool is_local = !isNetworkUrl(st.resolved_url);
    const bool enforce_vfs_sandbox = (!has_custom_provider_ && is_local && fs != nullptr);
    bool vfs_denied = false;

    if (enforce_vfs_sandbox) {
        const std::string fs_path = stripFileSchemeAndQuery(st.resolved_url);
        const bool exists_in_vfs =
            (dong_fs_exists(fs, fs_path.c_str()) != 0) ||
            (fs_path != st.resolved_url && dong_fs_exists(fs, st.resolved_url.c_str()) != 0);
        if (!exists_in_vfs) {
            vfs_denied = true;
        }
    }

    if (!vfs_denied) {
        const bool custom_vfs_active = (fs && fs->user_data != nullptr);
        const bool prefer_memory =
            prov.vtable->open_memory != nullptr && is_local &&
            (custom_vfs_active || isCustomVfsScheme(st.resolved_url) || prov.vtable->open == nullptr);

        bool allow_uri_open = (prov.vtable->open != nullptr);
        if (prefer_memory) {
            const VfsOpenStatus vst = tryOpenViaVfs(prov, st.resolved_url, false, &dec);
            // Only fall back to URI open when VFS read succeeded and open_memory itself is unsupported.
            allow_uri_open = (vst == VfsOpenStatus::OpenMemoryUnsupported && prov.vtable->open != nullptr);
        }
        if (!dec && allow_uri_open) {
            const DongVideoResult r = prov.vtable->open(prov.ctx, st.resolved_url.c_str(), &dec);
            if (r != DONG_VIDEO_OK) dec = nullptr;
        }
        if (!dec && !prefer_memory && prov.vtable->open_memory && is_local) {
            // Fallback for custom VFS implementations that leave user_data == nullptr.
            (void)tryOpenViaVfs(prov, st.resolved_url, true, &dec);
        }
    }

    if (!dec) {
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
    st.last_audio_clock_us = 0ULL;
    st.pending_audio_skip_until_us = 0ULL;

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

    initAudioSink(st);

    if (st.preload || st.autoplay) {
        (void)pullFrame(st, 0ULL, arena, emit_fn, emit_user);
    }

    if (st.autoplay) {
        st.playing = true;
        if (prov.vtable->set_paused) prov.vtable->set_paused(dec, 0u);
        if (!st.muted && st.audio_sink) {
            pumpAudio(st);
            (void)dong_audio_sink_v2_start(st.audio_sink);
            st.using_audio_clock = true;
        }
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
            st.dom_muted_seen = false;
            st.muted_set_by_api = false;
            st.last_volume_attr.clear();
        }

        st.autoplay = hasAttrCI(arena, vh, "autoplay");
        st.loop = hasAttrCI(arena, vh, "loop");
        st.controls = hasAttrCI(arena, vh, "controls");
        const std::string_view preload_v = getAttrCI(arena, vh, "preload");
        st.preload = !eqCI(preload_v, "none");

        const bool dom_muted = hasAttrCI(arena, vh, "muted");
        if (!st.dom_muted_seen || dom_muted != st.last_dom_muted) {
            st.dom_muted_seen = true;
            st.last_dom_muted = dom_muted;
            if (st.decoder) {
                applyMuteTransition(st, dom_muted);
            } else {
                st.muted = dom_muted;
            }
            st.muted_set_by_api = false;
        }

        const std::string_view vol_attr = getAttrCI(arena, vh, "volume");
        if (!vol_attr.empty() && vol_attr != st.last_volume_attr) {
            st.last_volume_attr = std::string(vol_attr);
            char* end = nullptr;
            const float parsed_vol = std::strtof(st.last_volume_attr.c_str(), &end);
            if (end && end != st.last_volume_attr.c_str() && std::isfinite(parsed_vol)) {
                st.volume = std::clamp(parsed_vol, 0.0f, 1.0f);
                if (st.audio_sink) {
                    (void)dong_audio_sink_v2_set_volume(st.audio_sink, st.volume);
                }
            }
        }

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

        // Attribute-driven commands from scripts (__dong_video_seek, __dong_video_playing).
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
    const double dt = (dt_seconds > 0.0 && std::isfinite(dt_seconds)) ? dt_seconds : 0.0;
    bool any_updated = false;

    for (auto& kv : streams_) {
        auto& st = kv.second;
        if (!st.decoder || !arena.isAlive(st.node)) continue;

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

        const bool want_audio_master =
            !st.muted && st.audio_info.has_audio != 0u && st.audio_sink != nullptr &&
            dong_video_vtable_has_acquire_audio(st.provider.vtable);

        if (want_audio_master && !st.using_audio_clock) {
            const uint64_t cur_us = static_cast<uint64_t>(std::max(0.0, st.current_time) * 1e6);
            st.last_audio_clock_us = cur_us;
            st.audio_eof = false;
            st.pending_audio_skip_until_us = cur_us;
            (void)dong_audio_sink_v2_flush(st.audio_sink, cur_us);
            (void)dong_audio_sink_v2_set_muted(st.audio_sink, 0u);
            (void)dong_audio_sink_v2_set_volume(st.audio_sink, st.volume);
            pumpAudio(st);
            (void)dong_audio_sink_v2_start(st.audio_sink);
            st.using_audio_clock = true;
        } else if (!want_audio_master && st.using_audio_clock) {
            const uint64_t audio_us = dong_audio_sink_v2_get_clock_us(st.audio_sink);
            st.last_audio_clock_us = audio_us;
            st.current_time = static_cast<double>(audio_us) * 1e-6;
            (void)dong_audio_sink_v2_set_muted(st.audio_sink, 1u);
            (void)dong_audio_sink_v2_pause(st.audio_sink);
            st.using_audio_clock = false;
        }

        uint64_t target_pts_us = 0ULL;
        if (st.using_audio_clock) {
            pumpAudio(st);
            uint64_t audio_us = dong_audio_sink_v2_get_clock_us(st.audio_sink);
            st.last_audio_clock_us = audio_us;
            st.current_time = static_cast<double>(audio_us) * 1e-6;
            if (st.duration > 0.0 && st.current_time >= st.duration) {
                if (st.loop) {
                    const double wrapped = std::fmod(st.current_time, st.duration);
                    const uint64_t wrapped_us = static_cast<uint64_t>(std::max(0.0, wrapped) * 1e6);
                    st.current_time = wrapped;
                    st.last_audio_clock_us = wrapped_us;
                    st.audio_eof = false;
                    st.pending_audio_skip_until_us = 0ULL;
                    (void)dong_audio_sink_v2_flush(st.audio_sink, wrapped_us);
                    if (st.provider.vtable && st.provider.vtable->seek) {
                        (void)st.provider.vtable->seek(st.decoder, wrapped_us);
                    }
                    pumpAudio(st);
                    audio_us = wrapped_us;
                } else {
                    st.current_time = st.duration;
                    audio_us = static_cast<uint64_t>(st.duration * 1e6);
                }
            }
            target_pts_us = audio_us;
        } else {
            st.current_time += dt;
            if (st.duration > 0.0 && st.current_time >= st.duration) {
                if (st.loop) {
                    st.current_time = std::fmod(st.current_time, st.duration);
                } else {
                    st.current_time = st.duration;
                }
            }
            target_pts_us = static_cast<uint64_t>(std::max(0.0, st.current_time) * 1e6);
        }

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
        st.audio_eof = false;
        st.pending_audio_skip_until_us = 0ULL;
        st.last_audio_clock_us = 0ULL;
        if (st.audio_sink) {
            (void)dong_audio_sink_v2_flush(st.audio_sink, 0ULL);
        }
        if (st.provider.vtable && st.provider.vtable->seek) {
            (void)st.provider.vtable->seek(st.decoder, 0ULL);
        }
    }
    if (!st.playing) {
        st.playing = true;
        if (st.provider.vtable && st.provider.vtable->set_paused) {
            st.provider.vtable->set_paused(st.decoder, 0u);
        }
        if (!st.muted && st.audio_sink) {
            pumpAudio(st);
            (void)dong_audio_sink_v2_start(st.audio_sink);
            st.using_audio_clock = true;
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
        if (st.using_audio_clock && st.audio_sink) {
            const uint64_t audio_us = dong_audio_sink_v2_get_clock_us(st.audio_sink);
            st.last_audio_clock_us = audio_us;
            st.current_time = static_cast<double>(audio_us) * 1e-6;
        }
        st.playing = false;
        if (st.audio_sink) {
            (void)dong_audio_sink_v2_pause(st.audio_sink);
        }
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
    const uint64_t pts_us = static_cast<uint64_t>(t * 1e6);
    st.current_time = t;
    st.ended = false;
    st.audio_eof = false;
    st.pending_audio_skip_until_us = 0ULL;
    st.last_audio_clock_us = pts_us;
    st.last_timeupdate_emit = -1.0;

    if (emit_fn) {
        emit_fn(emit_user, st.node, DONG_EVT_MEDIA_SEEKING, st.current_time, st.duration);
    }
    if (st.audio_sink) {
        (void)dong_audio_sink_v2_flush(st.audio_sink, pts_us);
    }
    if (st.provider.vtable && st.provider.vtable->seek) {
        (void)st.provider.vtable->seek(st.decoder, pts_us);
    }
    if (st.playing && !st.muted && st.audio_sink) {
        pumpAudio(st);
    }
    (void)pullFrame(st, pts_us, arena, emit_fn, emit_user);
    syncStateAttrs(st, arena);
    if (emit_fn) {
        emit_fn(emit_user, st.node, DONG_EVT_MEDIA_SEEKED, st.current_time, st.duration);
    }
    return true;
}

bool VideoControllerV2::setVolume(DongNodeHandle video_node, float volume) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    auto& st = it->second;
    st.volume = std::clamp(std::isfinite(volume) ? volume : 0.0f, 0.0f, 1.0f);
    if (st.audio_sink) {
        (void)dong_audio_sink_v2_set_volume(st.audio_sink, st.volume);
    }
    return true;
}

bool VideoControllerV2::setMuted(DongNodeHandle video_node, bool muted) {
    auto it = streams_.find(video_node.index);
    if (it == streams_.end() || it->second.node.generation != video_node.generation) return false;
    auto& st = it->second;
    st.muted_set_by_api = true;
    applyMuteTransition(st, muted);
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
    out_info.volume = st.volume;
    out_info.has_audio = (st.audio_info.has_audio != 0u);
    out_info.audio_sample_rate = st.audio_info.audio_sample_rate;
    out_info.audio_channels = st.audio_info.audio_channels;
    out_info.audio_master_clock_us = st.audio_sink
                                         ? dong_audio_sink_v2_get_clock_us(st.audio_sink)
                                         : st.last_audio_clock_us;
    return true;
}

DongAudioSinkV2* VideoControllerV2::audioSink(uint32_t node_slot) noexcept {
    auto it = streams_.find(node_slot);
    return (it == streams_.end()) ? nullptr : it->second.audio_sink;
}

const DongAudioSinkV2* VideoControllerV2::audioSink(uint32_t node_slot) const noexcept {
    auto it = streams_.find(node_slot);
    return (it == streams_.end()) ? nullptr : it->second.audio_sink;
}

} // namespace dong::media
