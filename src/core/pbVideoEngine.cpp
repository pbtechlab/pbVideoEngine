/**
 * @file pbVideoEngine.cpp
 * @brief pbVideoEngine メインクラス実装
 *
 * 内部実装はPImplパターンで隠蔽。
 * FFmpeg APIを直接使用する全実装はこのファイルと各サブコンポーネントに集約。
 */

#include "pbVideoEngine/pbVideoEngine.h"
#include "pbVideoEngine/Demuxer.h"
#include "pbVideoEngine/Decoder.h"
#include "pbVideoEngine/Encoder.h"
#include "pbVideoEngine/AudioProcessor.h"
#include "pbVideoEngine/FilterGraph.h"
#include "pbVideoEngine/TimelineController.h"
#include "pbVideoEngine/FrameCache.h"
#include "pbVideoEngine/HwAccelManager.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

#include <sstream>
#include <mutex>
#include <thread>
#include <atomic>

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

    // FFmpegのエラーコードを文字列に変換
    static std::string ffmpegErrStr(int errCode) {
        char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
        av_strerror(errCode, buf, sizeof(buf));
        return std::string(buf);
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
        auto* fmtCtx = m_impl->demuxer->getFormatContext();
        auto* stream = fmtCtx->streams[info.defaultVideoStreamIndex];

        if (!m_impl->videoDecoder->init(stream, m_impl->hwAccelMgr.get(), priorities)) {
            m_impl->setError(PbveError::CodecNotFound, "Video decoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info,
            "Video decoder: " + m_impl->videoDecoder->getDecoderName());
    }

    // 4. 音声デコーダ初期化
    if (info.hasAudio()) {
        m_impl->audioDecoder = std::make_unique<AudioDecoder>();
        auto* fmtCtx = m_impl->demuxer->getFormatContext();
        auto* stream = fmtCtx->streams[info.defaultAudioStreamIndex];

        if (!m_impl->audioDecoder->init(stream)) {
            m_impl->setError(PbveError::CodecNotFound, "Audio decoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info,
            "Audio decoder: " + m_impl->audioDecoder->getDecoderName());

        // 音声プロセッサ初期化（変換不要でもマスタークロック管理のため初期化）
        m_impl->audioProcessor = std::make_unique<AudioProcessor>();
        const auto& aInfo = info.audioStreams[0];
        AudioConvertParams params;
        params.srcSampleRate   = aInfo.sampleRate;
        params.dstSampleRate   = aInfo.sampleRate;
        params.srcChannels     = aInfo.channels;
        params.dstChannels     = aInfo.channels;
        params.srcChannelLayout = aInfo.channelLayout;
        params.dstChannelLayout = aInfo.channelLayout;
        params.srcFormat       = aInfo.sampleFormat;
        params.dstFormat       = aInfo.sampleFormat;
        m_impl->audioProcessor->init(params);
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

    // GOP跨ぎ対策: タイムラインコントローラがキーフレームPTSを解決
    // → 実際はdemuxerが内部でav_seek_frame(AVSEEK_FLAG_BACKWARD)を使用
    m_impl->log(LogLevel::Debug, "Seek to PTS: " + std::to_string(pts));

    // シーク実行
    if (!m_impl->demuxer->seekToPts(videoIdx, pts)) {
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
    m_impl->demuxer->seekToPts(info.defaultAudioStreamIndex, pts);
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

    // --- Muxer初期化 ---
    auto muxer = std::make_unique<Muxer>();
    if (!muxer->open(profile.outputPath)) {
        m_impl->setError(PbveError::IoError, "Cannot open output: " + profile.outputPath);
        return false;
    }

    auto* outFmtCtx = muxer->getFormatContext();

    // --- 動画エンコーダ ---
    std::unique_ptr<VideoEncoder> vEncoder;
    if (info.hasVideo() && !profile.copyVideoStream) {
        vEncoder = std::make_unique<VideoEncoder>();
        if (!vEncoder->init(profile.video, m_impl->hwAccelMgr.get(), outFmtCtx)) {
            m_impl->setError(PbveError::EncodeFailed, "Video encoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info, "Video encoder: " + vEncoder->getEncoderName());
    }

    // --- 音声エンコーダ ---
    std::unique_ptr<AudioEncoder> aEncoder;
    if (info.hasAudio() && !profile.copyAudioStream) {
        aEncoder = std::make_unique<AudioEncoder>();
        if (!aEncoder->init(profile.audio, outFmtCtx)) {
            m_impl->setError(PbveError::EncodeFailed, "Audio encoder init failed");
            return false;
        }
        m_impl->log(LogLevel::Info, "Audio encoder: " + aEncoder->getEncoderName());
    }

    // --- ヘッダ書き込み ---
    if (!muxer->writeHeader()) {
        m_impl->setError(PbveError::IoError, "Muxer writeHeader failed");
        return false;
    }

    // --- シーク ---
    seekToPts(startPts);

    // 総Duration計算（進捗用）
    double totalSec = ptsToSeconds(endPts - startPts,
        info.videoStreams.empty() ? TimeBase{1,1} : info.videoStreams[0].timeBase);
    double processedSec = 0.0;

    // --- デコード→エンコードループ ---
    bool videoDone = !info.hasVideo();
    bool audioDone = !info.hasAudio();

    auto videoIdx = info.defaultVideoStreamIndex;
    auto audioIdx = info.defaultAudioStreamIndex;

    while (!(videoDone && audioDone)) {
        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) break;

        // 終端チェック
        if (pkt.streamIndex == videoIdx && pkt.pts >= endPts) { videoDone = true; continue; }
        if (pkt.streamIndex == audioIdx) {
            // 音声PTSを動画タイムベースに変換して比較
            // （簡略化: 実際はタイムベース変換が必要）
        }

        // 動画処理
        if (pkt.streamIndex == videoIdx && !videoDone && vEncoder) {
            auto frame = m_impl->videoDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid() && frame.pts <= endPts) {
                auto encoded = vEncoder->encode(frame);
                if (encoded.isValid()) {
                    muxer->writePacket(encoded);
                }
                // 進捗更新
                processedSec = frame.presentationTimeSec() - ptsToSeconds(startPts,
                    info.videoStreams[0].timeBase);
                if (progressCb && totalSec > 0) {
                    progressCb(std::min(1.0, processedSec / totalSec));
                }
            }
        }

        // 音声処理
        if (pkt.streamIndex == audioIdx && !audioDone && aEncoder) {
            auto frame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                auto encoded = aEncoder->encode(frame);
                if (encoded.isValid()) {
                    muxer->writePacket(encoded);
                }
            }
        }
    }

    // ドレイン
    if (vEncoder) {
        while (true) {
            auto pkt = vEncoder->drain();
            if (!pkt.isValid()) break;
            muxer->writePacket(pkt);
        }
    }
    if (aEncoder) {
        while (true) {
            auto pkt = aEncoder->drain();
            if (!pkt.isValid()) break;
            muxer->writePacket(pkt);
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

    // スケールが指定されていればSWSで縮小
    int outW = (width > 0)  ? width  : frame.width;
    int outH = (height > 0) ? height : frame.height;

    // SwsContext でRGBA変換
    SwsContext* swsCtx = sws_getContext(
        frame.width, frame.height, AV_PIX_FMT_YUV420P,  // 実際はframe.formatに対応させる
        outW, outH, AV_PIX_FMT_RGBA,
        SWS_BILINEAR, nullptr, nullptr, nullptr);

    if (!swsCtx) {
        m_impl->setError(PbveError::Unknown, "sws_getContext failed");
        return {};
    }

    Thumbnail thumb;
    thumb.pts = pts;
    thumb.width = outW;
    thumb.height = outH;
    thumb.rgbaData.resize(outW * outH * 4);

    uint8_t* dstData[1] = { thumb.rgbaData.data() };
    int dstLinesize[1]  = { outW * 4 };

    const uint8_t* srcData[4] = {};
    int srcLinesize[4] = {};
    for (int i = 0; i < (int)frame.data.size() && i < 4; ++i) {
        srcData[i]     = frame.data[i];
        srcLinesize[i] = frame.linesize[i];
    }

    sws_scale(swsCtx, srcData, srcLinesize, 0, frame.height, dstData, dstLinesize);
    sws_freeContext(swsCtx);

    return thumb;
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

const char* getFfmpegVersion() {
    return av_version_info();
}

std::vector<HwAccelType> getAvailableHwAccels() {
    HwAccelManager mgr;
    return mgr.getAvailable();
}

std::vector<VideoCodec> getSupportedVideoCodecs(const std::string& /*containerFormat*/) {
    // LGPL構成で利用可能な動画コーデックを返す
    return {
        VideoCodec::H264,
        VideoCodec::HEVC,
        VideoCodec::ProRes,
        VideoCodec::VP8,
        VideoCodec::VP9,
        VideoCodec::AV1,
        VideoCodec::MPEG2Video,
        VideoCodec::MPEG4,
        VideoCodec::WMV3,
        VideoCodec::VC1,
        VideoCodec::MJPEG,
    };
}

std::vector<AudioCodec> getSupportedAudioCodecs(const std::string& /*containerFormat*/) {
    return {
        AudioCodec::PCM_S16LE,
        AudioCodec::PCM_S24LE,
        AudioCodec::PCM_S32LE,
        AudioCodec::PCM_F32LE,
        AudioCodec::PCM_F64LE,
        AudioCodec::AAC,
        AudioCodec::MP3,
        AudioCodec::Opus,
        AudioCodec::FLAC,
        AudioCodec::Vorbis,
        AudioCodec::ALAC,
    };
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
