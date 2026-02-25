#include "pbVideoEngine/Encoder.h"

#include <fstream>
#include <unistd.h>   // usleep

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>

namespace pbve {

namespace {

static NSString* toNSString(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()];
}

static AVFileType fileTypeFor(const std::string& path, const std::string& formatName) {
    // 拡張子と formatName を小文字に統一して判定する
    auto lowerExt = [](std::string v) {
        for (char& c : v) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        return v;
    };

    std::string ext;
    const auto pos = path.find_last_of('.');
    if (pos != std::string::npos && pos + 1 < path.size()) ext = lowerExt(path.substr(pos + 1));
    std::string fmt = lowerExt(formatName);

    if (ext == "mov" || fmt == "mov") return AVFileTypeQuickTimeMovie;
    if (ext == "m4a" || fmt == "m4a") return AVFileTypeAppleM4A;
    return AVFileTypeMPEG4;
}

} // namespace

struct Muxer::Impl {
    std::ofstream rawOut;
    std::string path;
    std::string formatName;
    PbveError lastError = PbveError::None;
    bool headerWritten = false;
    bool nativeMode = false;

    AVAssetWriter* writer = nil;
    AVAssetWriterInput* videoInput = nil;
    AVAssetWriterInput* audioInput = nil;
    bool sessionStarted = false;
    bool writingStarted = false;  ///< startWriting を一度だけ呼ぶためのフラグ

    // A/V 混在時のセッション開始時刻管理
    CMTime pendingSessionStartTime = kCMTimeInvalid;
    BOOL videoInputAdded = NO;
    BOOL audioInputAdded = NO;

    // 外部音声トラック事前登録（preallocateAudioTrack で設定）
    BOOL pendingAudioTrack = NO;
    int  pendingAudioSampleRate = 44100;
    int  pendingAudioChannels   = 2;
    int  pendingAudioBitrate    = 128000;
    AudioCodec pendingAudioCodec = AudioCodec::AAC;

    // 最初の writePacket 時にどのトラックが必要かを判断するために使う
    // -1 = まだ不明、0 = video-only, 1 = audio-only, 2 = A/V 両方
    int expectedTrackMask = -1;
};

Muxer::Muxer() : m_impl(std::make_unique<Impl>()) {}
Muxer::~Muxer() { close(); }

bool Muxer::open(const std::string& outputPath, const std::string& formatName) {
    auto& impl = *m_impl;
    impl.path = outputPath;
    impl.formatName = formatName;
    impl.lastError = PbveError::None;
    impl.headerWritten = false;
    impl.nativeMode = false;
    return true;
}

bool Muxer::writeHeader() {
    m_impl->headerWritten = true;
    return true;
}

void Muxer::preallocateAudioTrack(int sampleRate, int channels, AudioCodec codec, int bitrate) {
    auto& impl = *m_impl;
    impl.pendingAudioTrack       = YES;
    impl.pendingAudioSampleRate  = sampleRate  > 0 ? sampleRate  : 44100;
    impl.pendingAudioChannels    = channels    > 0 ? channels    : 2;
    impl.pendingAudioBitrate     = bitrate     > 0 ? bitrate     : 128000;
    impl.pendingAudioCodec       = codec;
}

bool Muxer::writePacket(const EncodedPacket& packet) {
    auto& impl = *m_impl;
    if (!impl.headerWritten) return false;

    if (packet.nativeSampleRef) {
        auto* sample = static_cast<CMSampleBufferRef>(packet.nativeSampleRef.get());
        if (!sample || !CMSampleBufferDataIsReady(sample)) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sample);
        if (!fmt) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        const CMMediaType mediaType = CMFormatDescriptionGetMediaType(fmt);
        if (mediaType != kCMMediaType_Video && mediaType != kCMMediaType_Audio) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        // AVAssetWriter をまだ作成していない場合は初期化する
        if (!impl.writer) {
            NSError* err = nil;
            @autoreleasepool {
                NSURL* url = [NSURL fileURLWithPath:toNSString(impl.path)];
                [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
                impl.writer = [[AVAssetWriter alloc] initWithURL:url
                                                        fileType:fileTypeFor(impl.path, impl.formatName)
                                                           error:&err];
            }
            if (!impl.writer) {
                NSLog(@"[Muxer] AVAssetWriter 初期化失敗: %@", err.localizedDescription);
                impl.lastError = PbveError::IoError;
                return false;
            }

            // 事前登録が要求されている場合、startWriting 前に音声 input を追加する
            // （startWriting 後は canAddInput が false を返すため必ずここで行う）
            if (impl.pendingAudioTrack && !impl.audioInput) {
                // コーデックに応じた outputSettings を構築する
                // 入力は常に Float32 インターリーブ PCM（MacAudioEncoderProvider がこの形式で渡す）
                NSDictionary* audioSettings = nil;
                switch (impl.pendingAudioCodec) {
                    case AudioCodec::ALAC:
                        audioSettings = @{
                            AVFormatIDKey:            @(kAudioFormatAppleLossless),
                            AVSampleRateKey:          @(impl.pendingAudioSampleRate),
                            AVNumberOfChannelsKey:    @(impl.pendingAudioChannels),
                            AVEncoderBitDepthHintKey: @16,  // ALAC必須キー
                        };
                        break;
                    case AudioCodec::PCM_S16LE:
                        audioSettings = @{
                            AVFormatIDKey:              @(kAudioFormatLinearPCM),
                            AVSampleRateKey:            @(impl.pendingAudioSampleRate),
                            AVNumberOfChannelsKey:      @(impl.pendingAudioChannels),
                            AVLinearPCMBitDepthKey:     @16,
                            AVLinearPCMIsFloatKey:      @NO,
                            AVLinearPCMIsBigEndianKey:  @NO,
                            AVLinearPCMIsNonInterleaved: @NO,
                        };
                        break;
                    case AudioCodec::PCM_S24LE:
                        audioSettings = @{
                            AVFormatIDKey:              @(kAudioFormatLinearPCM),
                            AVSampleRateKey:            @(impl.pendingAudioSampleRate),
                            AVNumberOfChannelsKey:      @(impl.pendingAudioChannels),
                            AVLinearPCMBitDepthKey:     @24,
                            AVLinearPCMIsFloatKey:      @NO,
                            AVLinearPCMIsBigEndianKey:  @NO,
                            AVLinearPCMIsNonInterleaved: @NO,
                        };
                        break;
                    case AudioCodec::PCM_F32LE:
                        audioSettings = @{
                            AVFormatIDKey:              @(kAudioFormatLinearPCM),
                            AVSampleRateKey:            @(impl.pendingAudioSampleRate),
                            AVNumberOfChannelsKey:      @(impl.pendingAudioChannels),
                            AVLinearPCMBitDepthKey:     @32,
                            AVLinearPCMIsFloatKey:      @YES,
                            AVLinearPCMIsBigEndianKey:  @NO,
                            AVLinearPCMIsNonInterleaved: @NO,
                        };
                        break;
                    default:  // AAC
                        audioSettings = @{
                            AVFormatIDKey:           @(kAudioFormatMPEG4AAC),
                            AVSampleRateKey:         @(impl.pendingAudioSampleRate),
                            AVNumberOfChannelsKey:   @(impl.pendingAudioChannels),
                            AVEncoderBitRateKey:     @(impl.pendingAudioBitrate),
                        };
                        break;
                }
                AVAssetWriterInput* aInput =
                    [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                      outputSettings:audioSettings];
                if (aInput && [impl.writer canAddInput:aInput]) {
                    aInput.expectsMediaDataInRealTime = NO;
                    [impl.writer addInput:aInput];
                    impl.audioInput = [aInput retain];
                    impl.audioInputAdded = YES;
                    NSLog(@"[Muxer] 音声 input を事前登録: SR=%d ch=%d codec=%d bps=%d",
                          impl.pendingAudioSampleRate, impl.pendingAudioChannels,
                          (int)impl.pendingAudioCodec, impl.pendingAudioBitrate);
                } else {
                    NSLog(@"[Muxer] 音声 input の事前登録に失敗");
                }
                impl.pendingAudioTrack = NO;
            }
        }

        // 対象の input スロットを選択
        AVAssetWriterInput** inputSlot =
            (mediaType == kCMMediaType_Video) ? &impl.videoInput : &impl.audioInput;
        if (!*inputSlot) {
            // startWriting 前かどうかを確認（後なら canAddInput は false を返す）
            if (impl.writingStarted) {
                NSLog(@"[Muxer] startWriting 後に input を追加しようとしました（不可）");
                impl.lastError = PbveError::IoError;
                return false;
            }
            AVMediaType avMediaType = (mediaType == kCMMediaType_Video) ? AVMediaTypeVideo : AVMediaTypeAudio;
            AVAssetWriterInput* input =
                [AVAssetWriterInput assetWriterInputWithMediaType:avMediaType
                                                   outputSettings:nil
                                                 sourceFormatHint:fmt];
            if (!input || ![impl.writer canAddInput:input]) {
                NSLog(@"[Muxer] canAddInput 失敗 (mediaType=%u)", mediaType);
                impl.lastError = PbveError::IoError;
                return false;
            }
            input.expectsMediaDataInRealTime = NO;
            [impl.writer addInput:input];
            *inputSlot = [input retain];

            if (mediaType == kCMMediaType_Video) {
                impl.videoInputAdded = YES;
            } else {
                impl.audioInputAdded = YES;
            }
        }

        // startWriting を一度だけ呼ぶ
        if (!impl.writingStarted) {
            if (![impl.writer startWriting]) {
                NSLog(@"[Muxer] AVAssetWriter startWriting 失敗: %@",
                      impl.writer.error.localizedDescription);
                impl.lastError = PbveError::IoError;
                return false;
            }
            impl.writingStarted = true;
        }

        // セッション開始: 最初のパケットの PTS を基準とする
        if (!impl.sessionStarted) {
            const CMTime samplePts = CMSampleBufferGetPresentationTimeStamp(sample);
            if (CMTIME_IS_INVALID(impl.pendingSessionStartTime) ||
                CMTimeCompare(samplePts, impl.pendingSessionStartTime) < 0) {
                impl.pendingSessionStartTime = samplePts;
            }
            // 全 input が揃っているか確認してからセッション開始
            const BOOL videoReady = impl.videoInputAdded;
            const BOOL audioReady = impl.audioInputAdded;
            // video のみ or audio のみ or 両方揃った場合にセッション開始
            if ((videoReady && !impl.pendingAudioTrack && !audioReady) ||
                (!videoReady && audioReady) ||
                (videoReady && audioReady)) {
                if (!CMTIME_IS_INVALID(impl.pendingSessionStartTime)) {
                    [impl.writer startSessionAtSourceTime:impl.pendingSessionStartTime];
                    impl.sessionStarted = true;
                }
            }
        }

        impl.nativeMode = true;
        AVAssetWriterInput* input = *inputSlot;

        // readyForMoreMediaData が false の場合は最大 500ms 待機する（HWエンコーダのバックプレッシャー対応）
        for (int i = 0; i < 500 && !input.readyForMoreMediaData; ++i) {
            usleep(1000); // 1ms スリープ
        }
        if (!input.readyForMoreMediaData) {
            NSLog(@"[Muxer] readyForMoreMediaData タイムアウト (mediaType=%u)", mediaType);
            impl.lastError = PbveError::IoError;
            return false;
        }

        CMTime samplePts = CMSampleBufferGetPresentationTimeStamp(sample);
        NSLog(@"[Muxer] appendSampleBuffer PTS=%.6f data=%zu bytes",
              CMTIME_IS_NUMERIC(samplePts) ? CMTimeGetSeconds(samplePts) : -1.0,
              CMBlockBufferGetDataLength(CMSampleBufferGetDataBuffer(sample)));

        if (![input appendSampleBuffer:sample]) {
            NSLog(@"[Muxer] appendSampleBuffer 失敗: %@ (code=%ld domain=%@)",
                  impl.writer.error.localizedDescription,
                  (long)impl.writer.error.code,
                  impl.writer.error.domain);
            impl.lastError = PbveError::IoError;
            return false;
        }
        // appendSampleBuffer が YES を返しても writer が failed になる場合がある（非同期）
        if (impl.writer.status == AVAssetWriterStatusFailed) {
            NSLog(@"[Muxer] appendSampleBuffer 後 writer failed: %@ (code=%ld domain=%@)",
                  impl.writer.error.localizedDescription,
                  (long)impl.writer.error.code,
                  impl.writer.error.domain);
            impl.lastError = PbveError::IoError;
            return false;
        }
        return true;
    }

    if (impl.nativeMode) {
        impl.lastError = PbveError::IoError;
        return false;
    }

    // ネイティブモード以外: rawファイルに直接書き出す
    if (!impl.rawOut.is_open()) {
        impl.rawOut.open(impl.path, std::ios::binary | std::ios::trunc);
        if (!impl.rawOut.is_open()) {
            impl.lastError = PbveError::IoError;
            return false;
        }
    }

    if (packet.data.empty()) return true;
    impl.rawOut.write(reinterpret_cast<const char*>(packet.data.data()),
                      static_cast<std::streamsize>(packet.data.size()));
    if (!impl.rawOut.good()) {
        impl.lastError = PbveError::IoError;
        return false;
    }
    return true;
}

void Muxer::markVideoAsFinished() {
    auto& impl = *m_impl;
    if (impl.videoInput) {
        [impl.videoInput markAsFinished];
        impl.videoInput = nil;  // 二重markAsFinished防止（finalize()でも呼ばれるため）
        NSLog(@"[Muxer] markVideoAsFinished: ビデオInput完了");
    }
}

bool Muxer::finalize() {
    auto& impl = *m_impl;
    if (!impl.headerWritten) return false;

    if (impl.writer) {
        if (impl.videoInput) [impl.videoInput markAsFinished];
        if (impl.audioInput) [impl.audioInput markAsFinished];
        if (impl.sessionStarted) {
            // macOS 10.9+ で finishWriting は deprecated のため
            // finishWritingWithCompletionHandler + dispatch_semaphore で同期完了させる
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            [impl.writer finishWritingWithCompletionHandler:^{
                dispatch_semaphore_signal(sem);
            }];
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);

            if (impl.writer.status != AVAssetWriterStatusCompleted) {
                NSLog(@"[Muxer] finalize 失敗 (status=%ld): %@\n  code=%ld domain=%@\n  userInfo=%@",
                      (long)impl.writer.status,
                      impl.writer.error.localizedDescription,
                      (long)impl.writer.error.code,
                      impl.writer.error.domain,
                      impl.writer.error.userInfo);
                impl.lastError = PbveError::IoError;
                return false;
            }
        }
        return true;
    }

    if (impl.rawOut.is_open()) {
        impl.rawOut.flush();
        if (!impl.rawOut.good()) {
            impl.lastError = PbveError::IoError;
            return false;
        }
    }
    return true;
}

void* Muxer::getFormatContext() const { return nullptr; }
PbveError Muxer::getLastError() const { return m_impl->lastError; }

void Muxer::close() {
    auto& impl = *m_impl;
    if (impl.rawOut.is_open()) {
        impl.rawOut.close();
    }
    if (impl.videoInput) {
        [impl.videoInput release];
        impl.videoInput = nil;
    }
    if (impl.audioInput) {
        [impl.audioInput release];
        impl.audioInput = nil;
    }
    if (impl.writer) {
        if (impl.writer.status == AVAssetWriterStatusWriting) {
            [impl.writer cancelWriting];
        }
        [impl.writer release];
        impl.writer = nil;
    }
    impl.sessionStarted = false;
    impl.writingStarted = false;
    impl.nativeMode = false;
    impl.headerWritten = false;

    impl.pendingSessionStartTime = kCMTimeInvalid;
    impl.videoInputAdded = NO;
    impl.audioInputAdded = NO;
    impl.pendingAudioTrack  = NO;
    impl.pendingAudioCodec  = AudioCodec::AAC;
    impl.expectedTrackMask  = -1;
}

} // namespace pbve
