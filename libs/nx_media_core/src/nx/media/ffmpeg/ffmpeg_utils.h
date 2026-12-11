// Copyright 2018-present Network Optix, Inc. Licensed under MPL 2.0: www.mozilla.org/MPL/2.0/

#pragma once

#include <span>
#include <string>

extern "C" {
#include <libavcodec/avcodec.h>
}

namespace nx::media::ffmpeg {

std::string NX_MEDIA_CORE_API avErrorToString(int errorCode);

/**
 * @return The values of config that codec supports, without the terminator. An empty list
 *     means that the codec accepts any value or that it is unknown.
 */
template<typename Value>
std::span<const Value> supportedConfig(const AVCodec* codec, AVCodecConfig config)
{
    const void* values = nullptr;
    int count = 0;
    if (avcodec_get_supported_config(nullptr, codec, config, 0, &values, &count) < 0 || !values)
        return {};
    return {static_cast<const Value*>(values), (size_t) count};
}

} // namespace nx::media::ffmpeg
