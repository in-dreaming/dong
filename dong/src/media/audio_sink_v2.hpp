#pragma once

#include "../../include/dong_audio_sink_v2.h"

namespace dong::media {

struct AudioSinkDeleterV2 {
    void operator()(DongAudioSinkV2* sink) const noexcept {
        if (sink) dong_audio_sink_v2_destroy(sink);
    }
};

} // namespace dong::media
