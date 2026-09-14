/**
 * @file NativeCodecProvider.h
 * @brief OSネイティブ codec provider 共通API
 */

#pragma once

#include "Types.h"
#include "Demuxer.h"
#include "Encoder.h"

#include <memory>
#include <string>
#include <vector>

namespace pbve {

struct NativeCodecCapabilities {
    std::vector<VideoCodec> videoDecodeCodecs;
    std::vector<VideoCodec> videoEncodeCodecs;
    std::vector<AudioCodec> audioDecodeCodecs;
    std::vector<AudioCodec> audioEncodeCodecs;
};

class INativeVideoDecoder {
public:
    virtual ~INativeVideoDecoder() = default;
    virtual bool init(const VideoStreamInfo& streamInfo, HwAccelManager* hwAccelMgr,
                      const std::vector<HwAccelType>& priority) = 0;
    virtual void flush() = 0;
    virtual VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet) = 0;
    virtual VideoFrame drain() = 0;
    virtual HwAccelType getActiveHwAccel() const = 0;
    virtual std::string getDecoderName() const = 0;
    virtual PbveError getLastError() const = 0;
    virtual void close() = 0;
};

class INativeVideoEncoder {
public:
    virtual ~INativeVideoEncoder() = default;
    virtual bool init(const VideoEncodeSettings& settings,
                      HwAccelManager* hwAccelMgr) = 0;
    virtual EncodedPacket encode(const VideoFrame& frame) = 0;
    virtual EncodedPacket drain() = 0;
    virtual HwAccelType getActiveHwAccel() const = 0;
    virtual std::string getEncoderName() const = 0;
    virtual PbveError getLastError() const = 0;
    virtual void close() = 0;
    /// 次に encode() するフレームをキーフレーム（IDR）にするよう要求する。
    /// OS エンコーダが強制キーフレームに対応していない場合は何もしない。
    virtual void requestKeyframe() {}
};

class INativeAudioDecoder {
public:
    virtual ~INativeAudioDecoder() = default;
    virtual bool init(const AudioStreamInfo& streamInfo) = 0;
    virtual void flush() = 0;
    virtual AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) = 0;
    virtual AudioFrame drain() = 0;
    virtual std::string getDecoderName() const = 0;
    virtual PbveError getLastError() const = 0;
    virtual void close() = 0;
};

class INativeAudioEncoder {
public:
    virtual ~INativeAudioEncoder() = default;
    virtual bool init(const AudioEncodeSettings& settings) = 0;
    virtual EncodedPacket encode(const AudioFrame& frame) = 0;
    virtual EncodedPacket drain() = 0;
    virtual std::string getEncoderName() const = 0;
    virtual PbveError getLastError() const = 0;
    virtual void close() = 0;
};

NativeCodecCapabilities getNativeCodecCapabilities();

/// プラットフォーム固有のサムネイル resize（RGBA 8bit、ストライドなし）
/// 非対応プラットフォームでは空の vector を返す
std::vector<uint8_t> platformResizeRGBA(
    const uint8_t* srcData, int srcW, int srcH,
    int dstW, int dstH);

} // namespace pbve
