#include "pbVideoEngine/Demuxer.h"

#if defined(__APPLE__)

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>

#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <vector>

namespace pbve {
namespace {

static VideoCodec codecTypeFromCMFormat(CMFormatDescriptionRef fmt) {
    const auto type = CMFormatDescriptionGetMediaSubType(fmt);
    switch (type) {
        case kCMVideoCodecType_H264: return VideoCodec::H264;
        case kCMVideoCodecType_HEVC: return VideoCodec::HEVC;
        // AppleProRes 系は全プロファイルをまとめて ProRes として返す
        case kCMVideoCodecType_AppleProRes4444:
        case kCMVideoCodecType_AppleProRes422HQ:
        case kCMVideoCodecType_AppleProRes422:
        case kCMVideoCodecType_AppleProRes422LT:
        case kCMVideoCodecType_AppleProRes422Proxy:
            return VideoCodec::ProRes;
        default: return VideoCodec::None;
    }
}

/// CMFormatDescription の拡張属性からカラースペース情報を VideoStreamInfo に設定する
static void fillColorInfoForVideo(VideoStreamInfo& vsi, CMFormatDescriptionRef fmt) {
    if (!fmt) return;

    CFStringRef colorPrimariesKey = (CFStringRef)CMFormatDescriptionGetExtension(
        fmt, kCMFormatDescriptionExtension_ColorPrimaries);
    if (colorPrimariesKey) {
        if (CFStringCompare(colorPrimariesKey,
                kCMFormatDescriptionColorPrimaries_ITU_R_709_2,
                0) == kCFCompareEqualTo) {
            vsi.colorPrimaries = ColorPrimaries::BT709;
        } else if (CFStringCompare(colorPrimariesKey,
                kCMFormatDescriptionColorPrimaries_ITU_R_2020,
                0) == kCFCompareEqualTo) {
            vsi.colorPrimaries = ColorPrimaries::BT2020;
        } else if (CFStringCompare(colorPrimariesKey,
                kCMFormatDescriptionColorPrimaries_P3_D65,
                0) == kCFCompareEqualTo) {
            vsi.colorPrimaries = ColorPrimaries::SMPTE432;
        } else if (CFStringCompare(colorPrimariesKey,
                kCMFormatDescriptionColorPrimaries_SMPTE_C,
                0) == kCFCompareEqualTo) {
            vsi.colorPrimaries = ColorPrimaries::SMPTE170M;
        }
        // その他は Unspecified のまま
    }

    CFStringRef transferFuncKey = (CFStringRef)CMFormatDescriptionGetExtension(
        fmt, kCMFormatDescriptionExtension_TransferFunction);
    if (transferFuncKey) {
        if (CFStringCompare(transferFuncKey,
                kCMFormatDescriptionTransferFunction_ITU_R_709_2,
                0) == kCFCompareEqualTo) {
            vsi.transferCharacteristics = TransferCharacteristics::BT709;
        } else if (CFStringCompare(transferFuncKey,
                kCMFormatDescriptionTransferFunction_SMPTE_ST_2084_PQ,
                0) == kCFCompareEqualTo) {
            // PQ (HDR10) → SMPTE2084、かつ HDR フラグを立てる
            vsi.transferCharacteristics = TransferCharacteristics::SMPTE2084;
            vsi.isHDR = true;
        } else if (CFStringCompare(transferFuncKey,
                kCMFormatDescriptionTransferFunction_ITU_R_2100_HLG,
                0) == kCFCompareEqualTo) {
            // HLG → ARIB_STD_B67、かつ HDR フラグを立てる
            vsi.transferCharacteristics = TransferCharacteristics::ARIB_STD_B67;
            vsi.isHDR = true;
        } else if (CFStringCompare(transferFuncKey,
                kCMFormatDescriptionTransferFunction_sRGB,
                0) == kCFCompareEqualTo) {
            vsi.transferCharacteristics = TransferCharacteristics::sRGB;
        }
        // その他は Unspecified のまま
    }

    // kCMFormatDescriptionExtension_HDRMetadata_MaxCLL が存在する場合も HDR とみなす
    CFTypeRef maxCLL = CMFormatDescriptionGetExtension(
        fmt, CFSTR("HDRMetadata_MaxCLL"));
    if (maxCLL) {
        vsi.isHDR = true;
    }
}

static AudioCodec audioCodecFromASBD(const AudioStreamBasicDescription* asbd) {
    if (!asbd) return AudioCodec::None;
    switch (asbd->mFormatID) {
        case kAudioFormatMPEG4AAC: return AudioCodec::AAC;
        case kAudioFormatMPEGLayer3: return AudioCodec::MP3;
        case kAudioFormatAppleLossless: return AudioCodec::ALAC;
        case kAudioFormatLinearPCM: return AudioCodec::PCM_S16LE;
        default: return AudioCodec::None;
    }
}

static void appendBigEndianLength(std::vector<uint8_t>& dst, uint32_t len, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) {
        dst.push_back(static_cast<uint8_t>((len >> (i * 8)) & 0xFF));
    }
}

struct PendingSample {
    CMSampleBufferRef sample = nullptr;
    int streamIndex = -1;

    ~PendingSample() {
        if (sample) CFRelease(sample);
    }
    PendingSample() = default;
    PendingSample(const PendingSample&) = delete;
    PendingSample& operator=(const PendingSample&) = delete;
    PendingSample(PendingSample&& other) noexcept {
        sample = other.sample;
        streamIndex = other.streamIndex;
        other.sample = nullptr;
        other.streamIndex = -1;
    }
    PendingSample& operator=(PendingSample&& other) noexcept {
        if (this != &other) {
            if (sample) CFRelease(sample);
            sample = other.sample;
            streamIndex = other.streamIndex;
            other.sample = nullptr;
            other.streamIndex = -1;
        }
        return *this;
    }
};

} // namespace

struct Demuxer::Impl {
    AVURLAsset* asset = nil;
    AVAssetReader* reader = nil;
    AVAssetTrack* videoTrack = nil;
    AVAssetTrack* audioTrack = nil;
    AVAssetReaderTrackOutput* videoOutput = nil;
    AVAssetReaderTrackOutput* audioOutput = nil;

    StreamInfo cachedInfo;
    int defaultVideoIdx = -1;
    int defaultAudioIdx = -1;
    PbveError lastError = PbveError::None;
    bool opened = false;

    std::optional<PendingSample> pendingVideo;
    std::optional<PendingSample> pendingAudio;
    std::mutex mutex;

    ~Impl() { closeAll(); }

    void closeAll() {
        pendingVideo.reset();
        pendingAudio.reset();

        if (reader) {
            [reader cancelReading];
            [reader release];
            reader = nil;
        }
        if (videoOutput) { [videoOutput release]; videoOutput = nil; }
        if (audioOutput) { [audioOutput release]; audioOutput = nil; }
        if (videoTrack) { [videoTrack release]; videoTrack = nil; }
        if (audioTrack) { [audioTrack release]; audioTrack = nil; }
        if (asset) { [asset release]; asset = nil; }
    }

    bool configureReaderFromSeconds(double startSec) {
        if (!asset) return false;
        if (reader) {
            [reader cancelReading];
            [reader release];
            reader = nil;
        }
        if (videoOutput) { [videoOutput release]; videoOutput = nil; }
        if (audioOutput) { [audioOutput release]; audioOutput = nil; }
        pendingVideo.reset();
        pendingAudio.reset();

        NSError* error = nil;
        reader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
        if (!reader) {
            lastError = PbveError::IoError;
            return false;
        }

        if (videoTrack) {
            // outputSettings に NV12 を指定して AVFoundation にデコードを任せる。
            // nil（生圧縮パケット）では Open GOP / B フレームで参照フレームが揃わず
            // kVTVideoDecoderBadDataErr (-12909) が発生するため、このモードを使用する。
            NSDictionary* videoOutputSettings = @{
                (NSString*)kCVPixelBufferPixelFormatTypeKey:
                    @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)
            };
            videoOutput = [[AVAssetReaderTrackOutput alloc] initWithTrack:videoTrack
                                                           outputSettings:videoOutputSettings];
            videoOutput.alwaysCopiesSampleData = NO;
            if ([reader canAddOutput:videoOutput]) {
                [reader addOutput:videoOutput];
            }
        }
        if (audioTrack) {
            // outputSettings に S16 インターリーブ PCM を指定して AVFoundation 側でデコードする。
            // nil（生圧縮データ）を使うと AudioConverter 経由での AAC デコードが
            // 不安定になるため、動画と同様に AVFoundation にデコードを任せる。
            // S16 インターリーブは AudioEncoder の入力フォーマットと一致する。
            NSDictionary* audioOutputSettings = @{
                AVFormatIDKey: @(kAudioFormatLinearPCM),
                AVLinearPCMBitDepthKey: @16,
                AVLinearPCMIsFloatKey: @NO,
                AVLinearPCMIsNonInterleaved: @NO,
                AVLinearPCMIsBigEndianKey: @NO,
            };
            audioOutput = [[AVAssetReaderTrackOutput alloc] initWithTrack:audioTrack
                                                           outputSettings:audioOutputSettings];
            audioOutput.alwaysCopiesSampleData = NO;
            if ([reader canAddOutput:audioOutput]) {
                [reader addOutput:audioOutput];
            }
        }

        if (startSec > 0.0) {
            CMTime start = CMTimeMakeWithSeconds(startSec, 600);
            CMTime dur = asset.duration;
            if (CMTIME_IS_VALID(dur) && CMTimeCompare(dur, start) > 0) {
                reader.timeRange = CMTimeRangeMake(start, CMTimeSubtract(dur, start));
            }
        }

        if (![reader startReading]) {
            lastError = PbveError::IoError;
            return false;
        }

        return true;
    }

    static std::vector<uint8_t> extractBlockBufferBytes(CMSampleBufferRef sample) {
        std::vector<uint8_t> out;
        if (!sample) return out;
        CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
        if (!block) return out;
        const size_t len = static_cast<size_t>(CMBlockBufferGetDataLength(block));
        out.resize(len);
        if (len > 0) {
            CMBlockBufferCopyDataBytes(block, 0, len, out.data());
        }
        return out;
    }

    void fillCodecConfigForVideo(VideoStreamInfo& vsi, CMFormatDescriptionRef fmt) {
        if (!fmt) return;
        vsi.codec = codecTypeFromCMFormat(fmt);

        if (vsi.codec == VideoCodec::H264) {
            size_t paramCount = 0;
            int nalLength = 4;
            // まずパラメータセット数と NAL 長サイズを取得する
            OSStatus st = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                (CMVideoFormatDescriptionRef)fmt,
                0,
                nullptr,
                nullptr,
                &paramCount,
                &nalLength);
            if (st != noErr) {
                // 取得失敗: H.264 codecConfig は空のまま（NALLengthSize はデフォルト 4 を設定）
                NSLog(@"[pbve] fillCodecConfigForVideo: H264 param count query failed (st=%d), "
                       "using default nalLengthSize=4", static_cast<int>(st));
                vsi.nalLengthSize = 4;
                return;
            }
            // nalLength が 0 になる場合は 4 にフォールバック
            if (nalLength <= 0) {
                NSLog(@"[pbve] fillCodecConfigForVideo: H264 nalLengthSize=%d, fallback to 4",
                      nalLength);
                nalLength = 4;
            }
            vsi.nalLengthSize = nalLength;
            for (size_t i = 0; i < paramCount; ++i) {
                const uint8_t* ps = nullptr;
                size_t psSize = 0;
                OSStatus innerSt = CMVideoFormatDescriptionGetH264ParameterSetAtIndex(
                    (CMVideoFormatDescriptionRef)fmt, i,
                    &ps, &psSize, nullptr, nullptr);
                if (innerSt == noErr && ps && psSize > 0) {
                    appendBigEndianLength(vsi.codecConfig, static_cast<uint32_t>(psSize), nalLength);
                    vsi.codecConfig.insert(vsi.codecConfig.end(), ps, ps + psSize);
                } else {
                    NSLog(@"[pbve] fillCodecConfigForVideo: H264 paramSet[%zu] fetch failed (st=%d)",
                          i, static_cast<int>(innerSt));
                }
            }
            // codecConfig が空になった場合は警告ログ
            if (vsi.codecConfig.empty()) {
                NSLog(@"[pbve] fillCodecConfigForVideo: H264 codecConfig is empty (paramCount=%zu)",
                      paramCount);
            }
        } else if (vsi.codec == VideoCodec::HEVC) {
#if defined(__MAC_10_13)
            size_t paramCount = 0;
            int nalLength = 4;
            // まずパラメータセット数と NAL 長サイズを取得する
            OSStatus st = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                (CMVideoFormatDescriptionRef)fmt,
                0,
                nullptr,
                nullptr,
                &paramCount,
                &nalLength);
            if (st != noErr) {
                // 取得失敗: HEVC codecConfig は空のまま（NALLengthSize はデフォルト 4 を設定）
                NSLog(@"[pbve] fillCodecConfigForVideo: HEVC param count query failed (st=%d), "
                       "using default nalLengthSize=4", static_cast<int>(st));
                vsi.nalLengthSize = 4;
                return;
            }
            // nalLength が 0 になる場合は 4 にフォールバック
            if (nalLength <= 0) {
                NSLog(@"[pbve] fillCodecConfigForVideo: HEVC nalLengthSize=%d, fallback to 4",
                      nalLength);
                nalLength = 4;
            }
            vsi.nalLengthSize = nalLength;
            for (size_t i = 0; i < paramCount; ++i) {
                const uint8_t* ps = nullptr;
                size_t psSize = 0;
                OSStatus innerSt = CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(
                    (CMVideoFormatDescriptionRef)fmt, i,
                    &ps, &psSize, nullptr, nullptr);
                if (innerSt == noErr && ps && psSize > 0) {
                    appendBigEndianLength(vsi.codecConfig, static_cast<uint32_t>(psSize), nalLength);
                    vsi.codecConfig.insert(vsi.codecConfig.end(), ps, ps + psSize);
                } else {
                    NSLog(@"[pbve] fillCodecConfigForVideo: HEVC paramSet[%zu] fetch failed (st=%d)",
                          i, static_cast<int>(innerSt));
                }
            }
            // codecConfig が空になった場合は警告ログ
            if (vsi.codecConfig.empty()) {
                NSLog(@"[pbve] fillCodecConfigForVideo: HEVC codecConfig is empty (paramCount=%zu)",
                      paramCount);
            }
#endif
        }
    }

    bool buildStreamInfoFromAsset(const std::string& filePath) {
        cachedInfo = {};
        cachedInfo.filePath = filePath;
        std::error_code ec;
        cachedInfo.fileSize = static_cast<int64_t>(std::filesystem::file_size(filePath, ec));
        cachedInfo.formatName = std::filesystem::path(filePath).extension().string();
        if (CMTIME_IS_NUMERIC(asset.duration)) {
            cachedInfo.durationSec = CMTimeGetSeconds(asset.duration);
        }

        NSArray<AVAssetTrack*>* vTracks = [asset tracksWithMediaType:AVMediaTypeVideo];
        if (vTracks.count > 0) {
            videoTrack = [vTracks[0] retain];
            VideoStreamInfo vsi;
            vsi.streamIndex = 0;
            vsi.width = static_cast<int>(videoTrack.naturalSize.width);
            vsi.height = static_cast<int>(videoTrack.naturalSize.height);
            const float fps = videoTrack.nominalFrameRate;
            if (fps > 0.0f) vsi.frameRate = {static_cast<int>(fps * 1000.0f), 1000};

            CMTime minDur = videoTrack.minFrameDuration;
            if (CMTIME_IS_NUMERIC(minDur) && minDur.timescale > 0) {
                vsi.timeBase = {1, minDur.timescale};
            } else {
                vsi.timeBase = {1, 600};
            }

            if (CMTIME_IS_NUMERIC(videoTrack.timeRange.duration)) {
                vsi.durationSec = CMTimeGetSeconds(videoTrack.timeRange.duration);
                vsi.durationPts = secondsToPts(vsi.durationSec, vsi.timeBase);
            }
            vsi.isVFR = fps <= 0.0f;
            vsi.codecName = "native";

            NSArray* fds = videoTrack.formatDescriptions;
            if (fds.count > 0) {
                CMFormatDescriptionRef fmt = (CMFormatDescriptionRef)[fds objectAtIndex:0];
                fillCodecConfigForVideo(vsi, fmt);
                // カラースペース・HDR メタデータを VideoStreamInfo に付加する
                fillColorInfoForVideo(vsi, fmt);
            }

            cachedInfo.videoStreams.push_back(vsi);
            cachedInfo.defaultVideoStreamIndex = 0;
            defaultVideoIdx = 0;
        } else {
            defaultVideoIdx = -1;
        }

        NSArray<AVAssetTrack*>* aTracks = [asset tracksWithMediaType:AVMediaTypeAudio];
        if (aTracks.count > 0) {
            audioTrack = [aTracks[0] retain];
            AudioStreamInfo asi;
            asi.streamIndex = (defaultVideoIdx >= 0) ? 1 : 0;
            asi.timeBase = {1, 48000};
            asi.codecName = "native";

            NSArray* fds = audioTrack.formatDescriptions;
            if (fds.count > 0) {
                CMAudioFormatDescriptionRef fmt = (CMAudioFormatDescriptionRef)[fds objectAtIndex:0];
                const AudioStreamBasicDescription* asbd = CMAudioFormatDescriptionGetStreamBasicDescription(fmt);
                if (asbd) {
                    asi.codec = audioCodecFromASBD(asbd);
                    asi.sampleRate = static_cast<int>(asbd->mSampleRate);
                    asi.channels = static_cast<int>(asbd->mChannelsPerFrame);
                    if (asi.sampleRate > 0) {
                        asi.timeBase = {1, asi.sampleRate};
                    }
                }
            }

            if (CMTIME_IS_NUMERIC(audioTrack.timeRange.duration)) {
                asi.durationSec = CMTimeGetSeconds(audioTrack.timeRange.duration);
                asi.durationPts = secondsToPts(asi.durationSec, asi.timeBase);
            }

            cachedInfo.audioStreams.push_back(asi);
            cachedInfo.defaultAudioStreamIndex = asi.streamIndex;
            defaultAudioIdx = asi.streamIndex;
        } else {
            defaultAudioIdx = -1;
        }

        return true;
    }

    std::optional<PendingSample>& pendingSlotForOutput(AVAssetReaderTrackOutput* output) {
        if (output == videoOutput) return pendingVideo;
        return pendingAudio;
    }

    int streamIndexForOutput(AVAssetReaderTrackOutput* output) const {
        if (output == videoOutput) return defaultVideoIdx;
        return defaultAudioIdx;
    }

    void ensurePending(AVAssetReaderTrackOutput* output) {
        if (!output) return;
        auto& slot = pendingSlotForOutput(output);
        if (slot.has_value()) return;
        CMSampleBufferRef s = [output copyNextSampleBuffer];
        if (!s) return;
        PendingSample p;
        p.sample = s;
        p.streamIndex = streamIndexForOutput(output);
        slot = std::move(p);
    }

    static CMTime ptsOf(CMSampleBufferRef s) {
        return CMSampleBufferGetPresentationTimeStamp(s);
    }

    RawPacket toRawPacket(const PendingSample& p) {
        RawPacket rp;
        rp.streamIndex = p.streamIndex;

        if (p.streamIndex == defaultVideoIdx && !cachedInfo.videoStreams.empty()) {
            const auto& vsi = cachedInfo.videoStreams[0];
            rp.timeBase = vsi.timeBase;

            // PTS が無効な場合は 0 にフォールバックし警告ログを出す
            CMTime ptsCM = CMSampleBufferGetPresentationTimeStamp(p.sample);
            if (CMTIME_IS_VALID(ptsCM) && CMTIME_IS_NUMERIC(ptsCM)) {
                rp.pts = secondsToPts(CMTimeGetSeconds(ptsCM), rp.timeBase);
            } else {
                NSLog(@"[pbve] toRawPacket: video PTS is invalid/indefinite, fallback to 0");
                rp.pts = 0;
            }

            // DTS が無効または欠損の場合は PTS を使う
            CMTime dtsCM = CMSampleBufferGetDecodeTimeStamp(p.sample);
            if (CMTIME_IS_VALID(dtsCM) && CMTIME_IS_NUMERIC(dtsCM)) {
                rp.dts = secondsToPts(CMTimeGetSeconds(dtsCM), rp.timeBase);
            } else {
                rp.dts = rp.pts;
            }

            // duration が無効な場合は 0 のまま（デコーダ側で補完）
            CMTime dur = CMSampleBufferGetDuration(p.sample);
            if (CMTIME_IS_NUMERIC(dur)) {
                rp.duration = secondsToPts(CMTimeGetSeconds(dur), rp.timeBase);
            }
        } else if (p.streamIndex == defaultAudioIdx && !cachedInfo.audioStreams.empty()) {
            const auto& asi = cachedInfo.audioStreams[0];
            rp.timeBase = asi.timeBase;

            // PTS が無効な場合は 0 にフォールバックし警告ログを出す
            CMTime ptsCM = CMSampleBufferGetPresentationTimeStamp(p.sample);
            if (CMTIME_IS_VALID(ptsCM) && CMTIME_IS_NUMERIC(ptsCM)) {
                rp.pts = secondsToPts(CMTimeGetSeconds(ptsCM), rp.timeBase);
            } else {
                NSLog(@"[pbve] toRawPacket: audio PTS is invalid/indefinite, fallback to 0");
                rp.pts = 0;
            }

            // DTS が無効または欠損の場合は PTS を使う
            CMTime dtsCM = CMSampleBufferGetDecodeTimeStamp(p.sample);
            if (CMTIME_IS_VALID(dtsCM) && CMTIME_IS_NUMERIC(dtsCM)) {
                rp.dts = secondsToPts(CMTimeGetSeconds(dtsCM), rp.timeBase);
            } else {
                rp.dts = rp.pts;
            }

            // duration が無効な場合は 0 のまま
            CMTime dur = CMSampleBufferGetDuration(p.sample);
            if (CMTIME_IS_NUMERIC(dur)) {
                rp.duration = secondsToPts(CMTimeGetSeconds(dur), rp.timeBase);
            }
        }

        if (p.streamIndex == defaultVideoIdx) {
            // NV12 デコードモード: CMSampleBuffer に CVPixelBufferRef が入っている
            CVImageBufferRef imageBuffer = CMSampleBufferGetImageBuffer(p.sample);
            if (imageBuffer) {
                // CVPixelBufferRef を shared_ptr で管理して RawPacket に格納する
                CVPixelBufferRef pb = reinterpret_cast<CVPixelBufferRef>(imageBuffer);
                CVPixelBufferRetain(pb);
                rp.pixelBufferRef = std::shared_ptr<void>(pb, [](void* ptr) {
                    if (ptr) CVPixelBufferRelease(reinterpret_cast<CVPixelBufferRef>(ptr));
                });
                // data は空のまま（pixelBufferRef で代替）
            } else {
                // NV12 デコード失敗時のフォールバック: 生データを取り出す
                rp.data = extractBlockBufferBytes(p.sample);
            }
        } else if (p.streamIndex == defaultAudioIdx) {
            // PCM デコードモード: CMSampleBuffer に S16 インターリーブ PCM が入っている
            CMItemCount numSamples = CMSampleBufferGetNumSamples(p.sample);
            // S16 インターリーブは mNumberBuffers == 1 のバッファに全チャンネルが入る
            AudioBufferList abl;
            CMBlockBufferRef blockBuf = nil;
            OSStatus st = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
                p.sample, nullptr, &abl, sizeof(abl), nullptr, nullptr,
                kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment, &blockBuf);
            if (st == noErr && abl.mNumberBuffers > 0 && abl.mBuffers[0].mData) {
                const size_t dataBytes = abl.mBuffers[0].mDataByteSize;
                rp.data.assign(
                    static_cast<const uint8_t*>(abl.mBuffers[0].mData),
                    static_cast<const uint8_t*>(abl.mBuffers[0].mData) + dataBytes);
                rp.audioNumSamples = static_cast<int>(numSamples);
                rp.audioChannels   = !cachedInfo.audioStreams.empty()
                                     ? cachedInfo.audioStreams[0].channels : 2;
                rp.audioSampleRate = !cachedInfo.audioStreams.empty()
                                     ? cachedInfo.audioStreams[0].sampleRate : 0;
            } else {
                // デコード失敗: 生データにフォールバック
                rp.data = extractBlockBufferBytes(p.sample);
            }
            if (blockBuf) CFRelease(blockBuf);
        } else {
            rp.data = extractBlockBufferBytes(p.sample);
        }

        CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(p.sample, false);
        bool notSync = false;
        if (attachments && CFArrayGetCount(attachments) > 0) {
            CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
            if (dict) {
                CFBooleanRef b = (CFBooleanRef)CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
                notSync = (b == kCFBooleanTrue);
            }
        }
        rp.isKeyFrame = !notSync;
        return rp;
    }
};

Demuxer::Demuxer() : m_impl(std::make_unique<Impl>()) {}
Demuxer::~Demuxer() { close(); }

bool Demuxer::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    // close() をここで直接呼ぶとデッドロック（close()も同じmutexをロックするため）
    // close() の内部処理を展開して呼ぶ
    m_impl->opened = false;
    m_impl->cachedInfo = {};
    m_impl->defaultVideoIdx = -1;
    m_impl->defaultAudioIdx = -1;
    m_impl->closeAll();

    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        m_impl->lastError = PbveError::FileNotFound;
        return false;
    }

    @autoreleasepool {
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]];
        if (!url) {
            m_impl->lastError = PbveError::InvalidArgument;
            return false;
        }
        m_impl->asset = [[AVURLAsset alloc] initWithURL:url options:nil];
        if (!m_impl->asset) {
            m_impl->lastError = PbveError::InvalidFormat;
            return false;
        }
        if (!m_impl->buildStreamInfoFromAsset(path)) {
            m_impl->lastError = PbveError::InvalidFormat;
            return false;
        }
        if (!m_impl->configureReaderFromSeconds(0.0)) {
            return false;
        }
    }

    m_impl->opened = true;
    m_impl->lastError = PbveError::None;
    return true;
}

void Demuxer::close() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->opened = false;
    m_impl->cachedInfo = {};
    m_impl->defaultVideoIdx = -1;
    m_impl->defaultAudioIdx = -1;
    m_impl->closeAll();
}

StreamInfo Demuxer::getStreamInfo() const {
    return m_impl->cachedInfo;
}

RawPacket Demuxer::readNextPacket() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->opened || !m_impl->reader) return {};

    // 0バイトのビデオパケットをスキップするためにループする
    // （AVFoundation が空のサンプルを返すことがあり、EOS と誤認識されるのを防ぐ）
    static constexpr int kMaxSkipCount = 32;
    for (int skipCount = 0; skipCount < kMaxSkipCount; ++skipCount) {
        m_impl->ensurePending(m_impl->videoOutput);
        m_impl->ensurePending(m_impl->audioOutput);

        if (!m_impl->pendingVideo && !m_impl->pendingAudio) {
            return {};
        }

        bool takeVideo = false;
        if (m_impl->pendingVideo && !m_impl->pendingAudio) {
            takeVideo = true;
        } else if (m_impl->pendingVideo && m_impl->pendingAudio) {
            takeVideo = CMTimeCompare(Impl::ptsOf(m_impl->pendingVideo->sample), Impl::ptsOf(m_impl->pendingAudio->sample)) <= 0;
        }

        RawPacket pkt;
        if (takeVideo) {
            pkt = m_impl->toRawPacket(*m_impl->pendingVideo);
            m_impl->pendingVideo.reset();
            // NV12 デコードモードでは pixelBufferRef が有効であれば data は空でよい。
            // それ以外で data も pixelBufferRef も空の場合はスキップして次を読む。
            if (pkt.data.empty() && !pkt.pixelBufferRef) {
                NSLog(@"[pbve] readNextPacket: skipping empty video packet (pts=%lld), retrying",
                      (long long)pkt.pts);
                continue;
            }
        } else {
            pkt = m_impl->toRawPacket(*m_impl->pendingAudio);
            m_impl->pendingAudio.reset();
        }
        return pkt;
    }
    // 最大スキップ回数に達した場合は EOS として扱う
    NSLog(@"[pbve] readNextPacket: too many empty video packets, treating as EOS");
    return {};
}

bool Demuxer::seekToPts(int streamIndex, int64_t pts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->opened) return false;

    TimeBase tb{1, 600};
    if (streamIndex == m_impl->defaultVideoIdx && !m_impl->cachedInfo.videoStreams.empty()) {
        tb = m_impl->cachedInfo.videoStreams[0].timeBase;
    } else if (streamIndex == m_impl->defaultAudioIdx && !m_impl->cachedInfo.audioStreams.empty()) {
        tb = m_impl->cachedInfo.audioStreams[0].timeBase;
    }
    const double sec = ptsToSeconds(pts, tb);
    return m_impl->configureReaderFromSeconds(sec);
}

int Demuxer::getDefaultVideoStreamIndex() const { return m_impl->defaultVideoIdx; }
int Demuxer::getDefaultAudioStreamIndex() const { return m_impl->defaultAudioIdx; }
PbveError Demuxer::getLastError() const { return m_impl->lastError; }

} // namespace pbve

#endif
