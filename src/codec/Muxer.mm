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

    // A/V 混在時のセッション開始時刻管理
    // 両トラックが追加されてから最小 PTS で startSessionAtSourceTime を呼ぶ
    BOOL awaitingSessionStart = NO;            ///< セッション開始待ち
    CMTime pendingSessionStartTime = kCMTimeInvalid;  ///< 現在までに確認した最小 PTS
    BOOL videoInputAdded = NO;                 ///< videoInput が追加済みか
    BOOL audioInputAdded = NO;                 ///< audioInput が追加済みか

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
                // NSError の詳細をログ出力してから PbveError にセット
                NSLog(@"[Muxer] AVAssetWriter 初期化失敗: %@", err.localizedDescription);
                impl.lastError = PbveError::IoError;
                return false;
            }
        }

        // 対象の input スロットを選択
        AVAssetWriterInput** inputSlot =
            (mediaType == kCMMediaType_Video) ? &impl.videoInput : &impl.audioInput;
        if (!*inputSlot) {
            AVMediaType avMediaType = (mediaType == kCMMediaType_Video) ? AVMediaTypeVideo : AVMediaTypeAudio;
            AVAssetWriterInput* input =
                [AVAssetWriterInput assetWriterInputWithMediaType:avMediaType
                                                   outputSettings:nil
                                                 sourceFormatHint:fmt];
            if (!input || ![impl.writer canAddInput:input]) {
                impl.lastError = PbveError::IoError;
                return false;
            }
            input.expectsMediaDataInRealTime = NO;
            [impl.writer addInput:input];
            *inputSlot = [input retain];

            // どちらの input が追加されたかを記録する
            if (mediaType == kCMMediaType_Video) {
                impl.videoInputAdded = YES;
            } else {
                impl.audioInputAdded = YES;
            }
        }

        // セッション未開始の場合は startWriting → startSession を行う
        if (!impl.sessionStarted) {
            if (![impl.writer startWriting]) {
                NSLog(@"[Muxer] AVAssetWriter startWriting 失敗: %@",
                      impl.writer.error.localizedDescription);
                impl.lastError = PbveError::IoError;
                return false;
            }

            // A/V 両方が必要かどうかを確認し、セッション開始 PTS を決定する。
            // 最初のサンプルの PTS を pendingSessionStartTime に保存し、
            // 両方の input が揃ったタイミングで startSessionAtSourceTime を呼ぶ。
            const CMTime samplePts = CMSampleBufferGetPresentationTimeStamp(sample);

            if (CMTIME_IS_INVALID(impl.pendingSessionStartTime)) {
                impl.pendingSessionStartTime = samplePts;
            } else {
                // より小さい PTS を採用する（A/V 同期の基準を揃える）
                if (CMTimeCompare(samplePts, impl.pendingSessionStartTime) < 0) {
                    impl.pendingSessionStartTime = samplePts;
                }
            }

            // video-only: videoInput が追加されたら即座に開始
            // audio-only: audioInput が追加されたら即座に開始
            // A/V 両方: 両方の input が追加された後に開始
            const BOOL videoReady = impl.videoInputAdded;
            const BOOL audioReady = impl.audioInputAdded;
            const BOOL bothExpected = (videoReady && audioReady);
            // どちらか一方しか使わない場合は今のサンプルで開始する
            if (bothExpected || (!videoReady && audioReady) || (videoReady && !audioReady)) {
                if (!CMTIME_IS_INVALID(impl.pendingSessionStartTime)) {
                    [impl.writer startSessionAtSourceTime:impl.pendingSessionStartTime];
                    impl.sessionStarted = true;
                }
            }
        }

        impl.nativeMode = true;
        AVAssetWriterInput* input = *inputSlot;

        // readyForMoreMediaData が false の場合は最大 100ms 待機する
        for (int i = 0; i < 100 && !input.readyForMoreMediaData; ++i) {
            usleep(1000); // 1ms スリープ
        }
        if (!input.readyForMoreMediaData) {
            NSLog(@"[Muxer] readyForMoreMediaData タイムアウト (mediaType=%u)", mediaType);
            impl.lastError = PbveError::IoError;
            return false;
        }

        if (![input appendSampleBuffer:sample]) {
            NSLog(@"[Muxer] appendSampleBuffer 失敗: %@",
                  impl.writer.error.localizedDescription);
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
                NSLog(@"[Muxer] finalize 失敗 (status=%ld): %@",
                      (long)impl.writer.status,
                      impl.writer.error.localizedDescription);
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
    impl.nativeMode = false;
    impl.headerWritten = false;

    // セッション開始待ちフラグをリセット
    impl.awaitingSessionStart = NO;
    impl.pendingSessionStartTime = kCMTimeInvalid;
    impl.videoInputAdded = NO;
    impl.audioInputAdded = NO;
    impl.expectedTrackMask = -1;
}

} // namespace pbve
