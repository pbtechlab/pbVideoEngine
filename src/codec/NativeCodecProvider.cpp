/**
 * @file NativeCodecProvider.cpp
 * @brief OSネイティブ codec provider capability 実装
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/NativeCodecProvider.h"

namespace pbve {

NativeCodecCapabilities getNativeCodecCapabilities() {
    NativeCodecCapabilities caps;

    caps.videoDecodeCodecs = {VideoCodec::H264, VideoCodec::HEVC};
    caps.videoEncodeCodecs = {VideoCodec::H264, VideoCodec::HEVC};

#if defined(__APPLE__)
    // macOS では VideoToolbox により ProRes のエンコード/デコードも対応する
    caps.videoDecodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::ProRes};
    caps.videoEncodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::ProRes};
    caps.audioDecodeCodecs = {AudioCodec::AAC, AudioCodec::ALAC, AudioCodec::MP3};
    caps.audioEncodeCodecs = {AudioCodec::AAC, AudioCodec::ALAC, AudioCodec::MP3};
#elif defined(_WIN32)
    // PCM_S16LE は WAV ファイルのパススルーデコード/エンコードに対応
    caps.audioDecodeCodecs = {AudioCodec::AAC, AudioCodec::MP3, AudioCodec::PCM_S16LE};
    caps.audioEncodeCodecs = {AudioCodec::AAC, AudioCodec::PCM_S16LE};
#else
    caps.audioDecodeCodecs = {};
    caps.audioEncodeCodecs = {};
#endif

    return caps;
}

} // namespace pbve

