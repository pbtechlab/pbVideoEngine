/**
 * @file pbVideoEngine.cpp
 * @brief pbVideoEngine メインクラス実装
 *
 * 内部実装はPImplパターンで隠蔽。
 * OSネイティブAPIを使用する全実装はこのファイルと各サブコンポーネントに集約。
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/pbVideoEngine.h"
#include "pbVideoEngine/Demuxer.h"
#include "pbVideoEngine/Decoder.h"
#include "pbVideoEngine/Encoder.h"
#include "pbVideoEngine/AudioProcessor.h"
#include "pbVideoEngine/FilterGraph.h"
#include "pbVideoEngine/TimelineController.h"
#include "pbVideoEngine/SeekPlanner.h"
#include "pbVideoEngine/FrameCache.h"
#include "pbVideoEngine/HwAccelManager.h"
#include "providers/ProviderFactory.h"

#include <sstream>
#include <mutex>
#include <thread>
#include <atomic>
#include <cstring>
#include <algorithm>

namespace pbve {

// ============================================================
// Impl（PImplパターン）
// ============================================================

struct pbVideoEngine::Impl {
    // 内部コンポーネント
    std::unique_ptr<Demuxer>           demuxer;
    std::unique_ptr<VideoDecoder>      videoDecoder;
    std::unique_ptr<AudioDecoder>      audioDecoder;
    std::unique_ptr<AudioProcessor>    audioProcessor;
    std::unique_ptr<FilterGraph>       filterGraph;
    std::unique_ptr<TimelineController> timeline;
    std::unique_ptr<FrameCache>        frameCache;
    std::unique_ptr<HwAccelManager>    hwAccelMgr;

    // 状態
    bool isOpen = false;
    PbveError lastError = PbveError::None;
    std::string lastErrorMsg;

    // 設定
    LogCallback logCallback;
    std::vector<HwAccelType> hwPriority;
    int frameCacheSize = 30;
    BackendPolicy backendPolicy = BackendPolicy::Auto;
    bool cfrEnabled = false;
    TimeBase cfrTargetFps = {30, 1};
    double slowRatio = 1.0;
    std::vector<pbVideoEngine::TitleOverlay> overlays;

    // マルチスレッド
    mutable std::mutex mutex;

    // ログ出力
    void log(LogLevel level, const std::string& msg) {
        if (logCallback) {
            logCallback(level, msg);
        }
    }

    void setError(PbveError err, const std::string& msg) {
        lastError = err;
        lastErrorMsg = msg;
        log(LogLevel::Error, msg);
    }

};

// ============================================================
// pbVideoEngine 実装
// ============================================================

pbVideoEngine::pbVideoEngine()
    : m_impl(std::make_unique<Impl>())
{
    m_impl->demuxer     = std::make_unique<Demuxer>();
    m_impl->hwAccelMgr  = std::make_unique<HwAccelManager>();
    m_impl->frameCache  = std::make_unique<FrameCache>(30);
    m_impl->timeline    = std::make_unique<TimelineController>();
    setProviderBackendPolicy(m_impl->backendPolicy);
}

pbVideoEngine::~pbVideoEngine() {
    close();
}

pbVideoEngine::pbVideoEngine(pbVideoEngine&&) noexcept = default;
pbVideoEngine& pbVideoEngine::operator=(pbVideoEngine&&) noexcept = default;

void pbVideoEngine::setLogCallback(LogCallback cb) {
    m_impl->logCallback = std::move(cb);
}

void pbVideoEngine::setHwAccelPriority(const std::vector<HwAccelType>& types) {
    m_impl->hwPriority = types;
}

void pbVideoEngine::setFrameCacheSize(int maxFrames) {
    m_impl->frameCacheSize = maxFrames;
    if (m_impl->frameCache) {
        m_impl->frameCache->setMaxFrames(maxFrames);
    }
}

void pbVideoEngine::setBackendPolicy(BackendPolicy policy) {
    m_impl->backendPolicy = policy;
    setProviderBackendPolicy(policy);
}

BackendPolicy pbVideoEngine::getBackendPolicy() const {
    return m_impl->backendPolicy;
}

// ============================================================
// open
// ============================================================

bool pbVideoEngine::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    if (m_impl->isOpen) {
        close();
    }

    m_impl->log(LogLevel::Info, "Opening: " + path);

    // 1. デマルチプレクス開始
    if (!m_impl->demuxer->open(path)) {
        m_impl->setError(m_impl->demuxer->getLastError(), "Demuxer open failed: " + path);
        return false;
    }

    auto info = m_impl->demuxer->getStreamInfo();
    m_impl->timeline->init(info);

    // 2. HWアクセル初期化（優先順に試行）
    auto& hwMgr = *m_impl->hwAccelMgr;
    auto priorities = m_impl->hwPriority.empty()
                      ? hwMgr.getAvailable()
                      : m_impl->hwPriority;

    // 3. 動画デコーダ初期化
    if (info.hasVideo()) {
        m_impl->videoDecoder = std::make_unique<VideoDecoder>();
        const auto& stream = info.videoStreams[0];

        if (!m_impl->videoDecoder->init(stream, m_impl->hwAccelMgr.get(), priorities)) {
            m_impl->setError(PbveError::CodecNotFound, "Video decoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info,
            "Video decoder: " + m_impl->videoDecoder->getDecoderName());
    }

    // 4. 音声デコーダ初期化（失敗は非致命的: NativeOnly では stub が失敗することがある）
    if (info.hasAudio()) {
        m_impl->audioDecoder = std::make_unique<AudioDecoder>();
        const auto& stream = info.audioStreams[0];

        if (!m_impl->audioDecoder->init(stream)) {
            // 音声デコーダ初期化失敗は警告に留め、動画のみで続行する
            m_impl->log(LogLevel::Warning,
                "Audio decoder init failed (audio will be unavailable): "
                + std::string(errorToString(m_impl->audioDecoder->getLastError())));
            m_impl->audioDecoder.reset();
        } else {
            m_impl->log(LogLevel::Info,
                "Audio decoder: " + m_impl->audioDecoder->getDecoderName());

            // 音声プロセッサ初期化（変換不要でもマスタークロック管理のため初期化）
            m_impl->audioProcessor = std::make_unique<AudioProcessor>();
            const auto& aInfo = info.audioStreams[0];
            AudioConvertParams params;
            params.srcSampleRate    = aInfo.sampleRate;
            params.dstSampleRate    = aInfo.sampleRate;
            params.srcChannels      = aInfo.channels;
            params.dstChannels      = aInfo.channels;
            params.srcChannelLayout = aInfo.channelLayout;
            params.dstChannelLayout = aInfo.channelLayout;
            params.srcFormat        = aInfo.sampleFormat;
            params.dstFormat        = aInfo.sampleFormat;
            m_impl->audioProcessor->init(params);
        }
    }

    m_impl->isOpen = true;
    m_impl->log(LogLevel::Info, "Open succeeded");
    return true;
}

// ============================================================
// close
// ============================================================

void pbVideoEngine::close() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    if (!m_impl->isOpen) return;

    if (m_impl->audioProcessor) { m_impl->audioProcessor->close(); m_impl->audioProcessor.reset(); }
    if (m_impl->filterGraph)    { m_impl->filterGraph->close();    m_impl->filterGraph.reset(); }
    if (m_impl->videoDecoder)   { m_impl->videoDecoder->close();   m_impl->videoDecoder.reset(); }
    if (m_impl->audioDecoder)   { m_impl->audioDecoder->close();   m_impl->audioDecoder.reset(); }
    if (m_impl->demuxer)        { m_impl->demuxer->close(); }
    if (m_impl->frameCache)     { m_impl->frameCache->clear(); }
    if (m_impl->hwAccelMgr)     { m_impl->hwAccelMgr->release(); }

    m_impl->isOpen = false;
    m_impl->log(LogLevel::Info, "Closed.");
}

bool pbVideoEngine::isOpen() const {
    return m_impl->isOpen;
}

PbveError pbVideoEngine::getLastError() const {
    return m_impl->lastError;
}

std::string pbVideoEngine::getLastErrorMessage() const {
    return m_impl->lastErrorMsg;
}

StreamInfo pbVideoEngine::getStreamInfo() const {
    if (!m_impl->isOpen) return {};
    return m_impl->demuxer->getStreamInfo();
}

HwAccelType pbVideoEngine::getActiveHwAccel() const {
    if (m_impl->videoDecoder) {
        return m_impl->videoDecoder->getActiveHwAccel();
    }
    return HwAccelType::None;
}

// ============================================================
// decodeNextFrame
// ============================================================

VideoFrame pbVideoEngine::decodeNextFrame() {
    if (!m_impl->isOpen || !m_impl->videoDecoder) {
        return {};
    }

    auto info = m_impl->demuxer->getStreamInfo();
    const int videoIdx = info.defaultVideoStreamIndex;

    // パケットを動画パケットが来るまで読み続ける
    while (true) {
        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) {
            // EOS: ドレイン
            return m_impl->videoDecoder->drain();
        }

        if (pkt.streamIndex == videoIdx) {
            auto frame = m_impl->videoDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                m_impl->frameCache->put(frame);
                return frame;
            }
        } else if (pkt.streamIndex == info.defaultAudioStreamIndex) {
            // 音声パケットも処理してマスタークロックを更新
            if (m_impl->audioDecoder) {
                auto aFrame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
                if (aFrame.isValid() && m_impl->audioProcessor) {
                    m_impl->timeline->updateMasterClock(aFrame.presentationTimeSec());
                }
            }
        }
    }
}

// ============================================================
// seekToPts
// ============================================================

VideoFrame pbVideoEngine::seekToPts(int64_t pts) {
    if (!m_impl->isOpen) return {};

    auto info = m_impl->demuxer->getStreamInfo();
    const int videoIdx = info.defaultVideoStreamIndex;
    if (videoIdx < 0) return {};

    const auto& vInfo = info.videoStreams[0];
    const int64_t keyframePts = m_impl->timeline->resolveSeekKeyframePts(pts);
    int64_t frameDurationPts = 0;
    if (vInfo.frameRate.num > 0 && vInfo.frameRate.den > 0) {
        frameDurationPts = secondsToPts(
            static_cast<double>(vInfo.frameRate.den) / vInfo.frameRate.num,
            vInfo.timeBase);
    }
    const auto seekPlan = planVideoSeek(pts, keyframePts, frameDurationPts);

    m_impl->log(LogLevel::Debug, "Seek to PTS: " + std::to_string(pts));

    // シーク実行
    if (!m_impl->demuxer->seekToPts(videoIdx, seekPlan.demuxSeekPts)) {
        m_impl->setError(PbveError::SeekFailed, "Seek failed at PTS=" + std::to_string(pts));
        return {};
    }

    // デコーダバッファフラッシュ
    m_impl->videoDecoder->flush();
    if (m_impl->audioDecoder) m_impl->audioDecoder->flush();
    m_impl->frameCache->evictBefore(pts);
    m_impl->timeline->onSeek(pts);

    // シーク後、目的PTSまでデコードを進める
    while (true) {
        auto frame = decodeNextFrame();
        if (!frame.isValid()) break;

        // 目的PTSに到達またはそれ以降ならば返す
        if (frame.pts >= pts) {
            return frame;
        }
    }

    return {};
}

VideoFrame pbVideoEngine::seekToSeconds(double seconds) {
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return {};
    const auto& vInfo = info.videoStreams[0];
    int64_t pts = secondsToPts(seconds, vInfo.timeBase);
    return seekToPts(pts);
}

// ============================================================
// decodeNextAudio
// ============================================================

AudioFrame pbVideoEngine::decodeNextAudio() {
    if (!m_impl->isOpen || !m_impl->audioDecoder) return {};

    auto info = m_impl->demuxer->getStreamInfo();
    const int audioIdx = info.defaultAudioStreamIndex;

    while (true) {
        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) {
            return m_impl->audioDecoder->drain();
        }

        if (pkt.streamIndex == audioIdx) {
            auto frame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                // マスタークロック更新
                m_impl->timeline->updateMasterClock(frame.presentationTimeSec());
                return frame;
            }
        }
    }
}

AudioFrame pbVideoEngine::seekAudioToPts(int64_t pts) {
    if (!m_impl->isOpen) return {};

    auto info = m_impl->demuxer->getStreamInfo();
    if (info.defaultAudioStreamIndex < 0 || info.audioStreams.empty()) return {};

    const auto& aInfo = info.audioStreams[0];
    const auto videoTb = info.videoStreams.empty() ? aInfo.timeBase : info.videoStreams[0].timeBase;
    const int64_t alignedAudioPts = computeAudioSeekPtsForVideoTarget(
        pts, videoTb, aInfo.timeBase, aInfo.sampleRate);

    m_impl->demuxer->seekToPts(info.defaultAudioStreamIndex, alignedAudioPts);
    if (m_impl->audioDecoder) m_impl->audioDecoder->flush();
    if (m_impl->audioProcessor) m_impl->audioProcessor->reset();

    return decodeNextAudio();
}

// ============================================================
// exportRange
// ============================================================

bool pbVideoEngine::exportRange(
    int64_t startPts,
    int64_t endPts,
    const ExportProfile& profile,
    ProgressCallback progressCb)
{
    if (!m_impl->isOpen) {
        m_impl->setError(PbveError::NotInitialized, "Engine not open");
        return false;
    }

    m_impl->log(LogLevel::Info,
        "Export: " + profile.outputPath +
        " PTS[" + std::to_string(startPts) + " - " + std::to_string(endPts) + "]");

    auto info = getStreamInfo();

    // --- コンテナ形式を拡張子から推測 ---
    std::string fmtName = profile.outputPath;
    const auto dotPos = fmtName.find_last_of('.');
    if (dotPos != std::string::npos) {
        fmtName = fmtName.substr(dotPos + 1);
        // 小文字に変換
        for (char& c : fmtName) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
    } else {
        fmtName = "mp4";
    }

    // --- Muxer 初期化（formatName を渡す）---
    auto muxer = std::make_unique<Muxer>();
    if (!muxer->open(profile.outputPath, fmtName)) {
        m_impl->setError(PbveError::IoError, "Cannot open output: " + profile.outputPath);
        return false;
    }

    // --- 動画エンコーダ ---
    std::unique_ptr<VideoEncoder> vEncoder;
    if (info.hasVideo() && !profile.copyVideoStream) {
        vEncoder = std::make_unique<VideoEncoder>();
        if (!vEncoder->init(profile.video, m_impl->hwAccelMgr.get())) {
            m_impl->setError(PbveError::EncodeFailed, "Video encoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info, "Video encoder: " + vEncoder->getEncoderName());
    }

    // --- 音声エンコーダ（失敗は非致命的: audio なしで続行）---
    std::unique_ptr<AudioEncoder> aEncoder;
    if (info.hasAudio() && !profile.copyAudioStream) {
        aEncoder = std::make_unique<AudioEncoder>();
        if (!aEncoder->init(profile.audio)) {
            m_impl->log(LogLevel::Warning,
                "Audio encoder init failed, export will be video-only: "
                + std::string(errorToString(aEncoder->getLastError())));
            aEncoder.reset();
        } else {
            m_impl->log(LogLevel::Info, "Audio encoder: " + aEncoder->getEncoderName());
        }
    }

    // --- ヘッダ書き込み ---
    if (!muxer->writeHeader()) {
        m_impl->setError(PbveError::IoError, "Muxer writeHeader failed");
        return false;
    }

    // --- シーク ---
    seekToPts(startPts);

    // --- タイムベース取得 ---
    const TimeBase videoTb = info.videoStreams.empty()
        ? TimeBase{1, 1} : info.videoStreams[0].timeBase;
    const TimeBase audioTb = info.audioStreams.empty()
        ? videoTb : info.audioStreams[0].timeBase;

    // 総 Duration 計算（進捗用）
    const double totalSec = ptsToSeconds(endPts - startPts, videoTb);

    // --- デコード→エンコードループ ---
    bool videoDone = !info.hasVideo() || !vEncoder;
    bool audioDone = !info.hasAudio() || !aEncoder;

    const auto videoIdx = info.defaultVideoStreamIndex;
    const auto audioIdx = info.defaultAudioStreamIndex;

    // 音声 endPts を動画タイムベースから音声タイムベースに変換
    const int64_t audioEndPts = (audioTb.num > 0 && audioTb.den > 0
                                 && videoTb.num > 0 && videoTb.den > 0)
        ? static_cast<int64_t>(
            static_cast<double>(endPts) * videoTb.num / videoTb.den
            * audioTb.den / audioTb.num)
        : endPts;

    while (!(videoDone && audioDone)) {
        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) break;

        // 動画終端チェック
        if (pkt.streamIndex == videoIdx && !videoDone && pkt.pts >= endPts) {
            videoDone = true;
            continue;
        }
        // 音声終端チェック（音声タイムベース基準で比較）
        if (pkt.streamIndex == audioIdx && !audioDone && pkt.pts >= audioEndPts) {
            audioDone = true;
            continue;
        }

        // 動画処理
        if (pkt.streamIndex == videoIdx && !videoDone && vEncoder
            && m_impl->videoDecoder) {
            auto frame = m_impl->videoDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid() && frame.pts <= endPts) {
                auto encoded = vEncoder->encode(frame);
                if (encoded.isValid()) {
                    if (!muxer->writePacket(encoded)) {
                        m_impl->log(LogLevel::Warning,
                            "Muxer::writePacket failed for video PTS="
                            + std::to_string(encoded.pts));
                    }
                }
                // 進捗更新
                const double processedSec =
                    frame.presentationTimeSec() - ptsToSeconds(startPts, videoTb);
                if (progressCb && totalSec > 0) {
                    progressCb(std::min(1.0, processedSec / totalSec));
                }
            }
        }

        // 音声処理
        if (pkt.streamIndex == audioIdx && !audioDone && aEncoder
            && m_impl->audioDecoder) {
            auto frame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                auto encoded = aEncoder->encode(frame);
                if (encoded.isValid()) {
                    if (!muxer->writePacket(encoded)) {
                        m_impl->log(LogLevel::Warning,
                            "Muxer::writePacket failed for audio PTS="
                            + std::to_string(encoded.pts));
                    }
                }
            }
        }
    }

    // --- ドレイン ---
    if (vEncoder) {
        while (true) {
            auto ep = vEncoder->drain();
            if (!ep.isValid()) break;
            muxer->writePacket(ep);
        }
    }
    if (aEncoder) {
        while (true) {
            auto ep = aEncoder->drain();
            if (!ep.isValid()) break;
            muxer->writePacket(ep);
        }
    }

    if (!muxer->finalize()) {
        m_impl->setError(PbveError::IoError, "Muxer finalize failed");
        return false;
    }

    if (progressCb) progressCb(1.0);
    m_impl->log(LogLevel::Info, "Export completed: " + profile.outputPath);
    return true;
}

bool pbVideoEngine::exportRangeSeconds(
    double startSec, double endSec,
    const ExportProfile& profile,
    ProgressCallback progressCb)
{
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return false;
    const auto& tb = info.videoStreams[0].timeBase;
    return exportRange(secondsToPts(startSec, tb), secondsToPts(endSec, tb), profile, progressCb);
}

// ============================================================
// generateThumbnail
// ============================================================

Thumbnail pbVideoEngine::generateThumbnail(int64_t pts, int width, int height) {
    // キャッシュ確認
    auto cached = m_impl->frameCache->get(pts);
    VideoFrame frame;
    if (cached.has_value()) {
        frame = *cached;
    } else {
        frame = seekToPts(pts);
    }

    if (!frame.isValid()) return {};

    // スケール要求が元サイズと異なる場合は platformResizeRGBA を試みる
    int outW = (width > 0)  ? width  : frame.width;
    int outH = (height > 0) ? height : frame.height;

    if (outW != frame.width || outH != frame.height) {
        // まずフレームを RGBA に変換してからリサイズする
        std::vector<uint8_t> srcRGBA;
        bool sourceIsRGBA = false;

        if (frame.format == PixelFormat::RGBA && !frame.data.empty() && frame.data[0]) {
            // 既に RGBA: そのままコピー
            srcRGBA.assign(
                frame.data[0],
                frame.data[0] + static_cast<size_t>(frame.width) * frame.height * 4);
            sourceIsRGBA = true;
        } else if (frame.format == PixelFormat::BGRA && !frame.data.empty() && frame.data[0]) {
            // BGRA → RGBA 変換（B/R チャンネルを入れ替える）
            srcRGBA.resize(static_cast<size_t>(frame.width) * frame.height * 4);
            const uint8_t* src = frame.data[0];
            for (int i = 0; i < frame.width * frame.height; ++i) {
                srcRGBA[i * 4 + 0] = src[i * 4 + 2]; // R
                srcRGBA[i * 4 + 1] = src[i * 4 + 1]; // G
                srcRGBA[i * 4 + 2] = src[i * 4 + 0]; // B
                srcRGBA[i * 4 + 3] = src[i * 4 + 3]; // A
            }
            sourceIsRGBA = true;
        } else if (frame.format == PixelFormat::NV12
                   && frame.data.size() >= 2
                   && frame.data[0] && frame.data[1]) {
            // NV12 → RGBA 変換（BT.601 limited range YUV → RGB）
            srcRGBA.resize(static_cast<size_t>(frame.width) * frame.height * 4);
            const uint8_t* yPlane  = frame.data[0];
            const uint8_t* uvPlane = frame.data[1];
            const int w = frame.width;
            const int h = frame.height;
            const int yStride  = frame.linesize.empty()          ? w : frame.linesize[0];
            const int uvStride = frame.linesize.size() < 2       ? w : frame.linesize[1];
            for (int row = 0; row < h; ++row) {
                for (int col = 0; col < w; ++col) {
                    const int y  = static_cast<int>(yPlane[row * yStride + col]) - 16;
                    const int uvRow = row / 2;
                    const int uvCol = (col / 2) * 2;
                    const int u  = static_cast<int>(uvPlane[uvRow * uvStride + uvCol])     - 128;
                    const int v  = static_cast<int>(uvPlane[uvRow * uvStride + uvCol + 1]) - 128;
                    const int r = std::clamp((298 * y + 409 * v + 128) >> 8, 0, 255);
                    const int g = std::clamp((298 * y - 100 * u - 208 * v + 128) >> 8, 0, 255);
                    const int b = std::clamp((298 * y + 516 * u + 128) >> 8, 0, 255);
                    const int idx = (row * w + col) * 4;
                    srcRGBA[idx + 0] = static_cast<uint8_t>(r);
                    srcRGBA[idx + 1] = static_cast<uint8_t>(g);
                    srcRGBA[idx + 2] = static_cast<uint8_t>(b);
                    srcRGBA[idx + 3] = 255;
                }
            }
            sourceIsRGBA = true;
        }

        if (sourceIsRGBA && !srcRGBA.empty()) {
            // プラットフォーム固有のリサイズを呼ぶ（vImage / D3D11 等）
            auto resized = platformResizeRGBA(
                srcRGBA.data(), frame.width, frame.height, outW, outH);
            if (!resized.empty()) {
                Thumbnail thumb;
                thumb.pts      = pts;
                thumb.width    = outW;
                thumb.height   = outH;
                thumb.rgbaData = std::move(resized);
                return thumb;
            }
        }

        m_impl->setError(PbveError::InvalidArgument,
            "Thumbnail resize not available for this pixel format in native-only mode");
        return {};
    }

    // リサイズ不要パス: 元サイズのまま RGBA/BGRA 変換
    Thumbnail thumb;
    thumb.pts = pts;
    thumb.width = outW;
    thumb.height = outH;
    thumb.rgbaData.resize(static_cast<size_t>(outW) * outH * 4);

    if (frame.format == PixelFormat::RGBA && !frame.data.empty() && frame.data[0]) {
        const size_t bytes = thumb.rgbaData.size();
        std::memcpy(thumb.rgbaData.data(), frame.data[0], bytes);
        return thumb;
    }
    if (frame.format == PixelFormat::BGRA && !frame.data.empty() && frame.data[0]) {
        const uint8_t* src = frame.data[0];
        for (int i = 0; i < outW * outH; ++i) {
            thumb.rgbaData[i * 4 + 0] = src[i * 4 + 2];
            thumb.rgbaData[i * 4 + 1] = src[i * 4 + 1];
            thumb.rgbaData[i * 4 + 2] = src[i * 4 + 0];
            thumb.rgbaData[i * 4 + 3] = src[i * 4 + 3];
        }
        return thumb;
    }

    m_impl->setError(PbveError::InvalidArgument, "Thumbnail conversion requires RGBA/BGRA frame");
    return {};
}

Thumbnail pbVideoEngine::generateThumbnailAtSeconds(double seconds, int width, int height) {
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return {};
    int64_t pts = secondsToPts(seconds, info.videoStreams[0].timeBase);
    return generateThumbnail(pts, width, height);
}

// ============================================================
// テロップ・設定系
// ============================================================

void pbVideoEngine::addTitleOverlay(const TitleOverlay& overlay) {
    m_impl->overlays.push_back(overlay);
}

void pbVideoEngine::clearTitleOverlays() {
    m_impl->overlays.clear();
}

void pbVideoEngine::setCfrConversion(bool enabled, TimeBase targetFps) {
    m_impl->cfrEnabled  = enabled;
    m_impl->cfrTargetFps = targetFps;
}

void pbVideoEngine::setSlowPlaybackRatio(double ratio) {
    m_impl->slowRatio = ratio;
}

// ============================================================
// グローバルユーティリティ
// ============================================================

const char* getVersion() {
    return "pbVideoEngine 1.0.0";
}

const char* getBackendInfo() {
    return "NativeOnly (VideoToolbox/MediaFoundation)";
}

std::vector<HwAccelType> getAvailableHwAccels() {
    HwAccelManager mgr;
    return mgr.getAvailable();
}

std::vector<VideoCodec> getSupportedVideoCodecs(const std::string& /*containerFormat*/) {
    return getNativeCodecCapabilities().videoEncodeCodecs;
}

std::vector<AudioCodec> getSupportedAudioCodecs(const std::string& /*containerFormat*/) {
    return getNativeCodecCapabilities().audioEncodeCodecs;
}

// errorToString実装
const char* errorToString(PbveError err) {
    switch (err) {
        case PbveError::None:            return "None";
        case PbveError::FileNotFound:    return "FileNotFound";
        case PbveError::InvalidFormat:   return "InvalidFormat";
        case PbveError::CodecNotFound:   return "CodecNotFound";
        case PbveError::HwAccelFailed:   return "HwAccelFailed";
        case PbveError::DecodeFailed:    return "DecodeFailed";
        case PbveError::EncodeFailed:    return "EncodeFailed";
        case PbveError::SeekFailed:      return "SeekFailed";
        case PbveError::FilterFailed:    return "FilterFailed";
        case PbveError::InvalidArgument: return "InvalidArgument";
        case PbveError::NotInitialized:  return "NotInitialized";
        case PbveError::EndOfStream:     return "EndOfStream";
        case PbveError::IoError:         return "IoError";
        default:                         return "Unknown";
    }
}

} // namespace pbve
