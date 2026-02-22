#include "providers/ProviderFactory.h"

#if defined(_WIN32)

// NOMINMAX: min/max マクロによる std::min/max との衝突を防ぐ
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <wmcodecdsp.h>
#include <algorithm>

// wmcodecdsp.h では CLSID_CMSH265EncoderMFT として宣言されており
// wmcodecdspuuid.lib で実体提供される。
// コード内の CLSID_MSH265EncoderMFT は CLSID_CMSH265EncoderMFT のエイリアスとして定義する。
// CLSID_MSH265DecoderMFT は mfidl.h に定義済み
#define CLSID_MSH265EncoderMFT CLSID_CMSH265EncoderMFT

#include <cstdint>
#include <memory>
#include <vector>

namespace pbve {

namespace {

using Microsoft::WRL::ComPtr;

struct OwnedPlanes {
    std::vector<std::vector<uint8_t>> planes;
};

/// IMFSample の COM ライフタイムを shared_ptr<void> で管理するヘルパー
/// AddRef して、デリータで Release する
static std::shared_ptr<void> makeNativeSampleRef(IMFSample* sample) {
    if (!sample) return {};
    sample->AddRef();
    return std::shared_ptr<void>(sample, [](void* p) {
        if (p) static_cast<IMFSample*>(p)->Release();
    });
}

int64_t ptsToHns(int64_t pts, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(pts) * tb.num / tb.den;
    return static_cast<int64_t>(sec * 10000000.0L);
}

int64_t hnsToPts(int64_t hns, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(hns) / 10000000.0L;
    return static_cast<int64_t>(sec * tb.den / tb.num);
}

bool ensureMediaFoundationStarted() {
    static bool initialized = false;
    static bool success = false;

    if (!initialized) {
        initialized = true;

        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) {
            hr = MFStartup(MF_VERSION);
            success = SUCCEEDED(hr);
        }
    }

    return success;
}

GUID videoCodecToMfSubtype(VideoCodec codec) {
    switch (codec) {
        case VideoCodec::H264: return MFVideoFormat_H264;
        case VideoCodec::HEVC: return MFVideoFormat_HEVC;
        default: return GUID_NULL;
    }
}

ComPtr<IMFSample> createSampleFromBytes(const uint8_t* data, DWORD size, int64_t sampleTimeHns, int64_t durationHns) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(size, &buffer)) || !buffer) {
        return {};
    }

    BYTE* dst = nullptr;
    DWORD maxLen = 0;
    if (FAILED(buffer->Lock(&dst, &maxLen, nullptr)) || !dst) {
        return {};
    }

    if (size > 0 && data) {
        memcpy(dst, data, size);
    }

    buffer->Unlock();
    buffer->SetCurrentLength(size);

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return {};
    }

    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(sampleTimeHns);
    if (durationHns > 0) {
        sample->SetSampleDuration(durationHns);
    }

    return sample;
}

ComPtr<IMFSample> createOutputSample(IMFTransform* transform, DWORD outputStreamId) {
    MFT_OUTPUT_STREAM_INFO info{};
    if (FAILED(transform->GetOutputStreamInfo(outputStreamId, &info))) {
        return {};
    }

    if (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) {
        return {};
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(info.cbSize > 0 ? info.cbSize : (1 << 20), &buffer))) {
        return {};
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return {};
    }

    sample->AddBuffer(buffer.Get());
    return sample;
}

class WinVideoDecoderProvider final : public INativeVideoDecoder {
public:
    ~WinVideoDecoderProvider() override { close(); }

    bool init(const VideoStreamInfo& streamInfo, HwAccelManager*, const std::vector<HwAccelType>&) override {
        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        streamTimeBase_ = streamInfo.timeBase;
        width_ = streamInfo.width;
        height_ = streamInfo.height;

        const CLSID clsid =
            (streamInfo.codec == VideoCodec::H264) ? CLSID_CMSH264DecoderMFT :
            (streamInfo.codec == VideoCodec::HEVC) ? CLSID_MSH265DecoderMFT : GUID_NULL;
        if (clsid == GUID_NULL) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        HRESULT hr = CoCreateInstance(
            clsid,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        ComPtr<IMFMediaType> inputType;
        hr = MFCreateMediaType(&inputType);
        if (FAILED(hr) || !inputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        const GUID inputSubtype = videoCodecToMfSubtype(streamInfo.codec);
        if (inputSubtype == GUID_NULL) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, inputSubtype);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width_ > 0 ? width_ : 16, height_ > 0 ? height_ : 16);
        transform_->SetInputType(0, inputType.Get(), 0);

        bool outputTypeSet = false;
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> outType;
            hr = transform_->GetOutputAvailableType(0, i, &outType);
            if (FAILED(hr)) break;

            GUID major = GUID_NULL;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_MAJOR_TYPE, &major);
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (major == MFMediaType_Video && (subtype == MFVideoFormat_NV12 || i == 0)) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputTypeSet = true;
                    outputSubtype_ = subtype;
                    break;
                }
            }
        }

        if (!outputTypeSet) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        activeHwAccel_ = HwAccelType::D3D11VA;
        decoderName_ = "mf_transform_direct";
        return true;
    }

    void flush() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        }
    }

    VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        if (!transform_) return {};

        const auto input = createSampleFromBytes(
            packet.data.data(),
            static_cast<DWORD>(packet.data.size()),
            ptsToHns(packet.pts, streamTimeBase_),
            packet.duration > 0 ? ptsToHns(packet.duration, streamTimeBase_) : 0);
        if (!input) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        if (FAILED(hr)) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        return pullOneOutputFrame();
    }

    VideoFrame drain() override {
        if (!transform_) return {};
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneOutputFrame();
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
        activeHwAccel_ = HwAccelType::None;
    }

private:
    VideoFrame pullOneOutputFrame() {
        if (!transform_) return {};

        MFT_OUTPUT_DATA_BUFFER out{};
        out.dwStreamID = 0;
        out.pSample = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        BYTE* data = nullptr;
        DWORD maxLen = 0;
        DWORD curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);

        auto owner = std::make_shared<OwnedPlanes>();
        VideoFrame vf;
        vf.pts = hnsToPts(sampleTime, streamTimeBase_);
        vf.timeBase = streamTimeBase_;
        vf.width = width_ > 0 ? width_ : 16;
        vf.height = height_ > 0 ? height_ : 16;

        if (outputSubtype_ == MFVideoFormat_NV12) {
            vf.format = PixelFormat::NV12;
            const size_t ySize = static_cast<size_t>(vf.width) * vf.height;
            const size_t uvSize = ySize / 2;
            if (curLen >= ySize + uvSize) {
                owner->planes.resize(2);
                owner->planes[0].assign(data, data + ySize);
                owner->planes[1].assign(data + ySize, data + ySize + uvSize);
                vf.data = {owner->planes[0].data(), owner->planes[1].data()};
                vf.linesize = {vf.width, vf.width};
            }
        } else {
            vf.format = PixelFormat::BGRA;
            owner->planes.resize(1);
            owner->planes[0].assign(data, data + curLen);
            vf.data = {owner->planes[0].data()};
            vf.linesize = {vf.width * 4};
        }

        contiguous->Unlock();
        vf.hwFrameRef = owner;
        return vf;
    }

    ComPtr<IMFTransform> transform_;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string decoderName_;
    PbveError lastError_ = PbveError::None;
    TimeBase streamTimeBase_;
    int width_ = 0;
    int height_ = 0;
    GUID outputSubtype_ = GUID_NULL;
};

class WinVideoEncoderProvider final : public INativeVideoEncoder {
public:
    ~WinVideoEncoderProvider() override { close(); }

    bool init(const VideoEncodeSettings& settings,
              HwAccelManager*) override {
        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        const CLSID clsid =
            (settings.codec == VideoCodec::H264) ? CLSID_CMSH264EncoderMFT :
            (settings.codec == VideoCodec::HEVC) ? CLSID_MSH265EncoderMFT : GUID_NULL;
        if (clsid == GUID_NULL) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        HRESULT hr = CoCreateInstance(
            clsid,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        width_ = settings.width > 0 ? settings.width : 1920;
        height_ = settings.height > 0 ? settings.height : 1080;
        const int fpsNum = settings.frameRate.num > 0 ? settings.frameRate.num : 30;
        const int fpsDen = settings.frameRate.den > 0 ? settings.frameRate.den : 1;
        streamTimeBase_ = {fpsDen, fpsNum};

        ComPtr<IMFMediaType> inputType;
        hr = MFCreateMediaType(&inputType);
        if (FAILED(hr) || !inputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(inputType.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        transform_->SetInputType(0, inputType.Get(), 0);

        ComPtr<IMFMediaType> outputType;
        hr = MFCreateMediaType(&outputType);
        if (FAILED(hr) || !outputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        const GUID outSubtype = videoCodecToMfSubtype(settings.codec);
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, outSubtype);
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, settings.bitrate > 0 ? settings.bitrate : 4000000);
        transform_->SetOutputType(0, outputType.Get(), 0);

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        // codecConfig: MFT の出力メディアタイプから SPS/PPS ヘッダを取得
        // init 時に一度だけ取得してメンバに保持する
        {
            ComPtr<IMFMediaType> currentOutputType;
            if (SUCCEEDED(transform_->GetOutputCurrentType(0, &currentOutputType)) && currentOutputType) {
                UINT32 seqHdrSize = 0;
                currentOutputType->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &seqHdrSize);
                if (seqHdrSize > 0) {
                    codecConfig_.resize(seqHdrSize);
                    currentOutputType->GetBlob(
                        MF_MT_MPEG_SEQUENCE_HEADER,
                        codecConfig_.data(),
                        seqHdrSize,
                        nullptr);
                }
            }
        }

        codec_ = settings.codec;
        activeHwAccel_ = HwAccelType::D3D11VA;
        encoderName_ = "mf_transform_direct";
        return true;
    }

    EncodedPacket encode(const VideoFrame& frame) override {
        if (!transform_) return {};

        const size_t ySize = static_cast<size_t>(frame.width) * frame.height;
        const size_t uvSize = ySize / 2;
        std::vector<uint8_t> packed;

        if (frame.format == PixelFormat::NV12 && frame.data.size() >= 2) {
            packed.reserve(ySize + uvSize);
            packed.insert(packed.end(), frame.data[0], frame.data[0] + ySize);
            packed.insert(packed.end(), frame.data[1], frame.data[1] + uvSize);
        } else {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // input sample の duration = 1フレーム分の HNS（推定値）
        // 0 固定だと MFT が duration を計算できないため、タイムベースから算出する
        const int64_t frameDurationHns = ptsToHns(1, streamTimeBase_);
        const auto input = createSampleFromBytes(
            packed.data(),
            static_cast<DWORD>(packed.size()),
            ptsToHns(frame.pts, frame.timeBase),
            frameDurationHns);
        if (!input) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        if (FAILED(hr)) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        return pullOneEncodedPacket();
    }

    EncodedPacket drain() override {
        if (!transform_) return {};
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneEncodedPacket();
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
        activeHwAccel_ = HwAccelType::None;
    }

private:
    EncodedPacket pullOneEncodedPacket() {
        MFT_OUTPUT_DATA_BUFFER out{};
        out.dwStreamID = 0;
        out.pSample = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        BYTE* data = nullptr;
        DWORD maxLen = 0;
        DWORD curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);

        // サンプル duration を取得（HNS → PTS 変換）
        LONGLONG sampleDuration = 0;
        sample->GetSampleDuration(&sampleDuration);

        // キーフレーム判定: MFSampleExtension_CleanPoint 属性を読む
        UINT32 isCleanPoint = 0;
        sample->GetUINT32(MFSampleExtension_CleanPoint, &isCleanPoint);

        EncodedPacket pkt;
        pkt.streamIndex = streamIndex_;
        pkt.timeBase = streamTimeBase_;
        pkt.pts = hnsToPts(sampleTime, streamTimeBase_);
        pkt.dts = pkt.pts;
        pkt.duration = hnsToPts(sampleDuration, streamTimeBase_);
        pkt.isKeyFrame = (isCleanPoint != 0);
        pkt.kind = EncodedMediaKind::Video;
        pkt.videoCodec = codec_;
        pkt.width = width_;
        pkt.height = height_;
        pkt.codecConfig = codecConfig_;
        pkt.data.assign(data, data + curLen);
        // IMFSample の COM ライフタイムを shared_ptr で管理
        pkt.nativeSampleRef = makeNativeSampleRef(sample.Get());

        contiguous->Unlock();
        return pkt;
    }

    ComPtr<IMFTransform> transform_;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string encoderName_;
    PbveError lastError_ = PbveError::None;
    TimeBase streamTimeBase_;
    int width_ = 0;
    int height_ = 0;
    int streamIndex_ = 0;
    VideoCodec codec_ = VideoCodec::None;           ///< 設定コーデック種別
    std::vector<uint8_t> codecConfig_;              ///< SPS/PPS ヘッダ（init 時に取得）
};

// ============================================================
// WinPCMAudioDecoderProvider: PCM パススルーデコーダー
// PCM は圧縮されていないため MFT 不要。パケットデータをそのまま AudioFrame にラップする。
// ============================================================
class WinPCMAudioDecoderProvider final : public INativeAudioDecoder {
public:
    ~WinPCMAudioDecoderProvider() override { close(); }

    bool init(const AudioStreamInfo& streamInfo) override {
        // PCM 系コーデックのみ受け付ける
        if (streamInfo.codec != AudioCodec::PCM_S16LE &&
            streamInfo.codec != AudioCodec::PCM_S24LE &&
            streamInfo.codec != AudioCodec::PCM_S32LE &&
            streamInfo.codec != AudioCodec::PCM_F32LE) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        sampleRate_     = streamInfo.sampleRate > 0 ? streamInfo.sampleRate : 44100;
        channels_       = streamInfo.channels > 0 ? streamInfo.channels : 2;
        codec_          = streamInfo.codec;
        timeBase_       = streamInfo.timeBase;
        decoderName_    = "pcm_passthrough";
        return true;
    }

    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // PCM データをそのまま AudioFrame にラップする（デコード処理不要）
        if (packet.data.empty()) return {};

        AudioFrame frame;
        frame.pts        = packet.pts;
        frame.timeBase   = timeBase_;
        frame.sampleRate = sampleRate_;
        frame.channels   = channels_;
        frame.format     = SampleFormat::S16; // PCM_S16LE として扱う
        // 1フレームのサンプル数 = データバイト数 / (チャンネル数 × 1サンプルあたりバイト数)
        frame.numSamples = static_cast<int>(packet.data.size()) / (channels_ * 2);
        frame.data.resize(1);
        frame.data[0]    = packet.data;
        return frame;
    }

    void flush() override {}
    AudioFrame drain() override { return {}; }
    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }
    void close() override {}

private:
    PbveError lastError_    = PbveError::None;
    std::string decoderName_;
    TimeBase timeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    AudioCodec codec_       = AudioCodec::None;
};

// ============================================================
// WinPCMAudioEncoderProvider: PCM パススルーエンコーダー
// PCM は圧縮不要なため、AudioFrame をそのまま EncodedPacket にラップする。
// SampleFormat::FLTP の場合は S16LE インターリーブに変換する。
// ============================================================
class WinPCMAudioEncoderProvider final : public INativeAudioEncoder {
public:
    ~WinPCMAudioEncoderProvider() override { close(); }

    bool init(const AudioEncodeSettings& settings) override {
        // PCM 系コーデックのみ受け付ける
        if (settings.codec != AudioCodec::PCM_S16LE &&
            settings.codec != AudioCodec::PCM_S32LE &&
            settings.codec != AudioCodec::PCM_F32LE) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        sampleRate_     = settings.sampleRate > 0 ? settings.sampleRate : 44100;
        channels_       = settings.channels > 0 ? settings.channels : 2;
        codec_          = settings.codec;
        streamTimeBase_ = {1, sampleRate_};
        encoderName_    = "pcm_passthrough";
        return true;
    }

    EncodedPacket encode(const AudioFrame& frame) override {
        if (!frame.isValid() || frame.data.empty()) return {};

        EncodedPacket pkt;
        pkt.streamIndex = 1;
        pkt.timeBase    = streamTimeBase_;
        pkt.pts         = frame.pts;
        pkt.dts         = frame.pts;
        pkt.isKeyFrame  = true;
        pkt.kind        = EncodedMediaKind::Audio;
        pkt.audioCodec  = codec_;
        pkt.sampleRate  = sampleRate_;
        pkt.channels    = channels_;

        if (frame.format == SampleFormat::S16 && !frame.data.empty()) {
            // すでに S16LE インターリーブ形式の場合はそのままコピー
            pkt.data = frame.data[0];
        } else if (frame.format == SampleFormat::FLTP &&
                   frame.data.size() >= static_cast<size_t>(channels_)) {
            // float planar → S16 interleaved 変換
            const int numSamples = frame.numSamples;
            pkt.data.resize(numSamples * channels_ * 2);
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < channels_; ++c) {
                    const float* plane = reinterpret_cast<const float*>(frame.data[c].data());
                    const float v      = std::max(-1.0f, std::min(1.0f, plane[i]));
                    const int16_t s    = static_cast<int16_t>(v * 32767.0f);
                    pkt.data[(i * channels_ + c) * 2]     = static_cast<uint8_t>(s & 0xFF);
                    pkt.data[(i * channels_ + c) * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
                }
            }
        } else {
            return {};
        }
        return pkt;
    }

    EncodedPacket drain() override { return {}; }
    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }
    void close() override {}

private:
    PbveError lastError_    = PbveError::None;
    std::string encoderName_;
    TimeBase streamTimeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    AudioCodec codec_       = AudioCodec::None;
};

// ============================================================
// WinAudioEncoderProvider: MFT を使った PCM → AAC エンコーダ
// ============================================================
class WinAudioEncoderProvider final : public INativeAudioEncoder {
public:
    ~WinAudioEncoderProvider() override { close(); }

    bool init(const AudioEncodeSettings& settings) override {
        // PCM 系コーデックはパススルーエンコーダーに委譲する（MFT 不要）
        if (settings.codec == AudioCodec::PCM_S16LE ||
            settings.codec == AudioCodec::PCM_S32LE ||
            settings.codec == AudioCodec::PCM_F32LE) {
            pcmEncoder_ = std::make_unique<WinPCMAudioEncoderProvider>();
            return pcmEncoder_->init(settings);
        }

        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        sampleRate_ = settings.sampleRate > 0 ? settings.sampleRate : 44100;
        channels_   = settings.channels > 0 ? settings.channels : 2;
        bitrate_    = settings.bitrate > 0 ? settings.bitrate : 128000;

        // Windows 8+ 標準 AAC エンコーダ MFT を CoCreate
        // CLSID_AACMFTEncoder は wmcodecdsp.h で定義
        HRESULT hr = CoCreateInstance(
            CLSID_AACMFTEncoder, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 入力タイプ: PCM 16bit インターリーブ
        ComPtr<IMFMediaType> inputType;
        MFCreateMediaType(&inputType);
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels_ * 2);
        inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate_ * channels_ * 2);
        if (FAILED(transform_->SetInputType(0, inputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力タイプ: AAC (raw AAC, ペイロードタイプ 0)
        ComPtr<IMFMediaType> outputType;
        MFCreateMediaType(&outputType);
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        outputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bitrate_ / 8);
        outputType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0); // raw AAC
        if (FAILED(transform_->SetOutputType(0, outputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        encoderName_     = "mf_aac_encoder";
        streamTimeBase_  = {1, sampleRate_};
        return true;
    }

    EncodedPacket encode(const AudioFrame& frame) override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) return pcmEncoder_->encode(frame);
        if (!transform_ || !frame.isValid()) return {};

        const int numSamples = frame.numSamples;
        const int ch         = frame.channels;
        const int totalBytes = numSamples * ch * 2;
        std::vector<uint8_t> pcmData(totalBytes);

        // フレームフォーマットに応じて S16LE インターリーブに変換
        if (frame.format == SampleFormat::S16 && !frame.data.empty()) {
            // すでにインターリーブ S16 の場合はそのままコピー
            pcmData.assign(frame.data[0].begin(), frame.data[0].end());
        } else if (frame.format == SampleFormat::FLTP &&
                   frame.data.size() >= static_cast<size_t>(ch)) {
            // float planar → S16 interleaved 変換
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < ch; ++c) {
                    const float* plane = reinterpret_cast<const float*>(frame.data[c].data());
                    const float v      = std::max(-1.0f, std::min(1.0f, plane[i]));
                    const int16_t s    = static_cast<int16_t>(v * 32767.0f);
                    pcmData[(i * ch + c) * 2]     = static_cast<uint8_t>(s & 0xFF);
                    pcmData[(i * ch + c) * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
                }
            }
        } else {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // サンプル時刻・duration を HNS で算出
        const int64_t sampleTimeHns = ptsToHns(frame.pts, frame.timeBase);
        const int64_t durationHns   = (frame.sampleRate > 0)
            ? (static_cast<int64_t>(numSamples) * 10000000LL / frame.sampleRate)
            : 0;

        auto input = createSampleFromBytes(
            pcmData.data(), static_cast<DWORD>(totalBytes),
            sampleTimeHns, durationHns);
        if (!input) { lastError_ = PbveError::EncodeFailed; return {}; }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        if (FAILED(hr)) { lastError_ = PbveError::EncodeFailed; return {}; }

        return pullOneEncodedPacket();
    }

    EncodedPacket drain() override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) return pcmEncoder_->drain();
        if (!transform_) return {};
        // ドレイン: エンコーダ内部のバッファを全て吐き出す
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneEncodedPacket();
    }

    std::string getEncoderName() const override {
        if (pcmEncoder_) return pcmEncoder_->getEncoderName();
        return encoderName_;
    }
    PbveError getLastError() const override {
        if (pcmEncoder_) return pcmEncoder_->getLastError();
        return lastError_;
    }

    void close() override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) { pcmEncoder_->close(); return; }
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
    }

private:
    EncodedPacket pullOneEncodedPacket() {
        MFT_OUTPUT_DATA_BUFFER out{};
        out.dwStreamID = 0;
        out.pSample    = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr   = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        LONGLONG sampleTime = 0, sampleDuration = 0;
        sample->GetSampleTime(&sampleTime);
        sample->GetSampleDuration(&sampleDuration);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        BYTE* data = nullptr; DWORD maxLen = 0, curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        EncodedPacket pkt;
        pkt.streamIndex = 1; // 音声は通常 stream 1
        pkt.timeBase    = streamTimeBase_;
        pkt.pts         = hnsToPts(sampleTime, streamTimeBase_);
        pkt.dts         = pkt.pts;
        pkt.duration    = hnsToPts(sampleDuration, streamTimeBase_);
        pkt.kind        = EncodedMediaKind::Audio;
        pkt.audioCodec  = AudioCodec::AAC;
        pkt.sampleRate  = sampleRate_;
        pkt.channels    = channels_;
        pkt.bitrate     = bitrate_;
        pkt.data.assign(data, data + curLen);
        // IMFSample の COM ライフタイムを shared_ptr で管理
        pkt.nativeSampleRef = makeNativeSampleRef(sample.Get());

        contiguous->Unlock();
        return pkt;
    }

    ComPtr<IMFTransform> transform_;
    std::string encoderName_;
    PbveError lastError_        = PbveError::CodecNotFound;
    TimeBase streamTimeBase_    = {1, 44100};
    int sampleRate_             = 44100;
    int channels_               = 2;
    int bitrate_                = 128000;
    /// PCM パススルーエンコーダー（PCM 系コーデック選択時のみ非 null）
    std::unique_ptr<WinPCMAudioEncoderProvider> pcmEncoder_;
};

// ============================================================
// WinAudioDecoderProvider: MFT を使った AAC → PCM デコーダ
// ============================================================
class WinAudioDecoderProvider final : public INativeAudioDecoder {
public:
    ~WinAudioDecoderProvider() override { close(); }

    bool init(const AudioStreamInfo& streamInfo) override {
        sampleRate_     = streamInfo.sampleRate > 0 ? streamInfo.sampleRate : 44100;
        channels_       = streamInfo.channels > 0 ? streamInfo.channels : 2;
        streamTimeBase_ = streamInfo.timeBase;

        // PCM 系コーデックはパススルー処理（MFT 不要）
        if (streamInfo.codec == AudioCodec::PCM_S16LE ||
            streamInfo.codec == AudioCodec::PCM_S24LE ||
            streamInfo.codec == AudioCodec::PCM_S32LE ||
            streamInfo.codec == AudioCodec::PCM_F32LE) {
            isPCM_       = true;
            decoderName_ = "pcm_passthrough";
            lastError_   = PbveError::None;
            return true;
        }

        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // Windows 標準 AAC デコーダ MFT (CLSID_CMSAACDecMFT は wmcodecdsp.h で定義)
        HRESULT hr = CoCreateInstance(
            CLSID_CMSAACDecMFT, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            // AAC 以外のコーデックやシステム非対応の場合は失敗
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 入力タイプ: AAC (ADTS 形式: ペイロードタイプ 1)
        ComPtr<IMFMediaType> inputType;
        MFCreateMediaType(&inputType);
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inputType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 1); // ADTS
        if (FAILED(transform_->SetInputType(0, inputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力タイプ: PCM 16bit（利用可能なタイプを順番に試す）
        bool outputSet = false;
        for (DWORD i = 0; ; ++i) {
            ComPtr<IMFMediaType> outType;
            if (FAILED(transform_->GetOutputAvailableType(0, i, &outType))) break;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (subtype == MFAudioFormat_PCM) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputSet = true;
                    break;
                }
            }
        }
        if (!outputSet) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        decoderName_ = "mf_aac_decoder";
        return true;
    }

    void flush() override {
        // PCM パススルーの場合はフラッシュ不要
        if (isPCM_) return;
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        }
    }

    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // PCM の場合はパケットデータをそのまま AudioFrame にラップする
        if (isPCM_) {
            if (packet.data.empty()) return {};
            AudioFrame frame;
            frame.pts        = packet.pts;
            frame.timeBase   = streamTimeBase_;
            frame.sampleRate = sampleRate_;
            frame.channels   = channels_;
            frame.format     = SampleFormat::S16;
            // サンプル数 = バイト数 / (チャンネル数 × 2バイト/サンプル)
            frame.numSamples = static_cast<int>(packet.data.size()) / (channels_ * 2);
            frame.data.resize(1);
            frame.data[0]    = packet.data;
            return frame;
        }

        if (!transform_) return {};

        // パケットデータを IMFSample に変換して入力
        auto input = createSampleFromBytes(
            packet.data.data(),
            static_cast<DWORD>(packet.data.size()),
            ptsToHns(packet.pts, streamTimeBase_),
            packet.duration > 0 ? ptsToHns(packet.duration, streamTimeBase_) : 0);
        if (!input) { lastError_ = PbveError::DecodeFailed; return {}; }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        if (FAILED(hr)) { lastError_ = PbveError::DecodeFailed; return {}; }

        return pullOneAudioFrame();
    }

    AudioFrame drain() override {
        // PCM パススルーの場合はドレイン不要
        if (isPCM_) return {};
        if (!transform_) return {};
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneAudioFrame();
    }

    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        // PCM パススルーの場合は MFT を使っていないため、リセット不要
        if (isPCM_) return;
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
    }

private:
    AudioFrame pullOneAudioFrame() {
        MFT_OUTPUT_DATA_BUFFER out{};
        out.pSample = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr   = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous))) { return {}; }

        BYTE* data = nullptr; DWORD maxLen = 0, curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) { return {}; }

        AudioFrame frame;
        frame.pts        = hnsToPts(sampleTime, streamTimeBase_);
        frame.timeBase   = streamTimeBase_;
        frame.sampleRate = sampleRate_;
        frame.channels   = channels_;
        frame.format     = SampleFormat::S16;
        frame.numSamples = curLen / (channels_ * 2);
        frame.data.resize(1);
        frame.data[0].assign(data, data + curLen);

        contiguous->Unlock();
        return frame;
    }

    ComPtr<IMFTransform> transform_;
    std::string decoderName_;
    PbveError lastError_    = PbveError::CodecNotFound;
    TimeBase streamTimeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    bool isPCM_             = false; ///< PCM パススルーモードフラグ
};

} // namespace

std::unique_ptr<INativeVideoDecoder> createWinVideoDecoderProvider() {
    return std::make_unique<WinVideoDecoderProvider>();
}

std::unique_ptr<INativeVideoEncoder> createWinVideoEncoderProvider() {
    return std::make_unique<WinVideoEncoderProvider>();
}

std::unique_ptr<INativeAudioDecoder> createWinAudioDecoderProvider() {
    return std::make_unique<WinAudioDecoderProvider>();
}

std::unique_ptr<INativeAudioEncoder> createWinAudioEncoderProvider() {
    return std::make_unique<WinAudioEncoderProvider>();
}

} // namespace pbve

#endif
