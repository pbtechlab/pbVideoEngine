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
    // macOS では VideoToolbox により H264/HEVC/ProRes のエンコード/デコードに対応する
    caps.videoDecodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::ProRes};
    caps.videoEncodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::ProRes};
    // 音声デコード: AudioToolbox で AAC/MP3/ALAC/PCM_S16LE に対応する
    caps.audioDecodeCodecs = {AudioCodec::AAC, AudioCodec::MP3, AudioCodec::ALAC, AudioCodec::PCM_S16LE};
    // 音声エンコード: AudioConverter による AAC エンコードのみ実装済み
    caps.audioEncodeCodecs = {AudioCodec::AAC};
#elif defined(_WIN32)
    // WMV3/VC-1 は Media Foundation MFT（MFTEnumEx）で対応
    // CoCreateInstance の CLSID 直指定を廃止し、動的 MFT 検索で発見可能になった
    caps.videoDecodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::WMV3, VideoCodec::VC1};
    caps.videoEncodeCodecs = {VideoCodec::H264, VideoCodec::HEVC, VideoCodec::WMV3};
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

