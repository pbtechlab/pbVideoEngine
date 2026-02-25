#include "providers/ProviderFactory.h"

#if defined(__APPLE__)

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#include <VideoToolbox/VideoToolbox.h>
#include <AudioToolbox/AudioToolbox.h>  // AudioConverter (AAC エンコード/デコード)

#include <arpa/inet.h>   // htonl
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace pbve {

namespace {

// ============================================================
// 共通ユーティリティ
// ============================================================

struct DecodedPixelBuffer {
    CVPixelBufferRef pixelBuffer = nullptr;
    int64_t pts = 0;
};

struct OwnedPlanes {
    std::vector<std::vector<uint8_t>> planes;
};

/// データが Annex-B 形式か判定する
static bool isAnnexB(const std::vector<uint8_t>& data) {
    if (data.size() < 4) return false;
    for (size_t i = 0; i + 3 < data.size() && i < 16; ++i) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) return true;
        if (i + 4 < data.size() && data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 0 && data[i + 3] == 1) return true;
    }
    return false;
}

/// length-prefix をバッファに追記する（ビッグエンディアン）
static void appendLength(std::vector<uint8_t>& out, uint32_t len, int n) {
    for (int i = n - 1; i >= 0; --i) {
        out.push_back(static_cast<uint8_t>((len >> (8 * i)) & 0xFF));
    }
}

/// Annex-B 形式を length-prefixed 形式に変換する
static std::vector<uint8_t> annexBToLengthPrefixed(const std::vector<uint8_t>& in, int nalLengthSize) {
    std::vector<uint8_t> out;
    if (nalLengthSize <= 0) nalLengthSize = 4;

    auto findStart = [&in](size_t from) -> size_t {
        for (size_t i = from; i + 3 < in.size(); ++i) {
            if (in[i] == 0 && in[i + 1] == 0 && in[i + 2] == 1) return i;
            if (i + 4 < in.size() && in[i] == 0 && in[i + 1] == 0 && in[i + 2] == 0 && in[i + 3] == 1) return i;
        }
        return in.size();
    };
    auto skipStart = [&in](size_t pos) -> size_t {
        if (pos + 3 < in.size() && in[pos] == 0 && in[pos + 1] == 0 && in[pos + 2] == 1) return pos + 3;
        if (pos + 4 < in.size() && in[pos] == 0 && in[pos + 1] == 0 && in[pos + 2] == 0 && in[pos + 3] == 1) return pos + 4;
        return pos;
    };

    size_t pos = findStart(0);
    while (pos < in.size()) {
        size_t nalBegin = skipStart(pos);
        size_t next = findStart(nalBegin);
        size_t nalEnd = (next == in.size()) ? in.size() : next;
        while (nalEnd > nalBegin && in[nalEnd - 1] == 0) --nalEnd;
        if (nalEnd > nalBegin) {
            const uint32_t len = static_cast<uint32_t>(nalEnd - nalBegin);
            appendLength(out, len, nalLengthSize);
            out.insert(out.end(), in.begin() + nalBegin, in.begin() + nalEnd);
        }
        pos = next;
    }
    return out;
}

/// codecConfig (length-prefixed) から CMVideoFormatDescriptionRef を構築する
static bool buildVideoFormatDescriptionFromCodecConfig(
    VideoCodec codec,
    const std::vector<uint8_t>& codecConfig,
    int nalLengthSize,
    CMVideoFormatDescriptionRef* outDesc)
{
    if (!outDesc || codecConfig.empty()) return false;
    if (nalLengthSize <= 0) nalLengthSize = 4;

    std::vector<std::vector<uint8_t>> sets;
    for (size_t i = 0; i + static_cast<size_t>(nalLengthSize) <= codecConfig.size();) {
        uint32_t len = 0;
        for (int b = 0; b < nalLengthSize; ++b) {
            len = (len << 8) | codecConfig[i + b];
        }
        i += nalLengthSize;
        if (i + len > codecConfig.size()) break;
        sets.emplace_back(codecConfig.begin() + i, codecConfig.begin() + i + len);
        i += len;
    }
    if (sets.empty()) return false;

    std::vector<const uint8_t*> ptrs;
    std::vector<size_t> sizes;
    ptrs.reserve(sets.size());
    sizes.reserve(sets.size());
    for (const auto& s : sets) {
        ptrs.push_back(s.data());
        sizes.push_back(s.size());
    }

    if (codec == VideoCodec::H264) {
        return CMVideoFormatDescriptionCreateFromH264ParameterSets(
                   kCFAllocatorDefault,
                   static_cast<int>(ptrs.size()),
                   ptrs.data(),
                   sizes.data(),
                   nalLengthSize,
                   outDesc) == noErr;
    }
    if (codec == VideoCodec::HEVC) {
#if defined(__MAC_10_13)
        return CMVideoFormatDescriptionCreateFromHEVCParameterSets(
                   kCFAllocatorDefault,
                   static_cast<int>(ptrs.size()),
                   ptrs.data(),
                   sizes.data(),
                   nalLengthSize,
                   nullptr,
                   outDesc) == noErr;
#endif
    }
    return false;
}

// ============================================================
// MacVideoToolboxDecoderProvider（動画デコード）
// ============================================================

class MacVideoToolboxDecoderProvider final : public INativeVideoDecoder {
public:
    ~MacVideoToolboxDecoderProvider() override { close(); }

    bool init(const VideoStreamInfo& streamInfo, HwAccelManager*, const std::vector<HwAccelType>& priority) override {
        OSType codecType = 0;
        switch (streamInfo.codec) {
            case VideoCodec::H264: codecType = kCMVideoCodecType_H264; break;
            case VideoCodec::HEVC: codecType = kCMVideoCodecType_HEVC; break;
            case VideoCodec::ProRes:
                // VideoToolbox は全 ProRes プロファイルを自動判別してデコードする
                // avcC/hvcC 形式でないため buildVideoFormatDescriptionFromCodecConfig は使えない
                // kCMVideoCodecType_AppleProRes422 で初期化し、実際のプロファイルは VideoToolbox が判断する
                codecType = kCMVideoCodecType_AppleProRes422;
                break;
            default:
                lastError_ = PbveError::CodecNotFound;
                return false;
        }

        streamTimeBase_ = streamInfo.timeBase;
        videoCodec_ = streamInfo.codec;
        nalLengthSize_ = streamInfo.nalLengthSize > 0 ? streamInfo.nalLengthSize : 4;

        const int width = streamInfo.width > 0 ? streamInfo.width : 16;
        const int height = streamInfo.height > 0 ? streamInfo.height : 16;

        OSStatus status = noErr;
        if (!buildVideoFormatDescriptionFromCodecConfig(streamInfo.codec, streamInfo.codecConfig, nalLengthSize_, &formatDesc_)) {
            status = CMVideoFormatDescriptionCreate(
                kCFAllocatorDefault,
                codecType,
                width,
                height,
                nullptr,
                &formatDesc_);
        }
        if (status != noErr) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力ピクセルフォーマットを NV12 に指定する
        CFMutableDictionaryRef destinationAttrs = CFDictionaryCreateMutable(
            kCFAllocatorDefault,
            2,
            &kCFTypeDictionaryKeyCallBacks,
            &kCFTypeDictionaryValueCallBacks);
        if (!destinationAttrs) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        SInt32 pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        CFNumberRef pixelFormatNum = CFNumberCreate(
            kCFAllocatorDefault,
            kCFNumberSInt32Type,
            &pixelFormat);
        if (pixelFormatNum) {
            CFDictionarySetValue(destinationAttrs, kCVPixelBufferPixelFormatTypeKey, pixelFormatNum);
            CFRelease(pixelFormatNum);
        }

        VTDecompressionOutputCallbackRecord cb{};
        cb.decompressionOutputCallback = &MacVideoToolboxDecoderProvider::decompressionCallback;
        cb.decompressionOutputRefCon = this;

        // priority から SW 強制指定かどうかを判断する
        // priority が空、または HwAccelType::VideoToolbox を含む場合は HW を最初に試みる
        bool forceSwOnly = false;
        if (!priority.empty() && priority[0] == HwAccelType::None) {
            // 先頭が None で VideoToolbox が含まれていない場合のみ SW 強制
            bool hasHwEntry = false;
            for (const auto& t : priority) {
                if (t != HwAccelType::None) { hasHwEntry = true; break; }
            }
            forceSwOnly = !hasHwEntry;
        }

        // HW アクセラレーションを要求してセッション生成を試みる（SW 強制でない限り）
        OSStatus hwStatus = -1;  // noErr でない初期値
        if (!forceSwOnly) {
            CFMutableDictionaryRef decoderSpec = CFDictionaryCreateMutable(
                kCFAllocatorDefault, 1,
                &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks);
            if (decoderSpec) {
                CFDictionarySetValue(decoderSpec,
                    kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder,
                    kCFBooleanTrue);

                hwStatus = VTDecompressionSessionCreate(
                    kCFAllocatorDefault,
                    formatDesc_,
                    decoderSpec,
                    destinationAttrs,
                    &cb,
                    &session_);
                CFRelease(decoderSpec);

                if (hwStatus != noErr) {
                    // HW セッション作成失敗: SW フォールバックを試みる
                    if (session_) {
                        VTDecompressionSessionInvalidate(session_);
                        CFRelease(session_);
                        session_ = nullptr;
                    }
                }
            }
        }

        // HW 失敗または SW 強制の場合は specification なしで再試行する
        bool usedSwFallback = false;
        if (forceSwOnly || hwStatus != noErr) {
            status = VTDecompressionSessionCreate(
                kCFAllocatorDefault,
                formatDesc_,
                nullptr,
                destinationAttrs,
                &cb,
                &session_);
            usedSwFallback = true;
        } else {
            status = hwStatus;
        }

        CFRelease(destinationAttrs);

        if (status != noErr || !session_) {
            // SW も失敗: エラーログを出して終了する
            fprintf(stderr, "[pbve] VideoToolbox decode init failed: OSStatus=%d\n",
                    static_cast<int>(status));
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // フォールバックが発生した場合はその旨をログに出す
        if (!forceSwOnly && hwStatus != noErr && usedSwFallback) {
            fprintf(stderr,
                    "[pbve] VideoToolbox SW decode (HW unavailable): OSStatus=%d\n",
                    static_cast<int>(hwStatus));
            activeHwAccel_ = HwAccelType::None;
        } else if (!usedSwFallback) {
            // HW セッション作成成功: 実際の使用状況を確認して記録する
            CFBooleanRef usingHW = nullptr;
            if (VTSessionCopyProperty(session_,
                    kVTDecompressionPropertyKey_UsingHardwareAcceleratedVideoDecoder,
                    kCFAllocatorDefault, &usingHW) == noErr && usingHW) {
                activeHwAccel_ = (usingHW == kCFBooleanTrue)
                    ? HwAccelType::VideoToolbox
                    : HwAccelType::None;
                CFRelease(usingHW);
            } else {
                // プロパティ取得失敗時は VideoToolbox として扱う
                activeHwAccel_ = HwAccelType::VideoToolbox;
            }
        } else {
            // SW 強制指定
            activeHwAccel_ = HwAccelType::None;
        }

        decoderName_ = (activeHwAccel_ == HwAccelType::VideoToolbox)
            ? "videotoolbox_hw"
            : "videotoolbox_sw";
        return true;
    }

    void flush() override {
        if (!session_) return;

        VTDecompressionSessionWaitForAsynchronousFrames(session_);
        VTDecompressionSessionFinishDelayedFrames(session_);

        std::lock_guard<std::mutex> lock(queueMutex_);
        for (auto& item : decodedQueue_) {
            if (item.pixelBuffer) {
                CFRelease(item.pixelBuffer);
                item.pixelBuffer = nullptr;
            }
        }
        decodedQueue_.clear();
    }

    VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // NV12 デコードモード: Demuxer が AVFoundation でデコードした CVPixelBufferRef を渡してくる
        if (packet.pixelBufferRef) {
            auto pb = reinterpret_cast<CVPixelBufferRef>(packet.pixelBufferRef.get());
            return pixelBufferToVideoFrame(pb, packet.pts);
        }

        if (!session_ || !formatDesc_ || packet.data.empty()) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        const std::vector<uint8_t> normalized = isAnnexB(packet.data)
            ? annexBToLengthPrefixed(packet.data, nalLengthSize_)
            : packet.data;
        if (normalized.empty()) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        CMBlockBufferRef block = nullptr;
        OSStatus status = CMBlockBufferCreateWithMemoryBlock(
            kCFAllocatorDefault,
            nullptr,
            normalized.size(),
            kCFAllocatorDefault,
            nullptr,
            0,
            normalized.size(),
            0,
            &block);
        if (status != noErr || !block) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        status = CMBlockBufferReplaceDataBytes(normalized.data(), block, 0, normalized.size());
        if (status != noErr) {
            CFRelease(block);
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        const size_t sampleSize = normalized.size();

        const CMTime pts = CMTimeMake(
            packet.pts * static_cast<int64_t>(streamTimeBase_.num),
            streamTimeBase_.den > 0 ? streamTimeBase_.den : 1);
        CMTime duration = kCMTimeInvalid;
        if (packet.duration > 0) {
            duration = CMTimeMake(
                packet.duration * static_cast<int64_t>(streamTimeBase_.num),
                streamTimeBase_.den > 0 ? streamTimeBase_.den : 1);
        }

        CMSampleTimingInfo timingInfo{};
        timingInfo.presentationTimeStamp = pts;
        timingInfo.duration = duration;
        timingInfo.decodeTimeStamp = kCMTimeInvalid;

        CMSampleBufferRef sample = nullptr;
        status = CMSampleBufferCreateReady(
            kCFAllocatorDefault,
            block,
            formatDesc_,
            1,
            1,
            &timingInfo,
            1,
            &sampleSize,
            &sample);

        CFRelease(block);

        if (status != noErr || !sample) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        auto* sourcePts = new int64_t(packet.pts);
        VTDecodeInfoFlags infoFlags = 0;
        status = VTDecompressionSessionDecodeFrame(
            session_,
            sample,
            kVTDecodeFrame_EnableAsynchronousDecompression,
            sourcePts,
            &infoFlags);

        CFRelease(sample);

        if (status != noErr) {
            delete sourcePts;
            fprintf(stderr, "[VT] VTDecompressionSessionDecodeFrame 失敗: status=%d pts=%lld\n",
                    (int)status, (long long)packet.pts);
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        VTDecompressionSessionWaitForAsynchronousFrames(session_);

        auto frame = popDecodedFrame();
        if (!frame.isValid()) {
            lastError_ = PbveError::DecodeFailed;
        }
        return frame;
    }

    VideoFrame drain() override {
        if (!session_) return {};

        VTDecompressionSessionFinishDelayedFrames(session_);
        VTDecompressionSessionWaitForAsynchronousFrames(session_);
        return popDecodedFrame();
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        flush();

        if (session_) {
            VTDecompressionSessionInvalidate(session_);
            CFRelease(session_);
            session_ = nullptr;
        }
        if (formatDesc_) {
            CFRelease(formatDesc_);
            formatDesc_ = nullptr;
        }

        activeHwAccel_ = HwAccelType::None;
    }

private:
    /// VTDecompressionSession の非同期デコードコールバック
    static void decompressionCallback(
        void* decompressionOutputRefCon,
        void* sourceFrameRefCon,
        OSStatus status,
        VTDecodeInfoFlags,
        CVImageBufferRef imageBuffer,
        CMTime,
        CMTime) {
        auto* self = static_cast<MacVideoToolboxDecoderProvider*>(decompressionOutputRefCon);

        std::unique_ptr<int64_t> ptsHolder(static_cast<int64_t*>(sourceFrameRefCon));
        if (!self || status != noErr || !imageBuffer) {
            int64_t pts = ptsHolder ? *ptsHolder : -1;
            if (status != noErr) {
                fprintf(stderr, "[VT] decompressionCallback エラー: status=%d pts=%lld\n",
                        (int)status, (long long)pts);
            }
            return;
        }

        auto pb = reinterpret_cast<CVPixelBufferRef>(imageBuffer);
        CFRetain(pb);

        DecodedPixelBuffer item;
        item.pixelBuffer = pb;
        item.pts = ptsHolder ? *ptsHolder : 0;

        std::lock_guard<std::mutex> lock(self->queueMutex_);
        // PTS 順を維持して挿入する（B フレーム対策）
        auto it = std::lower_bound(
            self->decodedQueue_.begin(), self->decodedQueue_.end(), item,
            [](const DecodedPixelBuffer& a, const DecodedPixelBuffer& b) {
                return a.pts < b.pts;
            });
        self->decodedQueue_.insert(it, item);
    }

    /// CVPixelBufferRef と PTS から VideoFrame を構築するヘルパー
    VideoFrame pixelBufferToVideoFrame(CVPixelBufferRef pb, int64_t pts) {
        if (!pb) return {};

        const size_t planeCount = CVPixelBufferGetPlaneCount(pb);
        CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);

        auto owner = std::make_shared<OwnedPlanes>();
        VideoFrame out;
        out.pts = pts;
        out.timeBase = streamTimeBase_;
        out.width = static_cast<int>(CVPixelBufferGetWidth(pb));
        out.height = static_cast<int>(CVPixelBufferGetHeight(pb));

        if (planeCount >= 2) {
            out.format = PixelFormat::NV12;
            owner->planes.resize(2);
            const uint8_t* yBase = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
            const size_t yStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
            const size_t yHeight = CVPixelBufferGetHeightOfPlane(pb, 0);
            owner->planes[0].assign(yBase, yBase + yStride * yHeight);
            const uint8_t* uvBase = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
            const size_t uvStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
            const size_t uvHeight = CVPixelBufferGetHeightOfPlane(pb, 1);
            owner->planes[1].assign(uvBase, uvBase + uvStride * uvHeight);
            out.data = {owner->planes[0].data(), owner->planes[1].data()};
            out.linesize = {static_cast<int>(yStride), static_cast<int>(uvStride)};
        } else {
            out.format = PixelFormat::BGRA;
            owner->planes.resize(1);
            const uint8_t* base = static_cast<const uint8_t*>(CVPixelBufferGetBaseAddress(pb));
            const size_t stride = CVPixelBufferGetBytesPerRow(pb);
            const size_t height = CVPixelBufferGetHeight(pb);
            owner->planes[0].assign(base, base + stride * height);
            out.data = {owner->planes[0].data()};
            out.linesize = {static_cast<int>(stride)};
        }

        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        out.hwFrameRef = owner;
        return out;
    }

    /// デコード済みキューから VideoFrame を取り出す
    VideoFrame popDecodedFrame() {
        DecodedPixelBuffer item;
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            if (decodedQueue_.empty()) {
                return {};
            }
            item = decodedQueue_.front();
            decodedQueue_.pop_front();
        }

        if (!item.pixelBuffer) return {};

        VideoFrame out = pixelBufferToVideoFrame(item.pixelBuffer, item.pts);
        CFRelease(item.pixelBuffer);
        return out;
    }

    VTDecompressionSessionRef session_ = nullptr;
    CMVideoFormatDescriptionRef formatDesc_ = nullptr;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string decoderName_;
    PbveError lastError_ = PbveError::None;
    TimeBase streamTimeBase_;
    VideoCodec videoCodec_ = VideoCodec::None;
    int nalLengthSize_ = 4;

    std::mutex queueMutex_;
    std::deque<DecodedPixelBuffer> decodedQueue_;
};

// ============================================================
// MacVideoToolboxEncoderProvider（動画エンコード）
// ============================================================

class MacVideoToolboxEncoderProvider final : public INativeVideoEncoder {
public:
    ~MacVideoToolboxEncoderProvider() override { close(); }

    bool init(const VideoEncodeSettings& settings,
              HwAccelManager*) override {
        OSType codecType = 0;
        switch (settings.codec) {
            case VideoCodec::H264: codecType = kCMVideoCodecType_H264; break;
            case VideoCodec::HEVC: codecType = kCMVideoCodecType_HEVC; break;
            case VideoCodec::ProRes: {
                // ProResProfile に応じたコーデックタイプを選択する
                // Apple Silicon では VideoToolbox が内部的にハードウェアを使用する
                switch (settings.proResProfile) {
                    case ProResProfile::Proxy:
                        codecType = kCMVideoCodecType_AppleProRes422Proxy;
                        break;
                    case ProResProfile::LT:
                        codecType = kCMVideoCodecType_AppleProRes422LT;
                        break;
                    case ProResProfile::Standard:
                        codecType = kCMVideoCodecType_AppleProRes422;
                        break;
                    case ProResProfile::HQ:
                        codecType = kCMVideoCodecType_AppleProRes422HQ;
                        break;
                    case ProResProfile::XQ:  // XQ と _4444 は同値（enum value = 4）
                    // ProRes 4444 / 4444 XQ
                        codecType = kCMVideoCodecType_AppleProRes4444;
                        break;
                    default:
                        // デフォルトは Standard (422) を使用する
                        codecType = kCMVideoCodecType_AppleProRes422;
                        break;
                }
                break;
            }
            default:
                lastError_ = PbveError::CodecNotFound;
                return false;
        }

        videoCodec_ = settings.codec;

        const int width = settings.width > 0 ? settings.width : 16;
        const int height = settings.height > 0 ? settings.height : 16;

        // デコーダと同様にデフォルトで HW を優先する
        // preferredHwAccel == None は「指定なし」として扱いHWを試みる
        // 明示的に SW 強制するには allowHwFallback=false かつ preferredHwAccel==None のみ
        const bool preferHW = (settings.preferredHwAccel != HwAccelType::None)
                              || settings.allowHwFallback;  // None+fallback許可=HW優先（デフォルト）
        const bool allowSwFallback = settings.allowHwFallback;

        OSStatus status = noErr;

        if (preferHW) {
            // HW アクセラレーターを優先使用するよう RequireHardwareAcceleratedVideoEncoder を指定する
            CFMutableDictionaryRef encoderSpec = CFDictionaryCreateMutable(
                kCFAllocatorDefault, 1,
                &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks);
            if (encoderSpec) {
                CFDictionarySetValue(encoderSpec,
                    kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder,
                    kCFBooleanTrue);

                status = VTCompressionSessionCreate(
                    kCFAllocatorDefault,
                    width, height, codecType,
                    encoderSpec,
                    nullptr, nullptr,
                    &MacVideoToolboxEncoderProvider::compressionCallback,
                    this,
                    &session_);
                CFRelease(encoderSpec);
            }
        }

        // HW セッション作成失敗、または SW 優先の場合は specification なしで再試行する
        if (status != noErr || !preferHW) {
            if (session_) {
                // 既にセッションが存在する場合は解放してからやり直す
                VTCompressionSessionInvalidate(session_);
                CFRelease(session_);
                session_ = nullptr;
            }

            if (!preferHW || allowSwFallback) {
                status = VTCompressionSessionCreate(
                    kCFAllocatorDefault,
                    width, height, codecType,
                    nullptr, nullptr, nullptr,
                    &MacVideoToolboxEncoderProvider::compressionCallback,
                    this,
                    &session_);
            }
        }

        if (status != noErr || !session_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        width_ = width;
        height_ = height;
        streamTimeBase_ = (settings.frameRate.num > 0 && settings.frameRate.den > 0)
            ? TimeBase{settings.frameRate.den, settings.frameRate.num}
            : TimeBase{1, 10000000};

        VTSessionSetProperty(session_, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse);
        VTSessionSetProperty(session_, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);

        // ProRes は CRF/ビットレート指定ではなく品質ベースのコーデックのため
        // ビットレート設定をスキップする（VideoToolbox が自動で最適な品質を選択する）
        if (settings.bitrate > 0 && settings.codec != VideoCodec::ProRes) {
            CFNumberRef br = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &settings.bitrate);
            if (br) {
                VTSessionSetProperty(session_, kVTCompressionPropertyKey_AverageBitRate, br);
                CFRelease(br);
            }
        }
        VTCompressionSessionPrepareToEncodeFrames(session_);

        // HW/SW の実際の使用状況を確認して記録する
        CFBooleanRef usingHW = nullptr;
        if (VTSessionCopyProperty(session_,
                kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                kCFAllocatorDefault, &usingHW) == noErr && usingHW) {
            activeHwAccel_ = (usingHW == kCFBooleanTrue)
                ? HwAccelType::VideoToolbox
                : HwAccelType::None;
            CFRelease(usingHW);
        } else {
            // プロパティ取得失敗時は VideoToolbox として扱う
            activeHwAccel_ = HwAccelType::VideoToolbox;
        }
        encoderName_ = (activeHwAccel_ == HwAccelType::VideoToolbox)
            ? "videotoolbox_hw"
            : "videotoolbox_sw";
        return true;
    }

    EncodedPacket encode(const VideoFrame& frame) override {
        if (!session_ || !frame.isValid()) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        CVPixelBufferRef pb = createPixelBufferFromFrame(frame);
        if (!pb) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        const int64_t hns = static_cast<int64_t>(frame.presentationTimeSec() * 10000000.0);
        auto* sourcePts = new int64_t(frame.pts);
        VTEncodeInfoFlags flags = 0;
        const CMTime pts = CMTimeMake(hns, 10000000);
        const OSStatus status = VTCompressionSessionEncodeFrame(
            session_,
            pb,
            pts,
            kCMTimeInvalid,
            nullptr,
            sourcePts,
            &flags);
        CFRelease(pb);

        if (status != noErr) {
            delete sourcePts;
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        VTCompressionSessionCompleteFrames(session_, pts);
        return popEncodedPacket();
    }

    EncodedPacket drain() override {
        if (session_) {
            VTCompressionSessionCompleteFrames(session_, kCMTimeInvalid);
        }
        return popEncodedPacket();
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            encodedQueue_.clear();
        }
        if (session_) {
            VTCompressionSessionInvalidate(session_);
            CFRelease(session_);
            session_ = nullptr;
        }
        activeHwAccel_ = HwAccelType::None;
    }

private:
    /// VTCompressionSession のエンコード完了コールバック
    static void compressionCallback(
        void* outputCallbackRefCon,
        void* sourceFrameRefCon,
        OSStatus status,
        VTEncodeInfoFlags,
        CMSampleBufferRef sampleBuffer)
    {
        auto* self = static_cast<MacVideoToolboxEncoderProvider*>(outputCallbackRefCon);
        std::unique_ptr<int64_t> inputPts(static_cast<int64_t*>(sourceFrameRefCon));
        if (!self || status != noErr || !sampleBuffer || !CMSampleBufferDataIsReady(sampleBuffer)) {
            return;
        }

        EncodedPacket pkt;
        pkt.streamIndex = self->streamIndex_;
        pkt.timeBase = self->streamTimeBase_;
        pkt.pts = inputPts ? *inputPts : 0;
        pkt.dts = pkt.pts;

        // エンコードパケットのメタデータをセット
        pkt.kind = EncodedMediaKind::Video;
        pkt.videoCodec = self->videoCodec_;
        pkt.width = self->width_;
        pkt.height = self->height_;

        CMTime dur = CMSampleBufferGetDuration(sampleBuffer);
        if (CMTIME_IS_NUMERIC(dur)) {
            pkt.duration = secondsToPts(CMTimeGetSeconds(dur), pkt.timeBase);
        }

        // キーフレーム判定
        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
        bool notSync = false;
        if (attachments && CFArrayGetCount(attachments) > 0) {
            CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
            if (dict) {
                CFBooleanRef b = (CFBooleanRef)CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
                notSync = (b == kCFBooleanTrue);
            }
        }
        pkt.isKeyFrame = !notSync;

        // キーフレームの場合、CMFormatDescription から SPS/PPS を抽出して codecConfig にセットする
        if (pkt.isKeyFrame) {
            CMVideoFormatDescriptionRef fmtDesc = CMSampleBufferGetFormatDescription(sampleBuffer);
            if (fmtDesc) {
                if (self->videoCodec_ == VideoCodec::H264) {
                    // H.264 の場合、全パラメータセット（SPS/PPS）を length-prefixed 形式で格納する
                    size_t paramCount = 0;
                    CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                        fmtDesc, 0, nullptr, nullptr, &paramCount, nullptr);
                    for (size_t i = 0; i < paramCount; ++i) {
                        const uint8_t* paramData = nullptr;
                        size_t paramSize = 0;
                        int nalLen = 4;
                        OSStatus paramStatus =
                            CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                                fmtDesc, i, &paramData, &paramSize, nullptr, &nalLen);
                        if (paramStatus == noErr && paramData && paramSize > 0) {
                            // ビッグエンディアンの length-prefix を付けて追記する
                            uint32_t len = htonl(static_cast<uint32_t>(paramSize));
                            const uint8_t* lenBytes = reinterpret_cast<const uint8_t*>(&len);
                            pkt.codecConfig.insert(pkt.codecConfig.end(), lenBytes, lenBytes + 4);
                            pkt.codecConfig.insert(pkt.codecConfig.end(), paramData, paramData + paramSize);
                        }
                    }
                } else if (self->videoCodec_ == VideoCodec::HEVC) {
#if defined(__MAC_10_13)
                    // HEVC の場合、VPS/SPS/PPS を length-prefixed 形式で格納する
                    size_t paramCount = 0;
                    CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                        fmtDesc, 0, nullptr, nullptr, &paramCount, nullptr);
                    for (size_t i = 0; i < paramCount; ++i) {
                        const uint8_t* paramData = nullptr;
                        size_t paramSize = 0;
                        int nalLen = 4;
                        OSStatus paramStatus =
                            CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                                fmtDesc, i, &paramData, &paramSize, nullptr, &nalLen);
                        if (paramStatus == noErr && paramData && paramSize > 0) {
                            uint32_t len = htonl(static_cast<uint32_t>(paramSize));
                            const uint8_t* lenBytes = reinterpret_cast<const uint8_t*>(&len);
                            pkt.codecConfig.insert(pkt.codecConfig.end(), lenBytes, lenBytes + 4);
                            pkt.codecConfig.insert(pkt.codecConfig.end(), paramData, paramData + paramSize);
                        }
                    }
#endif
                }
            }
        }

        CFRetain(sampleBuffer);
        pkt.nativeSampleRef.reset(
            sampleBuffer,
            [](void* p) {
                if (p) CFRelease(static_cast<CMSampleBufferRef>(p));
            });

        CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sampleBuffer);
        if (!block) return;
        const size_t len = static_cast<size_t>(CMBlockBufferGetDataLength(block));
        pkt.data.resize(len);
        if (len > 0) {
            CMBlockBufferCopyDataBytes(block, 0, len, pkt.data.data());
        }

        std::lock_guard<std::mutex> lock(self->queueMutex_);
        self->encodedQueue_.push_back(std::move(pkt));
    }

    /// VideoFrame から CVPixelBuffer を生成する
    CVPixelBufferRef createPixelBufferFromFrame(const VideoFrame& frame) {
        OSType pixelType = 0;
        if (frame.format == PixelFormat::NV12) pixelType = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
        else if (frame.format == PixelFormat::BGRA || frame.format == PixelFormat::RGBA) pixelType = kCVPixelFormatType_32BGRA;
        else return nullptr;

        CVPixelBufferRef pb = nullptr;
        if (CVPixelBufferCreate(kCFAllocatorDefault, frame.width, frame.height, pixelType, nullptr, &pb) != kCVReturnSuccess || !pb) {
            return nullptr;
        }
        CVPixelBufferLockBaseAddress(pb, 0);

        if (pixelType == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange) {
            if (frame.data.size() < 2 || !frame.data[0] || !frame.data[1]) {
                CVPixelBufferUnlockBaseAddress(pb, 0);
                CFRelease(pb);
                return nullptr;
            }
            uint8_t* yDst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 0));
            uint8_t* uvDst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(pb, 1));
            const size_t yStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
            const size_t uvStride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
            for (int r = 0; r < frame.height; ++r) {
                std::memcpy(yDst + r * yStride, frame.data[0] + r * frame.linesize[0], static_cast<size_t>(frame.width));
            }
            for (int r = 0; r < frame.height / 2; ++r) {
                std::memcpy(uvDst + r * uvStride, frame.data[1] + r * frame.linesize[1], static_cast<size_t>(frame.width));
            }
        } else {
            if (frame.data.empty() || !frame.data[0]) {
                CVPixelBufferUnlockBaseAddress(pb, 0);
                CFRelease(pb);
                return nullptr;
            }
            uint8_t* dst = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pb));
            const size_t dstStride = CVPixelBufferGetBytesPerRow(pb);
            for (int r = 0; r < frame.height; ++r) {
                const uint8_t* src = frame.data[0] + r * frame.linesize[0];
                uint8_t* row = dst + r * dstStride;
                if (frame.format == PixelFormat::BGRA) {
                    std::memcpy(row, src, static_cast<size_t>(frame.width) * 4);
                } else {
                    // RGBA → BGRA 変換
                    for (int x = 0; x < frame.width; ++x) {
                        row[x * 4 + 0] = src[x * 4 + 2];
                        row[x * 4 + 1] = src[x * 4 + 1];
                        row[x * 4 + 2] = src[x * 4 + 0];
                        row[x * 4 + 3] = src[x * 4 + 3];
                    }
                }
            }
        }

        CVPixelBufferUnlockBaseAddress(pb, 0);
        return pb;
    }

    EncodedPacket popEncodedPacket() {
        std::lock_guard<std::mutex> lock(queueMutex_);
        if (encodedQueue_.empty()) return {};
        EncodedPacket pkt = std::move(encodedQueue_.front());
        encodedQueue_.pop_front();
        return pkt;
    }

    VTCompressionSessionRef session_ = nullptr;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string encoderName_;
    PbveError lastError_ = PbveError::None;
    VideoCodec videoCodec_ = VideoCodec::None;
    int width_ = 0;
    int height_ = 0;
    int streamIndex_ = 0;
    TimeBase streamTimeBase_{1, 10000000};
    std::mutex queueMutex_;
    std::deque<EncodedPacket> encodedQueue_;
};

// ============================================================
// MacAudioDecoderProvider（AAC → PCM デコード）
// AudioConverter を使って AAC パケットを PCM (S16) に変換する
// ============================================================

/// AudioConverter の InputDataProc コールバック用コンテキスト
struct AudioDecoderInputContext {
    const uint8_t* data = nullptr;   ///< 現在デコード中の AAC パケットデータ
    UInt32 dataSize = 0;             ///< データサイズ [bytes]
    bool consumed = false;           ///< データを消費済みか
    AudioStreamPacketDescription packetDesc{};  ///< パケット記述子
};

class MacAudioDecoderProvider final : public INativeAudioDecoder {
public:
    ~MacAudioDecoderProvider() override { close(); }

    bool init(const AudioStreamInfo& streamInfo) override {
        // サポートするコーデックは AAC のみ
        if (streamInfo.codec != AudioCodec::AAC) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        sampleRate_ = streamInfo.sampleRate > 0 ? streamInfo.sampleRate : 44100;
        channels_ = streamInfo.channels > 0 ? streamInfo.channels : 2;

        // 入力フォーマット: AAC (MPEG-4)
        AudioStreamBasicDescription inputFormat{};
        inputFormat.mSampleRate = static_cast<Float64>(sampleRate_);
        inputFormat.mFormatID = kAudioFormatMPEG4AAC;
        inputFormat.mChannelsPerFrame = static_cast<UInt32>(channels_);

        // 出力フォーマット: PCM S16 インターリーブ
        AudioStreamBasicDescription outputFormat{};
        outputFormat.mSampleRate = static_cast<Float64>(sampleRate_);
        outputFormat.mFormatID = kAudioFormatLinearPCM;
        outputFormat.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        outputFormat.mBitsPerChannel = 16;
        outputFormat.mChannelsPerFrame = static_cast<UInt32>(channels_);
        outputFormat.mFramesPerPacket = 1;
        outputFormat.mBytesPerFrame = static_cast<UInt32>(channels_ * 2);
        outputFormat.mBytesPerPacket = outputFormat.mBytesPerFrame;

        OSStatus status = AudioConverterNew(&inputFormat, &outputFormat, &converter_);
        if (status != noErr) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        timeBase_ = streamInfo.timeBase;
        decoderName_ = "audiotoolbox_aac_decode";
        return true;
    }

    void flush() override {
        // AudioConverter はステートレスなのでリセット不要
    }

    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // PCM デコードモード: Demuxer が AVFoundation でデコードした S16 インターリーブ PCM を渡してくる
        if (packet.audioNumSamples > 0 && !packet.data.empty()) {
            const int numCh = packet.audioChannels > 0 ? packet.audioChannels : channels_;
            const int sr    = packet.audioSampleRate > 0 ? packet.audioSampleRate : sampleRate_;

            AudioFrame frame;
            frame.pts        = packet.pts;
            frame.timeBase   = packet.timeBase;
            frame.sampleRate = sr;
            frame.channels   = numCh;
            frame.numSamples = packet.audioNumSamples;
            frame.format     = SampleFormat::S16;  // S16 インターリーブ（バッファ1本に全チャンネル）
            frame.data.resize(1);
            frame.data[0] = packet.data;  // インターリーブデータをそのまま格納
            return frame;
        }

        if (!converter_ || packet.data.empty()) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        // 入力コンテキストを設定する
        AudioDecoderInputContext ctx{};
        ctx.data = packet.data.data();
        ctx.dataSize = static_cast<UInt32>(packet.data.size());
        ctx.consumed = false;
        ctx.packetDesc.mStartOffset = 0;
        ctx.packetDesc.mVariableFramesInPacket = 0;
        ctx.packetDesc.mDataByteSize = ctx.dataSize;

        // AAC フレームサイズは 1024 samples
        const UInt32 framesPerPacket = 1024;
        const UInt32 bytesPerFrame = static_cast<UInt32>(channels_ * 2);  // S16
        const UInt32 outputBufferSize = framesPerPacket * bytesPerFrame;

        std::vector<uint8_t> outputBuffer(outputBufferSize);

        AudioBufferList outputAbl{};
        outputAbl.mNumberBuffers = 1;
        outputAbl.mBuffers[0].mNumberChannels = static_cast<UInt32>(channels_);
        outputAbl.mBuffers[0].mDataByteSize = outputBufferSize;
        outputAbl.mBuffers[0].mData = outputBuffer.data();

        UInt32 ioOutputDataPacketSize = framesPerPacket;

        OSStatus status = AudioConverterFillComplexBuffer(
            converter_,
            audioDecoderInputDataProc,
            &ctx,
            &ioOutputDataPacketSize,
            &outputAbl,
            nullptr);

        // kAudioCodecProduceOutputPacketNeedsMoreInputData は正常終了扱い
        if (status != noErr && status != static_cast<OSStatus>(kAudioCodecProduceOutputPacketNeedsMoreInputData)) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        if (ioOutputDataPacketSize == 0) {
            return {};
        }

        // AudioFrame に格納する
        AudioFrame frame;
        frame.pts = packet.pts;
        frame.timeBase = timeBase_;
        frame.sampleRate = sampleRate_;
        frame.channels = channels_;
        frame.numSamples = static_cast<int>(ioOutputDataPacketSize);
        frame.format = SampleFormat::S16;

        const size_t actualSize = ioOutputDataPacketSize * bytesPerFrame;
        frame.data.resize(1);
        frame.data[0].assign(outputBuffer.data(), outputBuffer.data() + actualSize);

        return frame;
    }

    AudioFrame drain() override {
        return {};
    }

    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (converter_) {
            AudioConverterDispose(converter_);
            converter_ = nullptr;
        }
    }

private:
    /// AudioConverter の入力データプロシージャ
    /// AudioConverter が入力データを要求するたびに呼ばれる
    static OSStatus audioDecoderInputDataProc(
        AudioConverterRef,
        UInt32* ioNumberDataPackets,
        AudioBufferList* ioData,
        AudioStreamPacketDescription** outDataPacketDescription,
        void* inUserData)
    {
        auto* ctx = static_cast<AudioDecoderInputContext*>(inUserData);
        if (!ctx || ctx->consumed || ctx->dataSize == 0) {
            // データなし: 0 パケットを返してコンバータに終了を通知する
            *ioNumberDataPackets = 0;
            ioData->mBuffers[0].mDataByteSize = 0;
            ioData->mBuffers[0].mData = nullptr;
            return static_cast<OSStatus>(kAudioCodecProduceOutputPacketNeedsMoreInputData);
        }

        // 1 パケット分のデータを渡す
        *ioNumberDataPackets = 1;
        ioData->mBuffers[0].mDataByteSize = ctx->dataSize;
        ioData->mBuffers[0].mData = const_cast<uint8_t*>(ctx->data);

        if (outDataPacketDescription) {
            *outDataPacketDescription = &ctx->packetDesc;
        }

        ctx->consumed = true;
        return noErr;
    }

    AudioConverterRef converter_ = nullptr;
    PbveError lastError_ = PbveError::None;
    std::string decoderName_;
    TimeBase timeBase_;
    int sampleRate_ = 0;
    int channels_ = 0;
};

// ============================================================
// MacAudioEncoderProvider（PCM → AAC エンコード）
// AudioConverter を使って PCM サンプルを AAC パケットに変換する
// ============================================================


class MacAudioEncoderProvider final : public INativeAudioEncoder {
public:
    ~MacAudioEncoderProvider() override { close(); }

    bool init(const AudioEncodeSettings& settings) override {
        // AAC / ALAC / PCM をサポート（全フォーマット共通で Float32 インターリーブ CMSampleBuffer を返す）
        switch (settings.codec) {
            case AudioCodec::AAC:
            case AudioCodec::ALAC:
            case AudioCodec::PCM_S16LE:
            case AudioCodec::PCM_S24LE:
            case AudioCodec::PCM_F32LE:
                break;
            default:
                lastError_ = PbveError::CodecNotFound;
                return false;
        }

        codec_      = settings.codec;
        sampleRate_ = settings.sampleRate > 0 ? settings.sampleRate : 44100;
        channels_   = settings.channels   > 0 ? settings.channels   : 2;
        bitrate_    = settings.bitrate    > 0 ? settings.bitrate    : 128000;
        // Float32 インターリーブ: 4 bytes/sample × channels
        bytesPerFrame_ = static_cast<UInt32>(channels_) * 4u;

        // Float32 インターリーブ PCM フォーマット記述子を作成する
        // AVAssetWriterInput に渡す PCM CMSampleBuffer 用
        // （AVFoundation 側でターゲットフォーマットに変換される）
        AudioStreamBasicDescription pcmFmt{};
        pcmFmt.mSampleRate       = static_cast<Float64>(sampleRate_);
        pcmFmt.mFormatID         = kAudioFormatLinearPCM;
        pcmFmt.mFormatFlags      = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
        pcmFmt.mBitsPerChannel   = 32;
        pcmFmt.mChannelsPerFrame = static_cast<UInt32>(channels_);
        pcmFmt.mFramesPerPacket  = 1;
        pcmFmt.mBytesPerFrame    = bytesPerFrame_;
        pcmFmt.mBytesPerPacket   = bytesPerFrame_;

        OSStatus status = CMAudioFormatDescriptionCreate(
            kCFAllocatorDefault, &pcmFmt,
            0, nullptr,
            0, nullptr,
            nullptr, &fmtDesc_);

        if (status != noErr || !fmtDesc_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // タイムベース: 1/sampleRate で PTS をサンプル数単位で管理する
        timeBase_ = {1, sampleRate_};
        encoderName_ = "avfoundation_audio_passthrough";
        return true;
    }

    EncodedPacket encode(const AudioFrame& frame) override {
        if (!fmtDesc_ || !frame.isValid()) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }
        if (frame.data.empty() || frame.data[0].empty()) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // PCM サンプルを内部バッファに積む
        const auto& src = frame.data[0];
        pcmBuffer_.insert(pcmBuffer_.end(), src.begin(), src.end());
        currentPts_ = frame.pts;

        // AAC フレームサイズは 1024 samples
        const UInt32 framesPerPacket = 1024;
        const UInt32 requiredBytes = framesPerPacket * bytesPerFrame_;

        // 十分なサンプルが溜まったらエンコードを実行する
        if (pcmBuffer_.size() < requiredBytes) {
            return {};
        }

        return encodeChunk(framesPerPacket, requiredBytes);
    }

    EncodedPacket drain() override {
        if (!fmtDesc_ || pcmBuffer_.empty()) {
            return {};
        }

        const UInt32 framesPerPacket = 1024;
        const UInt32 requiredBytes = framesPerPacket * bytesPerFrame_;

        if (pcmBuffer_.size() >= requiredBytes) {
            return encodeChunk(framesPerPacket, requiredBytes);
        }

        // バッファが 1024 サンプルに満たない場合はゼロパディングして最終チャンクをエンコードする
        if (!pcmBuffer_.empty()) {
            pcmBuffer_.resize(requiredBytes, 0);
            return encodeChunk(framesPerPacket, requiredBytes);
        }

        return {};
    }

    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (fmtDesc_) {
            CFRelease(fmtDesc_);
            fmtDesc_ = nullptr;
        }
        pcmBuffer_.clear();
    }

private:
    /// 内部 PCM バッファから 1 チャンク (framesPerPacket samples) の S16 PCM CMSampleBuffer を作成する
    /// AVAssetWriterInput (outputSettings=AAC) が受け取ってAACにエンコードする
    EncodedPacket encodeChunk(UInt32 framesPerPacket, UInt32 requiredBytes) {
        if (!fmtDesc_ || pcmBuffer_.size() < requiredBytes) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // PCM データを CMBlockBuffer に入れる
        void* pcmCopy = malloc(requiredBytes);
        if (!pcmCopy) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }
        memcpy(pcmCopy, pcmBuffer_.data(), requiredBytes);

        CMBlockBufferRef blockBuf = nullptr;
        OSStatus status = CMBlockBufferCreateWithMemoryBlock(
            kCFAllocatorDefault, pcmCopy, requiredBytes,
            kCFAllocatorMalloc, nullptr, 0, requiredBytes, 0, &blockBuf);

        if (status != noErr || !blockBuf) {
            free(pcmCopy);
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // 消費した PCM をバッファから除去する
        pcmBuffer_.erase(pcmBuffer_.begin(), pcmBuffer_.begin() + requiredBytes);

        CMSampleTimingInfo timing{
            CMTimeMake(static_cast<int64_t>(framesPerPacket), sampleRate_),  // duration
            CMTimeMake(currentPts_, sampleRate_),                            // presentationTimeStamp
            kCMTimeInvalid                                                   // decodeTimeStamp
        };

        // S16 インターリーブ PCM の CMSampleBuffer を作成する
        CMSampleBufferRef sampleBuf = nullptr;
        status = CMSampleBufferCreate(
            kCFAllocatorDefault, blockBuf, TRUE,
            nullptr, nullptr, fmtDesc_,
            static_cast<CMItemCount>(framesPerPacket),  // numSamples
            1, &timing,                                  // タイミング情報
            0, nullptr,                                  // PCM はサイズ指定不要
            &sampleBuf);
        CFRelease(blockBuf);

        if (status != noErr || !sampleBuf) {
            lastError_ = PbveError::EncodeFailed;
            currentPts_ += static_cast<int64_t>(framesPerPacket);
            return {};
        }

        // EncodedPacket を構築する
        EncodedPacket pkt;
        pkt.streamIndex = 1;  // 音声ストリーム (isValid() を満たすため >= 0 が必要)
        pkt.kind        = EncodedMediaKind::Audio;
        pkt.audioCodec  = AudioCodec::AAC;   // Muxer の outputSettings が AAC エンコードを担当
        pkt.sampleRate  = sampleRate_;
        pkt.channels    = channels_;
        pkt.bitrate     = bitrate_;
        pkt.timeBase    = timeBase_;
        pkt.pts         = currentPts_;
        pkt.dts         = currentPts_;
        pkt.duration    = static_cast<int64_t>(framesPerPacket);
        pkt.isKeyFrame  = true;

        pkt.nativeSampleRef = std::shared_ptr<void>(
            sampleBuf, [](void* p) { CFRelease(static_cast<CMSampleBufferRef>(p)); });

        // PTS を次フレーム分進める
        currentPts_ += static_cast<int64_t>(framesPerPacket);
        return pkt;
    }

    CMAudioFormatDescriptionRef fmtDesc_ = nullptr;  ///< Float32 PCM フォーマット記述子（CMSampleBuffer 作成用）
    AudioCodec codec_ = AudioCodec::AAC;   ///< 目的コーデック（Muxer の outputSettings 選択に使用）
    PbveError lastError_ = PbveError::None;
    std::string encoderName_;
    TimeBase timeBase_;
    int sampleRate_ = 0;
    int channels_ = 0;
    int bitrate_ = 128000;
    UInt32 bytesPerFrame_ = 0;
    int64_t currentPts_ = 0;
    std::vector<uint8_t> pcmBuffer_;   ///< PCM 蓄積バッファ（1024 サンプル単位で処理）
};

} // namespace

// ============================================================
// ファクトリー関数
// ============================================================

std::unique_ptr<INativeVideoDecoder> createMacVideoDecoderProvider() {
    return std::make_unique<MacVideoToolboxDecoderProvider>();
}

std::unique_ptr<INativeVideoEncoder> createMacVideoEncoderProvider() {
    return std::make_unique<MacVideoToolboxEncoderProvider>();
}

std::unique_ptr<INativeAudioDecoder> createMacAudioDecoderProvider() {
    return std::make_unique<MacAudioDecoderProvider>();
}

std::unique_ptr<INativeAudioEncoder> createMacAudioEncoderProvider() {
    return std::make_unique<MacAudioEncoderProvider>();
}

// ============================================================
// platformResizeRGBA: バイリニア補間による RGBA 8bit リサイズ
// 外部フレームワーク不要の純粋 C++ 実装
// ============================================================

/// macOS 向けサムネイルリサイズ（RGBA 8bit、バイリニア補間）
/// srcData: RGBA 8bit、ストライドなし（srcW * 4 bytes/row）
/// 戻り値: RGBA 8bit リサイズ済みデータ（失敗時は空 vector）
std::vector<uint8_t> platformResizeRGBA(
    const uint8_t* srcData, int srcW, int srcH,
    int dstW, int dstH)
{
    if (!srcData || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) {
        return {};
    }

    std::vector<uint8_t> dstBuffer(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

    // スケールファクタを計算する
    const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);

    // バイリニア補間でリサイズする
    for (int dstY = 0; dstY < dstH; ++dstY) {
        for (int dstX = 0; dstX < dstW; ++dstX) {
            // 元画像における対応座標（中央揃え）
            const float srcXf = (static_cast<float>(dstX) + 0.5f) * scaleX - 0.5f;
            const float srcYf = (static_cast<float>(dstY) + 0.5f) * scaleY - 0.5f;

            // 整数部と小数部に分離する
            const int x0 = static_cast<int>(srcXf);
            const int y0 = static_cast<int>(srcYf);
            const int x1 = x0 + 1;
            const int y1 = y0 + 1;

            // 小数部（補間係数）
            const float fx = srcXf - static_cast<float>(x0);
            const float fy = srcYf - static_cast<float>(y0);

            // クランプ処理（境界外を端のピクセルで補間する）
            const int cx0 = x0 < 0 ? 0 : (x0 >= srcW ? srcW - 1 : x0);
            const int cy0 = y0 < 0 ? 0 : (y0 >= srcH ? srcH - 1 : y0);
            const int cx1 = x1 < 0 ? 0 : (x1 >= srcW ? srcW - 1 : x1);
            const int cy1 = y1 < 0 ? 0 : (y1 >= srcH ? srcH - 1 : y1);

            // 4 隅のピクセルポインタを取得する
            const uint8_t* p00 = srcData + (cy0 * srcW + cx0) * 4;
            const uint8_t* p10 = srcData + (cy0 * srcW + cx1) * 4;
            const uint8_t* p01 = srcData + (cy1 * srcW + cx0) * 4;
            const uint8_t* p11 = srcData + (cy1 * srcW + cx1) * 4;

            uint8_t* dst = dstBuffer.data() + (dstY * dstW + dstX) * 4;

            // 各チャンネルをバイリニア補間する
            for (int c = 0; c < 4; ++c) {
                const float top = p00[c] * (1.0f - fx) + p10[c] * fx;
                const float bot = p01[c] * (1.0f - fx) + p11[c] * fx;
                const float val = top * (1.0f - fy) + bot * fy;
                dst[c] = static_cast<uint8_t>(val < 0.0f ? 0 : (val > 255.0f ? 255 : val));
            }
        }
    }

    return dstBuffer;
}

} // namespace pbve

#endif
