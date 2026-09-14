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
#include "pbVideoEngine/WSOLAProcessor.h"
#include "pbVideoEngine/FilterGraph.h"
#include "pbVideoEngine/TimelineController.h"
#include "pbVideoEngine/SeekPlanner.h"
#include "pbVideoEngine/FrameCache.h"
#include "pbVideoEngine/HwAccelManager.h"
#include "pbVideoEngine/Timeline.h"
#include "pbVideoEngine/Compositor.h"
#include "pbVideoEngine/KeyframeEngine.h"
#include "pbVideoEngine/EditCommand.h"
#include "pbVideoEngine/XmlEdlExporter.h"
#include "pbVideoEngine/LatencyCompensator.h"
#include "pbVideoEngine/PlaybackController.h"
#include "pbVideoEngine/AsyncAudioPeak.h"
#include "pbVideoEngine/BackgroundExporter.h"
#include "providers/ProviderFactory.h"

#include <iostream>
#include <sstream>
#include <mutex>
#include <thread>
#include <atomic>
#include <cstring>
#include <cmath>
#include <map>
#include <algorithm>
#include <cctype>

namespace pbve {

// ============================================================
// 色空間変換ヘルパー関数（ファイルスコープ・無名）
// decodeNextFrame() から呼ばれるため、Impl より前に定義する
// ============================================================

/// HLG (Hybrid Log-Gamma) → リニア光量 (0..1 正規化)
/// ARIB STD-B67 の伝達関数に基づく
static float hlgToLinear(float e) {
    const float a = 0.17883277f;  // HLG 係数 a
    const float b = 0.28466892f;  // HLG 係数 b
    const float c = 0.55991073f;  // HLG 係数 c
    if (e < 0.5f) {
        // 下側は二乗特性
        return (e * e) / 3.0f;
    }
    // 上側は指数特性
    return (std::exp((e - c) / a) + b) / 12.0f;
}

/// PQ (ST 2084 / HDR10) → リニア輝度 (nits)
/// SMPTE ST 2084 の逆伝達関数に基づく
static float pqToNits(float e) {
    const float m1 = 2610.0f / 16384.0f;   // PQ 係数 m1
    const float m2 = 2523.0f / 32.0f;      // PQ 係数 m2
    const float c1 = 107.0f  / 128.0f;     // PQ 係数 c1
    const float c2 = 2413.0f / 128.0f;     // PQ 係数 c2
    const float c3 = 2392.0f / 128.0f;     // PQ 係数 c3
    float ep  = std::pow(std::max(e, 0.0f), 1.0f / m2);
    float num = std::max(ep - c1, 0.0f);
    float den = c2 - c3 * ep;
    if (den <= 0.0f) return 0.0f;
    // 最大輝度 10000 nits を乗じてnitsに変換
    return std::pow(num / den, 1.0f / m1) * 10000.0f;
}

/// Reinhard トーンマッピング: nits → 0..1 SDR 正規化
/// シンプルで汎用的な輝度圧縮アルゴリズム
static float reinhardToneMap(float nits, float maxNits) {
    if (maxNits <= 0.0f) return 0.0f;
    float l = nits / maxNits;
    return l / (1.0f + l);
}

/// sRGB 線形 → ガンマ符号化 (IEC 61966-2-1)
static float linearToSrgb(float linear) {
    if (linear <= 0.0031308f) {
        return 12.92f * linear;
    }
    return 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

/**
 * @brief RGBAバッファにソフトウェアトーンマッピングを適用する（インプレース変換）
 *
 * HDR信号（PQ/HLG）のRGBAフレームに対してReinhardトーンマッピングを適用し、
 * SDR出力に変換する。NV12等のYUV系フォーマットは対象外。
 *
 * @param rgba   RGBAデータ（インプレース変換）
 * @param width  フレーム幅
 * @param height フレーム高さ
 * @param tc     伝達特性（PQ / HLG を判定するために使用）
 * @param params トーンマッピングパラメータ
 */
static void applyToneMappingToRGBA(uint8_t* rgba, int width, int height,
                                    TransferCharacteristics tc,
                                    const ToneMappingParams& params)
{
    const int numPixels = width * height;
    const float maxNits = params.hdrMaxContentLight;

    for (int i = 0; i < numPixels; ++i) {
        // 8bit を 0..1 に正規化する
        float r = rgba[i * 4 + 0] / 255.0f;
        float g = rgba[i * 4 + 1] / 255.0f;
        float b = rgba[i * 4 + 2] / 255.0f;

        float rMapped = r, gMapped = g, bMapped = b;

        if (tc == TransferCharacteristics::ARIB_STD_B67) {
            // HLG: 信号値 → リニア光量 → 輝度スケール → sRGB
            float rLin = hlgToLinear(r) * 1000.0f;  // HLG は 1000 nits 基準
            float gLin = hlgToLinear(g) * 1000.0f;
            float bLin = hlgToLinear(b) * 1000.0f;
            rMapped = linearToSrgb(std::min(reinhardToneMap(rLin, maxNits), 1.0f));
            gMapped = linearToSrgb(std::min(reinhardToneMap(gLin, maxNits), 1.0f));
            bMapped = linearToSrgb(std::min(reinhardToneMap(bLin, maxNits), 1.0f));
        } else if (tc == TransferCharacteristics::SMPTE2084) {
            // PQ (ST 2084): 信号値 → nits → Reinhard → sRGB
            float rNits = pqToNits(r);
            float gNits = pqToNits(g);
            float bNits = pqToNits(b);
            rMapped = linearToSrgb(std::min(reinhardToneMap(rNits, maxNits), 1.0f));
            gMapped = linearToSrgb(std::min(reinhardToneMap(gNits, maxNits), 1.0f));
            bMapped = linearToSrgb(std::min(reinhardToneMap(bNits, maxNits), 1.0f));
        }
        // 上記以外の伝達特性は変換をスキップ（既にSDR想定）

        // 0..255 にクランプして書き戻す
        rgba[i * 4 + 0] = static_cast<uint8_t>(std::clamp(rMapped * 255.0f, 0.0f, 255.0f));
        rgba[i * 4 + 1] = static_cast<uint8_t>(std::clamp(gMapped * 255.0f, 0.0f, 255.0f));
        rgba[i * 4 + 2] = static_cast<uint8_t>(std::clamp(bMapped * 255.0f, 0.0f, 255.0f));
        // アルファチャンネルは変更しない
    }
}

// ============================================================
// Impl（PImplパターン）
// ============================================================

struct pbVideoEngine::Impl {
    // 内部コンポーネント（コア）
    std::unique_ptr<Demuxer>            demuxer;
    std::unique_ptr<VideoDecoder>       videoDecoder;
    std::unique_ptr<AudioDecoder>       audioDecoder;
    std::unique_ptr<AudioProcessor>     audioProcessor;
    std::unique_ptr<FilterGraph>        filterGraph;
    std::unique_ptr<TimelineController> timeline;
    std::unique_ptr<FrameCache>         frameCache;
    std::unique_ptr<HwAccelManager>     hwAccelMgr;

    // フェーズ2: 編集エンジンコンポーネント
    std::unique_ptr<EditTimeline>       editTimeline;
    std::unique_ptr<CompositorEngine>   compositor;
    std::unique_ptr<KeyframeEngine>     keyframeEngine;
    std::unique_ptr<EditHistory>        editHistory;
    std::unique_ptr<XmlEdlExporter>     xmlEdlExporter;

    // Round2: 拡張コンポーネント
    std::unique_ptr<LatencyCompensator>      latencyCompensator;
    std::unique_ptr<PlaybackController>      playbackController;
    std::unique_ptr<AsyncAudioPeakAnalyzer>  asyncPeakAnalyzer;
    std::unique_ptr<BackgroundExporter>      backgroundExporter;
    std::string currentFilePath;  ///< 現在開いているファイルパス（非同期解析に使用）

    // 状態
    bool isOpen = false;
    PbveError lastError = PbveError::None;
    std::string lastErrorMsg;
    std::string lastVideoEncoderName;  ///< 最後に使用したビデオエンコーダ名（HW/SW判別用）

    // 設定
    LogCallback logCallback;
    std::vector<HwAccelType> hwPriority;
    int frameCacheSize = 30;
    BackendPolicy backendPolicy = BackendPolicy::Auto;
    bool cfrEnabled = false;
    TimeBase cfrTargetFps = {30, 1};
    double slowRatio = 1.0;
    std::vector<pbVideoEngine::TitleOverlay> overlays;

    // 色空間変換設定
    ColorSpaceConversion colorSpaceMode{ColorSpaceConversion::Auto};  ///< 色空間変換モード
    ToneMappingParams    toneMappingParams{};                          ///< トーンマッピングパラメータ

    // プレビュー品質設定（高負荷時の解像度スケール）
    PreviewQuality previewQuality{PreviewQuality::Full};  ///< 現在のプレビュー品質モード
    float          previewScale{1.0f};                    ///< プレビュー解像度スケール (0.125〜1.0)
    int            compositorFrameInterval{1};             ///< 合成間引き間隔（1〜8）

    // フェーズ1: DAW設定
    int64_t videoOffsetSamples = 0;  ///< 映像オフセット（サンプル数）
    bool useProxyMedia = false;      ///< プロキシメディアモード
    std::map<std::string, std::string> proxyMap;  ///< 元ファイル→プロキシのマップ
    double lateFrameDropThreshold{0.200};  ///< 遅延フレーム破棄閾値（デフォルト: 200ms）

    // マルチスレッド
    mutable std::recursive_mutex mutex;
    int activeAudioStreamIndex = -1;  ///< アクティブ音声ストリームインデックス（-1=デフォルト）

    // マルチトラックミキサー設定
    std::map<int, AudioTrackMixSettings> audioTrackMixMap;  ///< トラックインデックス → ミックス設定
    float masterVolume{1.0f};                               ///< マスターボリューム (0.0〜4.0)

    // ログ出力（logMutex は pbve::mutex とは独立した専用ミューテックス）
    mutable std::mutex logMutex;    ///< logCallback 専用ミューテックス（pbve::mutex とは独立）
    std::vector<std::pair<LogLevel, std::string>> pendingLogs; ///< logMutex で保護

    /// pbve::mutex 保持中から呼ぶ（メッセージをキューに積むだけ）
    void log(LogLevel level, const std::string& msg) {
        std::lock_guard<std::mutex> lk(logMutex);
        pendingLogs.emplace_back(level, msg);
    }

    /// pbve::mutex を保持しない状態で呼ぶ（キューを排出してコールバックを呼ぶ）
    void flushLogs() {
        std::vector<std::pair<LogLevel, std::string>> toFlush;
        LogCallback cb;
        {
            std::lock_guard<std::mutex> lk(logMutex);
            if (pendingLogs.empty()) return;
            toFlush.swap(pendingLogs);
            cb = logCallback;
        }
        if (cb) {
            for (const auto& [level, msg] : toFlush) {
                cb(level, msg);
            }
        }
    }

    void setError(PbveError err, const std::string& msg) {
        lastError = err;
        lastErrorMsg = msg;
        log(LogLevel::Error, msg);
    }

};

// ============================================================
// PbveGuard - pbve::mutex スコープ保持 + ログ排出 RAII ヘルパー
//
// pbve::mutex をスコープで保持し、解放時に pendingLogs を排出する。
// std::lock_guard の代わりに使うことで、ロック解放後に logCallback を安全に呼べる。
// Impl の定義が完了した後にここで定義するため、Impl* を安全に参照できる。
// pbVideoEngine メンバー関数の実装と同じ翻訳単位にあるため、
// Impl の完全型が可視でアクセス可能。
// ============================================================

namespace {

/// pbve::mutex をスコープで保持し、解放時に pendingLogs を排出する RAII ヘルパー。
/// std::lock_guard の代わりに使うことで、ロック解放後に logCallback を安全に呼べる。
/// Impl の完全型がこのファイルで可視なので、Impl::PbveGuard として定義してメンバー経由で使う。
struct PbveGuard {
    std::unique_lock<std::recursive_mutex> lock;
    std::function<void()>                  flushFn;

    PbveGuard(std::recursive_mutex& mtx, std::function<void()> fn)
        : lock(mtx), flushFn(std::move(fn)) {}

    ~PbveGuard() {
        if (lock.owns_lock()) lock.unlock();
        if (flushFn) flushFn();  // pbve::mutex を保持しない状態でコールバックを呼ぶ
    }
};

} // anonymous namespace

// ============================================================
// pbVideoEngine 実装
// ============================================================

pbVideoEngine::pbVideoEngine()
    : m_impl(std::make_unique<Impl>())
{
    // コアコンポーネント初期化
    m_impl->demuxer         = std::make_unique<Demuxer>();
    m_impl->hwAccelMgr      = std::make_unique<HwAccelManager>();
    m_impl->frameCache      = std::make_unique<FrameCache>(30);
    m_impl->timeline        = std::make_unique<TimelineController>();

    // フェーズ2: 編集エンジンコンポーネント初期化
    m_impl->editTimeline    = std::make_unique<EditTimeline>();
    m_impl->compositor      = std::make_unique<CompositorEngine>();
    m_impl->keyframeEngine  = std::make_unique<KeyframeEngine>();
    m_impl->editHistory     = std::make_unique<EditHistory>();
    m_impl->xmlEdlExporter  = std::make_unique<XmlEdlExporter>();

    // Round2: 拡張コンポーネント初期化
    m_impl->latencyCompensator = std::make_unique<LatencyCompensator>();
    m_impl->playbackController = std::make_unique<PlaybackController>();
    m_impl->asyncPeakAnalyzer  = std::make_unique<AsyncAudioPeakAnalyzer>();
    m_impl->backgroundExporter = std::make_unique<BackgroundExporter>();

    setProviderBackendPolicy(m_impl->backendPolicy);
}

pbVideoEngine::~pbVideoEngine() {
    close();
}

pbVideoEngine::pbVideoEngine(pbVideoEngine&&) noexcept = default;
pbVideoEngine& pbVideoEngine::operator=(pbVideoEngine&&) noexcept = default;

void pbVideoEngine::setLogCallback(LogCallback cb) {
    std::lock_guard<std::mutex> lk(m_impl->logMutex);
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

void pbVideoEngine::invalidateFrameCache() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->frameCache) {
        m_impl->frameCache->clear();
    }
}

double pbVideoEngine::getFrameCacheHitRate() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->frameCache) {
        return m_impl->frameCache->getHitRate();
    }
    return 0.0;
}

void pbVideoEngine::setBackendPolicy(BackendPolicy policy) {
    // FfmpegOnly (値=2) は deprecated のため整数値キャストで比較し警告を回避する
    if (static_cast<int>(policy) == 2) { // 2 = BackendPolicy::FfmpegOnly (deprecated)
        // FfmpegOnly は現バージョンでサポートされていない。
        // setError を呼ぶが、バックエンドは変更しない（Auto のまま維持）。
        m_impl->setError(PbveError::NotSupported,
            "BackendPolicy::FfmpegOnly は現バージョンでサポートされていません。"
            "Auto または NativeOnly を使用してください。ポリシーは変更されません。");
        m_impl->flushLogs();
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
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
    std::cerr << "[PBVE] open() mutex ロック前" << std::endl;
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });
    std::cerr << "[PBVE] open() mutex ロック取得" << std::endl;

    if (m_impl->isOpen) {
        close();
    }

    // プロキシメディアモード: 登録済みプロキシがあれば差し替え
    std::string effectivePath = path;
    if (m_impl->useProxyMedia && !m_impl->proxyMap.empty()) {
        auto it = m_impl->proxyMap.find(path);
        if (it != m_impl->proxyMap.end()) {
            effectivePath = it->second;
            m_impl->log(LogLevel::Info, "ProxyMedia: using proxy " + effectivePath);
        }
    }

    m_impl->currentFilePath = path;
    m_impl->log(LogLevel::Info, "Opening: " + effectivePath);

    // 1. デマルチプレクス開始
    std::cerr << "[PBVE] demuxer->open() 前" << std::endl;
    if (!m_impl->demuxer->open(effectivePath)) {
        m_impl->setError(m_impl->demuxer->getLastError(), "Demuxer open failed: " + effectivePath);
        return false;
    }
    std::cerr << "[PBVE] demuxer->open() 後" << std::endl;

    auto info = m_impl->demuxer->getStreamInfo();
    m_impl->timeline->init(info);
    std::cerr << "[PBVE] timeline->init() 後 hasVideo=" << info.hasVideo() << " hasAudio=" << info.hasAudio() << std::endl;

    // 2. HWアクセル初期化（優先順に試行）
    auto& hwMgr = *m_impl->hwAccelMgr;
    auto priorities = m_impl->hwPriority.empty()
                      ? hwMgr.getAvailable()
                      : m_impl->hwPriority;
    // HW 優先・SW 自動フォールバック: 優先リストに None が無ければ末尾に追加する。
    // これにより、HW デコーダが見つからない / GPU がそのコーデックを HW デコード
    // できない環境では、エラーにせず SW デコードへ自動的にフォールバックする。
    {
        bool hasNone = false;
        for (auto t : priorities) {
            if (t == HwAccelType::None) { hasNone = true; break; }
        }
        if (!hasNone) priorities.push_back(HwAccelType::None);
    }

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
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });

    if (!m_impl->isOpen) return;

    // 再生中なら停止する
    if (m_impl->playbackController) { m_impl->playbackController->stop(); }
    // バックグラウンドエクスポート中なら停止する
    if (m_impl->backgroundExporter) { m_impl->backgroundExporter->cancel(); }
    // プリフェッチスレッド停止
    if (m_impl->frameCache) { m_impl->frameCache->stopPrefetchThread(); }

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
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return {};
    return m_impl->demuxer->getStreamInfo();
}

HwAccelType pbVideoEngine::getActiveHwAccel() const {
    if (m_impl->videoDecoder) {
        return m_impl->videoDecoder->getActiveHwAccel();
    }
    return HwAccelType::None;
}

std::string pbVideoEngine::getLastVideoEncoderName() const {
    return m_impl->lastVideoEncoderName;
}

// ============================================================
// decodeNextFrame
// ============================================================

VideoFrame pbVideoEngine::decodeNextFrame() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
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
                // 色空間変換: RGBA フォーマットのみソフトウェアトーンマッピングを適用する
                // NV12等のYUV系フォーマットは色空間情報タグ付与のみで変換はスキップ
                const ColorSpaceConversion csMode = m_impl->colorSpaceMode;
                if (csMode != ColorSpaceConversion::None
                    && frame.format == PixelFormat::RGBA
                    && !frame.data.empty() && frame.data[0] != nullptr)
                {
                    // Auto モードの場合はソースが HDR の時だけ変換する
                    bool doConvert = false;
                    TransferCharacteristics tc = TransferCharacteristics::Unspecified;
                    if (m_impl->demuxer) {
                        const auto& sInfo = m_impl->demuxer->getStreamInfo();
                        if (!sInfo.videoStreams.empty()) {
                            tc = sInfo.videoStreams[0].transferCharacteristics;
                            const bool srcIsHdr = sInfo.videoStreams[0].isHDR;
                            if (csMode == ColorSpaceConversion::Auto) {
                                doConvert = srcIsHdr;
                            } else {
                                doConvert = true;
                                // モード別に伝達特性を上書きする
                                if (csMode == ColorSpaceConversion::HLG_to_SDR) {
                                    tc = TransferCharacteristics::ARIB_STD_B67;
                                } else if (csMode == ColorSpaceConversion::PQ_to_SDR) {
                                    tc = TransferCharacteristics::SMPTE2084;
                                }
                                // HDRtoSDR_Rec709 / BT2020_to_BT709 はソースのtcをそのまま使う
                            }
                        }
                    }
                    if (doConvert) {
                        applyToneMappingToRGBA(
                            frame.data[0], frame.width, frame.height,
                            tc, m_impl->toneMappingParams);
                    }
                }

                // プレビュースケール適用（RGBA フレームのみ最近傍サンプリングでリサイズ）
                // previewScale == 1.0f の場合はスキップ（パフォーマンス最優先）
                if (m_impl->previewScale < 1.0f
                    && frame.format == PixelFormat::RGBA
                    && !frame.data.empty() && frame.data[0] != nullptr)
                {
                    const int srcW = frame.width;
                    const int srcH = frame.height;
                    const int dstW = std::max(2, static_cast<int>(srcW * m_impl->previewScale));
                    const int dstH = std::max(2, static_cast<int>(srcH * m_impl->previewScale));

                    // リサイズ済みピクセルデータを新しい vector に格納する
                    // hwFrameRef で lifetime を管理し、data[0] をそのポインタに更新する
                    auto resizedBuf = std::make_shared<std::vector<uint8_t>>(
                        static_cast<size_t>(dstW * dstH * 4));
                    const uint8_t* src = frame.data[0];
                    uint8_t*       dst = resizedBuf->data();

                    // 最近傍サンプリングによる縮小（シンプル・低レイテンシ優先）
                    for (int y = 0; y < dstH; ++y) {
                        const int sy = y * srcH / dstH;
                        for (int x = 0; x < dstW; ++x) {
                            const int sx = x * srcW / dstW;
                            const int si = (sy * srcW + sx) * 4;
                            const int di = (y * dstW + x) * 4;
                            dst[di + 0] = src[si + 0];
                            dst[di + 1] = src[si + 1];
                            dst[di + 2] = src[si + 2];
                            dst[di + 3] = src[si + 3];
                        }
                    }

                    // hwFrameRef でリサイズバッファの所有権を保持し、
                    // data[0] をその先頭ポインタに差し替える
                    frame.hwFrameRef = resizedBuf;
                    frame.data.resize(1);
                    frame.data[0] = dst;
                    frame.linesize.resize(1);
                    frame.linesize[0] = dstW * 4;
                    frame.width  = dstW;
                    frame.height = dstH;
                }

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
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });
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
// seekToPtsAccurate - 正確フレームシーク（編集用途向け）
// ============================================================

// SeekOptions 付き内部実装（新実装）
VideoFrame pbVideoEngine::seekToPtsAccurate(int64_t pts, const SeekOptions& options) {
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });
    if (!m_impl->isOpen) return {};

    auto info = m_impl->demuxer->getStreamInfo();
    if (info.videoStreams.empty()) return {};
    const auto& vInfo = info.videoStreams[0];
    const int videoIdx = info.defaultVideoStreamIndex;
    if (videoIdx < 0) return {};

    int64_t frameDurationPts = 0;
    if (vInfo.frameRate.num > 0 && vInfo.frameRate.den > 0) {
        frameDurationPts = secondsToPts(
            static_cast<double>(vInfo.frameRate.den) / vInfo.frameRate.num,
            vInfo.timeBase);
    }
    const int64_t tolerance = frameDurationPts > 0 ? frameDurationPts : 1;

    const int64_t keyframePts = m_impl->timeline->resolveSeekKeyframePts(pts);
    const auto seekPlan = planVideoSeek(pts, keyframePts, frameDurationPts);

    m_impl->log(LogLevel::Debug,
        "AccurateSeek to PTS: " + std::to_string(pts)
        + " (keyframe PTS: " + std::to_string(keyframePts) + ")");

    if (!m_impl->demuxer->seekToPts(videoIdx, seekPlan.demuxSeekPts)) {
        m_impl->setError(PbveError::SeekFailed,
            "AccurateSeek: demuxer seek failed at PTS=" + std::to_string(pts));
        return {};
    }

    m_impl->videoDecoder->flush();
    if (m_impl->audioDecoder) m_impl->audioDecoder->flush();
    m_impl->frameCache->evictBefore(pts);
    m_impl->timeline->onSeek(pts);

    VideoFrame lastFrame;

    // options から maxScanPts を計算（SeekOptions.maxDecodeSeconds を使用）
    const double maxSec = (options.maxDecodeSeconds > 0.0) ? options.maxDecodeSeconds : 2.0;
    const int64_t maxScanPts = pts + secondsToPts(maxSec, vInfo.timeBase);

    // options.maxDecodeFrames のカウンタ
    int decodedFrames = 0;

    while (true) {
        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) {
            // EOS: デコーダは先読みのため末尾の複数フレームを内部に抱えている。
            // 1 枚だけ取り出して諦めると、末尾付近へのシークで手前のフレームが返るので、
            // 目標に届くかデコーダが空になるまで取り出し続ける。
            while (true) {
                auto drainFrame = m_impl->videoDecoder->drain();
                if (!drainFrame.isValid()) break;
                m_impl->frameCache->put(drainFrame);
                if (drainFrame.pts >= pts - tolerance) {
                    if (options.requireExactMatch
                        && std::abs(drainFrame.pts - pts) > tolerance) {
                        return {}; // 不一致: 無効フレームを返す
                    }
                    return drainFrame;
                }
                lastFrame = drainFrame;
            }
            if (options.requireExactMatch) return {}; // EOS で一致なし
            return lastFrame;
        }

        if (pkt.streamIndex == videoIdx) {
            auto frame = m_impl->videoDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                m_impl->frameCache->put(frame);
                ++decodedFrames;

                if (frame.pts >= pts - tolerance) {
                    if (options.requireExactMatch
                        && std::abs(frame.pts - pts) > tolerance) {
                        return {}; // 不一致: 無効フレームを返す
                    }
                    return frame;
                }

                lastFrame = frame;

                // maxDecodeFrames チェック
                if (options.maxDecodeFrames > 0
                    && decodedFrames >= options.maxDecodeFrames) {
                    m_impl->log(LogLevel::Warning,
                        "AccurateSeek: maxDecodeFrames reached, returning best frame");
                    if (options.requireExactMatch) return {};
                    return lastFrame;
                }

                // maxScanPts チェック
                if (frame.pts > maxScanPts) {
                    m_impl->log(LogLevel::Warning,
                        "AccurateSeek: scan exceeded max PTS, returning best frame");
                    if (options.requireExactMatch) return {};
                    return lastFrame;
                }
            }
        } else if (pkt.streamIndex == info.defaultAudioStreamIndex) {
            // 音声パケットも処理してマスタークロックを更新する
            if (m_impl->audioDecoder) {
                auto aFrame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
                if (aFrame.isValid() && m_impl->audioProcessor) {
                    m_impl->timeline->updateMasterClock(aFrame.presentationTimeSec());
                }
            }
        }
    }
}

// 後方互換ラッパー（既存のオプションなし版）
VideoFrame pbVideoEngine::seekToPtsAccurate(int64_t pts) {
    return seekToPtsAccurate(pts, SeekOptions{});
}

// 秒版（SeekOptions あり）
VideoFrame pbVideoEngine::seekToSecondsAccurate(double seconds, const SeekOptions& options) {
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return {};
    int64_t pts = secondsToPts(seconds, info.videoStreams[0].timeBase);
    return seekToPtsAccurate(pts, options);
}

// 秒版（後方互換ラッパー）
VideoFrame pbVideoEngine::seekToSecondsAccurate(double seconds) {
    return seekToSecondsAccurate(seconds, SeekOptions{});
}

// ============================================================
// プレビュー品質・高負荷対策 API 実装
// ============================================================

void pbVideoEngine::setPreviewQuality(PreviewQuality quality) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->previewQuality = quality;
    // PreviewQuality → previewScale に変換
    switch (quality) {
        case PreviewQuality::Full:      m_impl->previewScale = 1.0f;    break;
        case PreviewQuality::Half:      m_impl->previewScale = 0.5f;    break;
        case PreviewQuality::Quarter:   m_impl->previewScale = 0.25f;   break;
        case PreviewQuality::Thumbnail: m_impl->previewScale = 0.125f;  break;
    }
}

PreviewQuality pbVideoEngine::getPreviewQuality() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->previewQuality;
}

void pbVideoEngine::setPreviewScale(float scale) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    // 0.125〜1.0 の範囲にクランプ
    m_impl->previewScale = std::clamp(scale, 0.125f, 1.0f);
    // スケール値から最近傍の PreviewQuality に変換
    if (m_impl->previewScale >= 1.0f)
        m_impl->previewQuality = PreviewQuality::Full;
    else if (m_impl->previewScale >= 0.5f)
        m_impl->previewQuality = PreviewQuality::Half;
    else if (m_impl->previewScale >= 0.25f)
        m_impl->previewQuality = PreviewQuality::Quarter;
    else
        m_impl->previewQuality = PreviewQuality::Thumbnail;
}

float pbVideoEngine::getPreviewScale() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->previewScale;
}

void pbVideoEngine::setCompositorFrameInterval(int interval) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    // 1〜8 の範囲にクランプ
    m_impl->compositorFrameInterval = std::clamp(interval, 1, 8);
}

int pbVideoEngine::getCompositorFrameInterval() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->compositorFrameInterval;
}

// ============================================================
// 色空間変換 API 実装
// ============================================================

void pbVideoEngine::setColorSpaceConversion(ColorSpaceConversion mode,
                                             const ToneMappingParams& params) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->colorSpaceMode = mode;
    m_impl->toneMappingParams = params;
}

ColorSpaceConversion pbVideoEngine::getColorSpaceConversion() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->colorSpaceMode;
}

bool pbVideoEngine::isSourceHDR() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->demuxer) return false;
    const auto& streams = m_impl->demuxer->getStreamInfo();
    for (const auto& s : streams.videoStreams) {
        return s.isHDR;
    }
    return false;
}

std::pair<ColorPrimaries, TransferCharacteristics> pbVideoEngine::getSourceColorInfo() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->demuxer) {
        return {ColorPrimaries::Unspecified, TransferCharacteristics::Unspecified};
    }
    const auto& streams = m_impl->demuxer->getStreamInfo();
    for (const auto& s : streams.videoStreams) {
        return {s.colorPrimaries, s.transferCharacteristics};
    }
    return {ColorPrimaries::Unspecified, TransferCharacteristics::Unspecified};
}

PixelFormat pbVideoEngine::getSourcePixelFormat() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    // open() 前は None を返す
    if (!m_impl->demuxer) return PixelFormat::None;
    const auto& streams = m_impl->demuxer->getStreamInfo();
    // 最初の動画ストリームのピクセルフォーマットを返す
    if (!streams.videoStreams.empty()) {
        return streams.videoStreams[0].pixelFormat;
    }
    return PixelFormat::None;
}

bool pbVideoEngine::isSource10bit() const {
    // recursive_mutex を使用しているので getSourcePixelFormat() を安全に呼べる
    const PixelFormat fmt = getSourcePixelFormat();
    // P010LE は P010 の別名なので一致で判定できる
    return (fmt == PixelFormat::P010LE      // P010 / P010LE（10bit Semi-planar）
         || fmt == PixelFormat::YUV420P10LE // 10bit 平面 YUV 4:2:0
         || fmt == PixelFormat::YUV422P10LE // 10bit 平面 YUV 4:2:2
    );
}

// ============================================================
// decodeNextAudio
// ============================================================

AudioFrame pbVideoEngine::decodeNextAudio() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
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
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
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

    // --- キャンセル判定ヘルパ ---
    // profile.cancelRequested が非 null のときのみ有効（null なら従来どおり中断なし）。
    // atomic 読み取りのみなのでフレーム単位で呼んでも十分軽い。
    const auto cancelled = [&profile]() -> bool {
        return profile.cancelRequested != nullptr &&
               profile.cancelRequested->load(std::memory_order_relaxed);
    };
    // キャンセル時の共通中断処理: Muxer を finalize せずに抜ける。
    // Windows(IMFSinkWriter) は finalize 時に一括書き出しのため出力ファイルは
    // 生成されない。他経路では部分ファイルが残り得るが、その削除は呼び出し側の責務
    //（getLastError()==ExportCancelled で判別できる）。エンコーダ/Muxer は
    // unique_ptr のデストラクタで安全に解放される。
    const auto abortCancelled = [&]() -> bool {
        m_impl->setError(PbveError::ExportCancelled,
                         "Export cancelled: " + profile.outputPath);
        return false;
    };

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

        // width/height が 0 の場合はソース動画のストリーム情報から自動取得
        VideoEncodeSettings videoSettings = profile.video;
        if (!info.videoStreams.empty()) {
            const auto& vsi = info.videoStreams[0];
            if (videoSettings.width  <= 0) videoSettings.width  = vsi.width;
            if (videoSettings.height <= 0) videoSettings.height = vsi.height;

            // フレームレートの決定:
            //   ソースのフレームレートが有効なら、それを既定として使う（再エンコードは
            //   ソースと同じレートが基本）。プロファイル側のフレームレートは「明示的に
            //   ソースより意味のある値」が来た場合のみ尊重する。
            //   呼び出し側の既定値が {1,1}（= 1fps プレースホルダ）のまま渡ってくると、
            //   各フレームの duration が 1 秒になり総尺と fps が壊れるため、
            //   未指定・プレースホルダ・ソース以下のときはソースのレートで上書きする。
            const bool srcRateValid =
                (vsi.frameRate.num > 0 && vsi.frameRate.den > 0);
            const bool profileRateMeaningful =
                (videoSettings.frameRate.num > 0 && videoSettings.frameRate.den > 0 &&
                 // 1fps 以下はプレースホルダ扱い（実用的な動画レートではない）
                 static_cast<long long>(videoSettings.frameRate.num) >
                     static_cast<long long>(videoSettings.frameRate.den));
            if (srcRateValid && !profileRateMeaningful) {
                videoSettings.frameRate = vsi.frameRate;
            } else if (!profileRateMeaningful) {
                // ソースも無効でプロファイルも無効なら 30fps を既定にする
                videoSettings.frameRate = TimeBase{30, 1};
            }
        }

        if (!vEncoder->init(videoSettings, m_impl->hwAccelMgr.get())) {
            m_impl->setError(PbveError::EncodeFailed, "Video encoder init failed");
            return false;
        }
        m_impl->lastVideoEncoderName = vEncoder->getEncoderName();
        m_impl->log(LogLevel::Info, "Video encoder: " + vEncoder->getEncoderName());
    }

    // 外部音声バッファが設定されているか（シーケンスのオーディオをミックスするモード）
    const bool useExternalAudio = !profile.externalAudioData.empty()
                                  && profile.externalAudioChannels > 0
                                  && !profile.externalAudioData[0].empty();

    // --- 音声エンコーダ（失敗は非致命的: audio なしで続行）---
    std::unique_ptr<AudioEncoder> aEncoder;
    if ((info.hasAudio() || useExternalAudio) && !profile.copyAudioStream) {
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

    // 外部音声バッファ使用時: ビデオループ開始前に音声 input を Muxer に事前登録する
    // （AVFoundation では startWriting 後に input を追加できないため必須）
    if (useExternalAudio && aEncoder) {
        const int sr  = profile.externalAudioSampleRate > 0
                        ? profile.externalAudioSampleRate : profile.audio.sampleRate;
        const int ch  = profile.externalAudioChannels;
        const int bps = profile.audio.bitrate > 0 ? profile.audio.bitrate : 128000;
        muxer->preallocateAudioTrack(sr, ch, profile.audio.codec, bps);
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

    // --- 外部音声インターリーブ書き込み用の状態 ---
    // AVFoundation では音声とビデオを交互（インターリーブ）で書き込む必要がある。
    // 「ビデオを全部書いてから音声を書く」順序では videoInput のバッファが詰まる。
    const int    extNumCh     = (useExternalAudio && aEncoder) ? profile.externalAudioChannels : 0;
    const int    extSR        = (useExternalAudio && aEncoder && profile.externalAudioSampleRate > 0)
                                ? profile.externalAudioSampleRate : 48000;
    const int    extTotalSamps = (useExternalAudio && aEncoder && !profile.externalAudioData.empty())
                                ? static_cast<int>(profile.externalAudioData[0].size()) : 0;
    const double extStartSec  = ptsToSeconds(startPts, videoTb);
    int64_t      extAudioPts  = static_cast<int64_t>(extStartSec * extSR);
    int          extAudioWritePos = 0;
    const int    extChunkSize = 1024;
    const TimeBase extAudioTb = {1, extSR};

    // インターリーブ書き込みヘルパー：currentSec までの音声チャンクをまとめて書き込む
    // （キャンセル要求時はチャンク境界で即座に打ち切る。呼び出し元のループ先頭の
    //   チェックで exportRange 全体が中断される）
    auto writeExtAudioUpTo = [&](double currentSec) {
        if (!useExternalAudio || !aEncoder || extTotalSamps == 0) return;
        const int targetPos = static_cast<int>((currentSec - extStartSec) * extSR);
        while (extAudioWritePos < targetPos && extAudioWritePos < extTotalSamps
               && !cancelled()) {
            const int actual = std::min(extChunkSize, extTotalSamps - extAudioWritePos);
            std::vector<uint8_t> f32Buf(static_cast<size_t>(actual * extNumCh) * sizeof(float));
            auto* dst = reinterpret_cast<float*>(f32Buf.data());
            for (int i = 0; i < actual; ++i) {
                for (int ch = 0; ch < extNumCh; ++ch) {
                    float v = (ch < static_cast<int>(profile.externalAudioData.size()))
                              ? profile.externalAudioData[ch][extAudioWritePos + i] : 0.0f;
                    dst[i * extNumCh + ch] = std::max(-1.0f, std::min(1.0f, v));
                }
            }
            AudioFrame af;
            af.pts        = extAudioPts;
            af.timeBase   = extAudioTb;
            af.sampleRate = extSR;
            af.channels   = extNumCh;
            af.numSamples = actual;
            af.format     = SampleFormat::FLT;
            af.data.resize(1);
            af.data[0] = std::move(f32Buf);
            auto enc = aEncoder->encode(af);
            if (enc.isValid()) muxer->writePacket(enc);
            extAudioPts       += actual;
            extAudioWritePos  += actual;
        }
    };

    // --- デコード→エンコードループ ---
    bool videoDone = !info.hasVideo() || !vEncoder;
    // 外部音声バッファ使用時は元ビデオの音声ストリームをスキップする
    bool audioDone = !info.hasAudio() || !aEncoder || useExternalAudio;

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
        // キャンセル要求はパケット単位（≒フレーム単位）でチェックする。
        if (cancelled()) return abortCancelled();

        auto pkt = m_impl->demuxer->readNextPacket();
        if (!pkt.isValid()) {
            break;
        }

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
                // まずビデオを書き込む（videoInput登録・startWriting発動）
                auto encoded = vEncoder->encode(frame);
                if (encoded.isValid()) {
                    if (!muxer->writePacket(encoded)) {
                        m_impl->log(LogLevel::Warning,
                            "Muxer::writePacket failed for video PTS="
                            + std::to_string(encoded.pts));
                    }
                }
                // ビデオ書き込み後に対応する音声を書き込む（startWriting済みなのでOK）
                writeExtAudioUpTo(frame.presentationTimeSec());
                // 進捗更新
                const double processedSec =
                    frame.presentationTimeSec() - ptsToSeconds(startPts, videoTb);
                if (progressCb && totalSec > 0) {
                    progressCb(std::min(1.0, processedSec / totalSec));
                }
            }
        }

        // 音声処理（元ビデオの音声を使う場合。useExternalAudioのときはスキップ）
        if (pkt.streamIndex == audioIdx && !audioDone && aEncoder
            && m_impl->audioDecoder) {
            auto frame = m_impl->audioDecoder->sendPacketAndReceiveFrame(pkt);
            if (frame.isValid()) {
                // 音声PTSを動画タイムベースに換算（D-1/D-2 境界判定に使用）
                const int64_t framePtsInVideoTb =
                    (audioTb.num > 0 && audioTb.den > 0
                     && videoTb.num > 0 && videoTb.den > 0)
                    ? static_cast<int64_t>(static_cast<double>(frame.pts)
                      * audioTb.num / audioTb.den * videoTb.den / videoTb.num)
                    : frame.pts;

                // D-2: startPts より前の音声フレームはスキップ
                if (framePtsInVideoTb < startPts) {
                    // startPts より前の音声フレームを捨てる
                }
                // D-1: endPts を超えた音声フレームはdone扱いで早期終了
                else if (framePtsInVideoTb >= endPts) {
                    audioDone = true;
                }
                else {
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
    }

    // --- ビデオデコーダのドレイン ---
    // B フレーム再オーダリングのため、デコーダは表示順で未出力のフレームを
    // 内部に抱えていることがある。ループは「パケット pts >= endPts」で終了するが、
    // デコード順 != 表示順のため、終了時点でまだ endPts 手前の表示フレームが
    // デコーダ内に残っている。これらをドレインしてエンコードしないと末尾の映像が
    // 欠落する（例: 3秒指定なのに約2.2秒で切れる）。
    if (vEncoder && m_impl->videoDecoder) {
        while (true) {
            if (cancelled()) return abortCancelled(); // ドレイン中もフレーム単位で中断可
            auto frame = m_impl->videoDecoder->drain();
            if (!frame.isValid()) break;
            if (frame.pts > endPts) continue;  // 範囲外は捨てる
            auto encoded = vEncoder->encode(frame);
            if (encoded.isValid()) {
                muxer->writePacket(encoded);
            }
            writeExtAudioUpTo(frame.presentationTimeSec());
        }
    }

    // キャンセル済みなら完成処理（エンコーダドレイン/残り音声/finalize）へ進まない。
    if (cancelled()) return abortCancelled();

    // --- ビデオドレイン + markVideoAsFinished ---
    // ビデオのドレインを完了させてからmarkAsFinishedする（残り音声書き込み前）
    if (vEncoder) {
        while (true) {
            auto ep = vEncoder->drain();
            if (!ep.isValid()) break;
            muxer->writePacket(ep);
        }
        vEncoder.reset();
    }
    if (useExternalAudio) {
        muxer->markVideoAsFinished();  // AVFoundationにビデオ完了を通知してから残り音声を書き込む
    }

    // --- 残り外部音声の書き込み（ビデオ終端以降の音声、またはインターリーブで未書き込みの分）---
    // エクスポート範囲（endPts）を超える分は書かない。外部音声バッファが
    // ビデオより長い場合に音声だけ伸びて総尺が狂うのを防ぐ。
    if (useExternalAudio && aEncoder && extTotalSamps > 0 && extAudioWritePos < extTotalSamps) {
        const double extEndSec    = extStartSec + static_cast<double>(extTotalSamps) / extSR;
        const double rangeEndSec  = ptsToSeconds(endPts, videoTb);
        writeExtAudioUpTo(std::min(extEndSec, rangeEndSec));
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
    // 残り外部音声フラッシュ中（writeExtAudioUpTo 内）にキャンセルされた場合は
    // ここで捕捉し、finalize（=完成ファイル生成）へ進まず中断する。
    if (cancelled()) return abortCancelled();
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
            // NV12 → RGBA 変換（BT.601 Limited Range YUV → RGB）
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
        } else if (frame.format == PixelFormat::P010LE
                   && frame.data.size() >= 2
                   && frame.data[0] && frame.data[1]) {
            // P010LE → RGBA 変換（BT.709 Limited Range 10bit YUV Semi-planar → RGB）
            // P010LE は P010 の別名。macOS VideoToolbox / Windows Media Foundation の
            // 10bit HW デコード出力形式。上位10bit有効の uint16_t 配列（Little Endian）
            const int w = frame.width;
            const int h = frame.height;
            srcRGBA.resize(static_cast<size_t>(w) * h * 4);

            // バイトストライドを uint16_t 要素数に変換する（各要素は2バイト）
            const int yStride  = (frame.linesize.empty()    || frame.linesize[0] <= 0) ? w
                                  : frame.linesize[0] / 2;
            const int uvStride = (frame.linesize.size() < 2 || frame.linesize[1] <= 0) ? w
                                  : frame.linesize[1] / 2;

            const uint16_t* yPlane  = reinterpret_cast<const uint16_t*>(frame.data[0]);
            const uint16_t* uvPlane = reinterpret_cast<const uint16_t*>(frame.data[1]);

            for (int row = 0; row < h; ++row) {
                for (int col = 0; col < w; ++col) {
                    // P010LE 上位10bit取得（>> 6 で 16bit → 10bit に変換）
                    // BT.709 Limited Range Y: [64, 940]
                    const int Y10  = static_cast<int>(yPlane[row * yStride + col] >> 6);
                    const int y_val = Y10 - 64;   // Limited Range オフセット除去

                    // UV インターリーブ: 2x2 ブロック共有（U, V 交互配置）
                    const int uvRow = (row / 2) * uvStride;
                    const int uvCol = (col / 2) * 2;
                    const int Cb10 = static_cast<int>(uvPlane[uvRow + uvCol]     >> 6);
                    const int Cr10 = static_cast<int>(uvPlane[uvRow + uvCol + 1] >> 6);
                    // BT.709 Limited Range 中心除去（128 << 2 = 512）
                    const int cb_val = Cb10 - 512;
                    const int cr_val = Cr10 - 512;

                    // BT.709 YCbCr→RGB 変換（1024倍精度整数演算）
                    // 係数: 1192≈1.164*1024, 1836≈1.793*1024, 218≈0.213*1024
                    //       546≈0.533*1024, 2166≈2.112*1024
                    const int r_raw = 1192 * y_val              + 1836 * cr_val;
                    const int g_raw = 1192 * y_val -  218 * cb_val -  546 * cr_val;
                    const int b_raw = 1192 * y_val + 2166 * cb_val;

                    // >> 10 で 8bit 値に正規化（1024倍精度→8bit）
                    const int idx = (row * w + col) * 4;
                    srcRGBA[idx + 0] = static_cast<uint8_t>(std::clamp((r_raw + 512) >> 10, 0, 255));
                    srcRGBA[idx + 1] = static_cast<uint8_t>(std::clamp((g_raw + 512) >> 10, 0, 255));
                    srcRGBA[idx + 2] = static_cast<uint8_t>(std::clamp((b_raw + 512) >> 10, 0, 255));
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

    // P010LE / NV12: リサイズ不要パスでも変換が必要なフォーマット
    // Compositor の静的メソッドを利用してフォーマット変換する
    if ((frame.format == PixelFormat::NV12 || frame.format == PixelFormat::P010LE)
        && frame.data.size() >= 2 && frame.data[0] && frame.data[1]) {
        // Compositor の変換メソッドを再利用する（DRY原則）
        VideoFrame rgbaFrame = (frame.format == PixelFormat::NV12)
            ? CompositorEngine::nv12ToRgba(frame)
            : CompositorEngine::p010LeToRgba(frame);

        if (rgbaFrame.isValid() && !rgbaFrame.data.empty() && rgbaFrame.data[0]) {
            const size_t bytes = thumb.rgbaData.size();
            std::memcpy(thumb.rgbaData.data(), rgbaFrame.data[0], bytes);
            return thumb;
        }
    }

    m_impl->setError(PbveError::InvalidArgument,
        "Thumbnail conversion: unsupported pixel format for this frame");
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
// フレーム番号API
// ============================================================

int64_t pbVideoEngine::getTotalFrameCount() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return 0;
    auto info = m_impl->demuxer->getStreamInfo();
    if (info.videoStreams.empty()) return 0;
    const auto& vs = info.videoStreams[0];
    if (vs.frameRate.num <= 0 || vs.frameRate.den <= 0) return 0;
    return ptsToFrameNumber(vs.durationPts, vs.timeBase, vs.frameRate);
}

VideoFrame pbVideoEngine::decodeFrameAt(int64_t frameNumber) {
    // フレーム番号をPTSに変換してシーク（CFR前提）
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return {};
    const auto& vs = info.videoStreams[0];
    if (vs.frameRate.num <= 0 || vs.frameRate.den <= 0) return {};
    int64_t pts = frameNumberToPts(frameNumber, vs.timeBase, vs.frameRate);
    return seekToPts(pts);
}

// ============================================================
// タイムコードAPI (SMPTE)
// ============================================================

Timecode pbVideoEngine::ptsToTimecode(int64_t pts) const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return {};
    auto info = m_impl->demuxer->getStreamInfo();
    if (info.videoStreams.empty()) return {};
    const auto& vs = info.videoStreams[0];
    if (vs.frameRate.num <= 0 || vs.frameRate.den <= 0) return {};
    // Types.h の グローバル関数を呼ぶ（名前空間修飾で区別）
    return ::pbve::ptsToTimecode(pts, vs.timeBase, vs.frameRate);
}

VideoFrame pbVideoEngine::seekToTimecode(const Timecode& tc) {
    auto info = getStreamInfo();
    if (info.videoStreams.empty()) return {};
    const auto& vs = info.videoStreams[0];
    if (vs.frameRate.num <= 0 || vs.frameRate.den <= 0) return {};
    int64_t pts = timecodeToPts(tc, vs.timeBase, vs.frameRate);
    return seekToPts(pts);
}

// ============================================================
// マルチストリーム音声選択
// ============================================================

void pbVideoEngine::setActiveAudioStreamIndex(int streamIdx) {
    m_impl->activeAudioStreamIndex = streamIdx;
}

int pbVideoEngine::getActiveAudioStreamIndex() const {
    if (m_impl->activeAudioStreamIndex >= 0) {
        return m_impl->activeAudioStreamIndex;
    }
    if (!m_impl->isOpen) return -1;
    return m_impl->demuxer->getStreamInfo().defaultAudioStreamIndex;
}

// ============================================================
// 音声ピーク取得（DAW波形表示用）
// ============================================================

AudioPeakData pbVideoEngine::getAudioPeaks(double startSec, double endSec, int numBands) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen || !m_impl->audioDecoder) return {};

    auto info = m_impl->demuxer->getStreamInfo();
    if (info.audioStreams.empty()) return {};
    const auto& aInfo = info.audioStreams[0];

    if (endSec <= 0.0) endSec = aInfo.durationSec;
    if (numBands <= 0) numBands = 512;
    if (startSec >= endSec) return {};

    const double totalSec        = endSec - startSec;
    const double bandDurationSec = totalSec / numBands;

    AudioPeakData result;
    result.channels = aInfo.channels;
    result.numBands = numBands;
    result.startSec = startSec;
    result.endSec   = endSec;
    result.peak.assign(aInfo.channels, std::vector<float>(numBands, 0.0f));
    result.rms.assign(aInfo.channels, std::vector<float>(numBands, 0.0f));

    // RMS計算用サンプル数カウント
    std::vector<std::vector<int>> sampleCount(aInfo.channels, std::vector<int>(numBands, 0));

    // 音声シーク
    const TimeBase videoTb = info.videoStreams.empty() ? aInfo.timeBase : info.videoStreams[0].timeBase;
    seekAudioToPts(secondsToPts(startSec, videoTb));

    // デコードループ: 全範囲の音声フレームを処理
    while (true) {
        auto frame = decodeNextAudio();
        if (!frame.isValid()) break;

        const double frameSec = frame.presentationTimeSec();
        if (frameSec >= endSec) break;

        const int numSamples = frame.numSamples;
        const int channels   = std::min(frame.channels, aInfo.channels);
        const double sampleDt = (frame.sampleRate > 0) ? 1.0 / frame.sampleRate : 0.0;

        for (int s = 0; s < numSamples; ++s) {
            const double t = frameSec + s * sampleDt;
            if (t < startSec || t >= endSec) continue;

            int band = static_cast<int>((t - startSec) / bandDurationSec);
            if (band < 0) band = 0;
            if (band >= numBands) band = numBands - 1;

            for (int ch = 0; ch < channels; ++ch) {
                float sample = 0.0f;

                // サンプルフォーマット別に値を取得して-1.0〜1.0に正規化
                if (frame.format == SampleFormat::FLTP) {
                    if (ch < static_cast<int>(frame.data.size()) &&
                        frame.data[ch].size() >= static_cast<size_t>((s + 1) * sizeof(float))) {
                        sample = reinterpret_cast<const float*>(frame.data[ch].data())[s];
                    }
                } else if (frame.format == SampleFormat::FLT) {
                    if (!frame.data.empty() &&
                        frame.data[0].size() >= static_cast<size_t>((s * channels + ch + 1) * sizeof(float))) {
                        sample = reinterpret_cast<const float*>(frame.data[0].data())[s * channels + ch];
                    }
                } else if (frame.format == SampleFormat::S16P) {
                    if (ch < static_cast<int>(frame.data.size()) &&
                        frame.data[ch].size() >= static_cast<size_t>((s + 1) * sizeof(int16_t))) {
                        sample = reinterpret_cast<const int16_t*>(frame.data[ch].data())[s] / 32768.0f;
                    }
                } else if (frame.format == SampleFormat::S16) {
                    if (!frame.data.empty() &&
                        frame.data[0].size() >= static_cast<size_t>((s * channels + ch + 1) * sizeof(int16_t))) {
                        sample = reinterpret_cast<const int16_t*>(frame.data[0].data())[s * channels + ch] / 32768.0f;
                    }
                } else if (frame.format == SampleFormat::S32P) {
                    if (ch < static_cast<int>(frame.data.size()) &&
                        frame.data[ch].size() >= static_cast<size_t>((s + 1) * sizeof(int32_t))) {
                        sample = static_cast<float>(
                            reinterpret_cast<const int32_t*>(frame.data[ch].data())[s]) / 2147483648.0f;
                    }
                } else if (frame.format == SampleFormat::S32) {
                    if (!frame.data.empty() &&
                        frame.data[0].size() >= static_cast<size_t>((s * channels + ch + 1) * sizeof(int32_t))) {
                        sample = static_cast<float>(
                            reinterpret_cast<const int32_t*>(frame.data[0].data())[s * channels + ch]) / 2147483648.0f;
                    }
                }

                const float absSample = std::abs(sample);
                if (absSample > result.peak[ch][band]) {
                    result.peak[ch][band] = absSample;
                }
                // RMS: 二乗和を蓄積（後で平方根を計算）
                result.rms[ch][band] += absSample * absSample;
                sampleCount[ch][band]++;
            }
        }
    }

    // RMS: 平方根計算
    for (int ch = 0; ch < result.channels; ++ch) {
        for (int b = 0; b < result.numBands; ++b) {
            if (sampleCount[ch][b] > 0) {
                result.rms[ch][b] = std::sqrt(result.rms[ch][b] / sampleCount[ch][b]);
            }
        }
    }

    return result;
}

// ============================================================
// メタデータ
// ============================================================

std::map<std::string, std::string> pbVideoEngine::getMetadata() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return {};
    auto info = m_impl->demuxer->getStreamInfo();

    std::map<std::string, std::string> meta;
    // 基本情報
    if (!info.filePath.empty())   meta["filepath"]  = info.filePath;
    if (!info.formatName.empty()) meta["format"]    = info.formatName;
    meta["duration"] = std::to_string(info.durationSec);

    // 動画ストリーム情報
    if (!info.videoStreams.empty()) {
        const auto& vs = info.videoStreams[0];
        meta["video_codec"]    = vs.codecName.empty() ? "native" : vs.codecName;
        meta["video_width"]    = std::to_string(vs.width);
        meta["video_height"]   = std::to_string(vs.height);
        meta["video_duration"] = std::to_string(vs.durationSec);
        if (vs.frameRate.num > 0 && vs.frameRate.den > 0) {
            meta["video_fps"] = std::to_string(
                static_cast<double>(vs.frameRate.num) / vs.frameRate.den);
        }
        if (vs.bitrate > 0) meta["video_bitrate"] = std::to_string(vs.bitrate);
        if (!vs.profile.empty()) meta["video_profile"] = vs.profile;
    }

    // 音声ストリーム情報
    if (!info.audioStreams.empty()) {
        const auto& as = info.audioStreams[0];
        meta["audio_codec"]      = as.codecName.empty() ? "native" : as.codecName;
        meta["audio_samplerate"] = std::to_string(as.sampleRate);
        meta["audio_channels"]   = std::to_string(as.channels);
        meta["audio_duration"]   = std::to_string(as.durationSec);
        if (as.bitrate > 0) meta["audio_bitrate"] = std::to_string(as.bitrate);
    }

    return meta;
}

// ============================================================
// フェーズ1: DAW特化型 - タスク1: サンプルレベルタイムライン
// ============================================================

int64_t pbVideoEngine::getTotalSamples() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return 0;
    auto info = m_impl->demuxer->getStreamInfo();
    if (info.audioStreams.empty()) return 0;
    const auto& as = info.audioStreams[0];
    // 音声サンプルレートとdurationSecからサンプル総数を計算する
    double durationSec = static_cast<double>(as.durationPts)
                         * as.timeBase.num / as.timeBase.den;
    return m_impl->timeline->getTotalSamples(durationSec);
}

int64_t pbVideoEngine::ptsToSample(int64_t pts) const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return 0;
    auto info = m_impl->demuxer->getStreamInfo();
    TimeBase tb = info.audioStreams.empty()
                  ? TimeBase{1, 90000}
                  : info.audioStreams[0].timeBase;
    return m_impl->timeline->ptsToSample(pts, tb);
}

int64_t pbVideoEngine::sampleToPts(int64_t sampleIndex) const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return 0;
    auto info = m_impl->demuxer->getStreamInfo();
    TimeBase tb = info.audioStreams.empty()
                  ? TimeBase{1, 90000}
                  : info.audioStreams[0].timeBase;
    return m_impl->timeline->sampleToPts(sampleIndex, tb);
}

AudioFrame pbVideoEngine::decodeAudioAtSample(int64_t sampleIndex) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen || !m_impl->audioDecoder) return {};
    // サンプルインデックスをPTSに変換してシークしてからデコードする
    int64_t pts = sampleToPts(sampleIndex);
    seekAudioToPts(pts);
    return decodeNextAudio();
}

bool pbVideoEngine::seekToSample(int64_t sampleIndex) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return false;
    int64_t pts = sampleToPts(sampleIndex);
    // seekToPtsは VideoFrame を返すが、音声シークも内部で実行される
    seekToPts(pts);
    seekAudioToPts(pts);
    return true;
}

// ============================================================
// フェーズ1: DAW特化型 - タスク2: 同期精度制御
// ============================================================

void pbVideoEngine::setSyncTolerance(double seconds) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->timeline->setSyncTolerance(seconds);
}

double pbVideoEngine::getSyncTolerance() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->timeline->getSyncTolerance();
}

void pbVideoEngine::setLateFrameDropThreshold(double seconds) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (seconds > 0.0) {
        m_impl->lateFrameDropThreshold = seconds;
    }
}

double pbVideoEngine::getLateFrameDropThreshold() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->lateFrameDropThreshold;
}

// ============================================================
// フェーズ1: DAW特化型 - タスク3: スクラブ最適化
// ============================================================

void pbVideoEngine::setPreloadAheadFrames(int n) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->frameCache) {
        m_impl->frameCache->setPreloadAhead(n);
    }
}

void pbVideoEngine::setPreloadBehindFrames(int n) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->frameCache) {
        m_impl->frameCache->setPreloadBehind(n);
    }
}

VideoFrame pbVideoEngine::peekFrame(int64_t pts) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen || !m_impl->frameCache) return {};
    // キャッシュから直接取得する（ノンブロッキング）
    // FrameCache::get() は std::optional<VideoFrame> を返す
    auto optFrame = m_impl->frameCache->get(pts);
    return optFrame.has_value() ? optFrame.value() : VideoFrame{};
}

// ============================================================
// フェーズ1: DAW特化型 - タスク4: 音声タイムストレッチ (WSOLA)
// ============================================================

void pbVideoEngine::setAudioTimeStretch(double ratio, bool preservePitch) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->audioProcessor) {
        m_impl->audioProcessor->setTimeStretch(ratio, preservePitch);
    }
}

// ============================================================
// フェーズ1: DAW特化型 - タスク5: 映像オフセット補正
// ============================================================

void pbVideoEngine::setVideoOffsetSamples(int64_t offsetSamples) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->videoOffsetSamples = offsetSamples;
}

int64_t pbVideoEngine::getVideoOffsetSamples() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->videoOffsetSamples;
}

// ============================================================
// フェーズ2: Premiereクラス - タスク6-7: クリップ/マルチトラック
// ============================================================

EditTimeline& pbVideoEngine::getEditTimeline() {
    return *m_impl->editTimeline;
}

const EditTimeline& pbVideoEngine::getEditTimeline() const {
    return *m_impl->editTimeline;
}

// ============================================================
// フェーズ2: Premiereクラス - タスク8: コンポジター
// ============================================================

CompositorEngine& pbVideoEngine::getCompositor() {
    return *m_impl->compositor;
}

bool pbVideoEngine::enableGpuCompositor() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->compositor) return false;
    return m_impl->compositor->enableGpuCompositor();
}

CompositorTier pbVideoEngine::getActiveCompositorTier() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->compositor) return CompositorTier::CpuFallback;
    return m_impl->compositor->getActiveTier();
}

// ============================================================
// フェーズ2: Premiereクラス - タスク9: キーフレームアニメーション
// ============================================================

KeyframeEngine& pbVideoEngine::getKeyframeEngine() {
    return *m_impl->keyframeEngine;
}

// ============================================================
// フェーズ2: Premiereクラス - タスク14: Undo/Redo
// ============================================================

EditHistory& pbVideoEngine::getEditHistory() {
    return *m_impl->editHistory;
}

void pbVideoEngine::executeCommand(std::unique_ptr<EditCommand> cmd) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->editHistory->execute(std::move(cmd));
}

// ============================================================
// フェーズ2: Premiereクラス - タスク15: XML/EDLエクスポート
// ============================================================

bool pbVideoEngine::exportFcpXml(const EditTimeline& timeline,
                                  const std::string& outputPath,
                                  const std::string& projectName) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->xmlEdlExporter->exportFcpXml(timeline, outputPath, projectName);
}

bool pbVideoEngine::exportEdl(const EditTimeline& timeline,
                               const std::string& outputPath,
                               const std::string& title) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->xmlEdlExporter->exportEdl(timeline, outputPath, title);
}

bool pbVideoEngine::exportTimeline(const EditTimeline& timeline,
                                    const ExportProfile& profile,
                                    ProgressCallback progressCb) {
    // 全トラックのクリップが占める範囲を求め、その区間を合成エクスポートする。
    int64_t startPts = INT64_MAX;
    int64_t endPts   = INT64_MIN;
    for (const auto& trackId : timeline.getAllTrackIds()) {
        const Track* track = timeline.getTrack(trackId);
        if (!track || track->mute) continue;
        for (const auto& clip : track->clips) {
            startPts = std::min(startPts, clip.timelineStartPts);
            endPts   = std::max(endPts, clip.timelineEndPts());
        }
    }
    if (startPts == INT64_MAX || endPts <= startPts) {
        std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
        m_impl->setError(PbveError::InvalidArgument, "exportTimeline: no active clips");
        return false;
    }
    return exportTimelineRange(timeline, startPts, endPts, profile, progressCb);
}

namespace {

/// エンコーダ入力用に所有バッファを持つ NV12 画像（幅・高さは偶数）。
struct OwnedNv12 {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> y;   ///< width*height
    std::vector<uint8_t> uv;  ///< (width/2)*(height/2)*2（UV インターリーブ）

    void allocate(int w, int h) {
        width = w;
        height = h;
        y.assign(static_cast<size_t>(w) * h, 16);          // 黒（BT.601 limited）
        uv.assign(static_cast<size_t>(w / 2) * (h / 2) * 2, 128);
    }
    void fillBlack() {
        std::fill(y.begin(), y.end(), static_cast<uint8_t>(16));
        std::fill(uv.begin(), uv.end(), static_cast<uint8_t>(128));
    }
};

/// デコード済みフレームを、同寸（偶数に切り下げ）の所有 NV12 へ変換する。
/// デコーダのデータ平面は次のデコードで上書きされるため、必ずここでコピーする。
bool frameToOwnedNv12(const VideoFrame& f, OwnedNv12& out) {
    if (!f.isValid() || f.isHwFrame || f.data.empty() || !f.data[0]) return false;
    const int w = f.width & ~1;
    const int h = f.height & ~1;
    if (w <= 0 || h <= 0) return false;
    out.allocate(w, h);
    const int cw = w / 2, ch = h / 2;
    auto stride = [&](size_t i, int fallback) {
        return (i < f.linesize.size() && f.linesize[i] > 0) ? f.linesize[i] : fallback;
    };

    switch (f.format) {
    case PixelFormat::NV12:
    case PixelFormat::NV21: {
        if (f.data.size() < 2 || !f.data[1]) return false;
        const int ys = stride(0, f.width), uvs = stride(1, f.width);
        const bool swap = (f.format == PixelFormat::NV21);
        for (int r = 0; r < h; ++r)
            std::memcpy(&out.y[static_cast<size_t>(r) * w], f.data[0] + static_cast<size_t>(r) * ys,
                        static_cast<size_t>(w));
        for (int r = 0; r < ch; ++r) {
            const uint8_t* s = f.data[1] + static_cast<size_t>(r) * uvs;
            uint8_t* d = &out.uv[static_cast<size_t>(r) * w];
            for (int c = 0; c < cw; ++c) {
                d[c * 2]     = s[c * 2 + (swap ? 1 : 0)];
                d[c * 2 + 1] = s[c * 2 + (swap ? 0 : 1)];
            }
        }
        return true;
    }
    case PixelFormat::YUV420P: {
        if (f.data.size() < 3 || !f.data[1] || !f.data[2]) return false;
        const int ys = stride(0, f.width), us = stride(1, f.width / 2),
                  vs = stride(2, f.width / 2);
        for (int r = 0; r < h; ++r)
            std::memcpy(&out.y[static_cast<size_t>(r) * w], f.data[0] + static_cast<size_t>(r) * ys,
                        static_cast<size_t>(w));
        for (int r = 0; r < ch; ++r) {
            const uint8_t* u = f.data[1] + static_cast<size_t>(r) * us;
            const uint8_t* v = f.data[2] + static_cast<size_t>(r) * vs;
            uint8_t* d = &out.uv[static_cast<size_t>(r) * w];
            for (int c = 0; c < cw; ++c) { d[c * 2] = u[c]; d[c * 2 + 1] = v[c]; }
        }
        return true;
    }
    case PixelFormat::P010LE: {
        if (f.data.size() < 2 || !f.data[1]) return false;
        // 10bit 値は上位ビットに詰められているので上位 8bit を採る。
        const int ys = stride(0, f.width * 2), uvs = stride(1, f.width * 2);
        auto rd = [](const uint8_t* p) {
            uint16_t v; std::memcpy(&v, p, 2); return static_cast<uint8_t>(v >> 8);
        };
        for (int r = 0; r < h; ++r) {
            const uint8_t* s = f.data[0] + static_cast<size_t>(r) * ys;
            for (int c = 0; c < w; ++c) out.y[static_cast<size_t>(r) * w + c] = rd(s + c * 2);
        }
        for (int r = 0; r < ch; ++r) {
            const uint8_t* s = f.data[1] + static_cast<size_t>(r) * uvs;
            uint8_t* d = &out.uv[static_cast<size_t>(r) * w];
            for (int c = 0; c < cw * 2; ++c) d[c] = rd(s + c * 2);
        }
        return true;
    }
    case PixelFormat::RGBA:
    case PixelFormat::BGRA: {
        const int s4 = stride(0, f.width * 4);
        const bool bgra = (f.format == PixelFormat::BGRA);
        auto rgbAt = [&](int x, int yy, int& R, int& G, int& B) {
            const uint8_t* p = f.data[0] + static_cast<size_t>(yy) * s4 + static_cast<size_t>(x) * 4;
            R = bgra ? p[2] : p[0];
            G = p[1];
            B = bgra ? p[0] : p[2];
        };
        for (int r = 0; r < h; ++r) {
            for (int c = 0; c < w; ++c) {
                int R, G, B;
                rgbAt(c, r, R, G, B);
                out.y[static_cast<size_t>(r) * w + c] =
                    static_cast<uint8_t>(16 + ((66 * R + 129 * G + 25 * B + 128) >> 8));
            }
        }
        for (int r = 0; r < ch; ++r) {
            for (int c = 0; c < cw; ++c) {
                int sr = 0, sg = 0, sb = 0;
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        int R, G, B;
                        rgbAt(c * 2 + dx, r * 2 + dy, R, G, B);
                        sr += R; sg += G; sb += B;
                    }
                sr /= 4; sg /= 4; sb /= 4;
                uint8_t* d = &out.uv[static_cast<size_t>(r) * w + static_cast<size_t>(c) * 2];
                d[0] = static_cast<uint8_t>(128 + ((-38 * sr - 74 * sg + 112 * sb + 128) >> 8));
                d[1] = static_cast<uint8_t>(128 + ((112 * sr - 94 * sg - 18 * sb + 128) >> 8));
            }
        }
        return true;
    }
    default:
        return false;
    }
}

/// 1 プレーン（チャンネル数 ch のインターリーブ）をバイリニアで拡縮して dst の矩形へ書く。
void scalePlaneBilinear(const uint8_t* src, int sw, int sh, int ch,
                        uint8_t* dst, int dstStride, int dx0, int dy0, int dw, int dh) {
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    const double fx = static_cast<double>(sw) / dw;
    const double fy = static_cast<double>(sh) / dh;
    for (int r = 0; r < dh; ++r) {
        const double syf = std::max(0.0, (r + 0.5) * fy - 0.5);
        const int y0 = std::min(sh - 1, static_cast<int>(syf));
        const int y1 = std::min(sh - 1, y0 + 1);
        const double wy = syf - y0;
        uint8_t* d = dst + static_cast<size_t>(dy0 + r) * dstStride + static_cast<size_t>(dx0) * ch;
        const uint8_t* row0 = src + static_cast<size_t>(y0) * sw * ch;
        const uint8_t* row1 = src + static_cast<size_t>(y1) * sw * ch;
        for (int c = 0; c < dw; ++c) {
            const double sxf = std::max(0.0, (c + 0.5) * fx - 0.5);
            const int x0 = std::min(sw - 1, static_cast<int>(sxf));
            const int x1 = std::min(sw - 1, x0 + 1);
            const double wx = sxf - x0;
            for (int k = 0; k < ch; ++k) {
                const double top = row0[x0 * ch + k] * (1.0 - wx) + row0[x1 * ch + k] * wx;
                const double bot = row1[x0 * ch + k] * (1.0 - wx) + row1[x1 * ch + k] * wx;
                d[c * ch + k] = static_cast<uint8_t>(top * (1.0 - wy) + bot * wy + 0.5);
            }
        }
    }
}

/// src をアスペクト比を保って dst（黒で塗り潰し済みでなくてよい）へ配置する。余白は黒。
void placeNv12Fit(const OwnedNv12& src, OwnedNv12& dst) {
    if (src.width == dst.width && src.height == dst.height) {
        dst.y = src.y;
        dst.uv = src.uv;
        return;
    }
    dst.fillBlack();
    const double scale = std::min(static_cast<double>(dst.width) / src.width,
                                  static_cast<double>(dst.height) / src.height);
    const int dw = std::max(2, static_cast<int>(src.width * scale + 0.5) & ~1);
    const int dh = std::max(2, static_cast<int>(src.height * scale + 0.5) & ~1);
    const int ox = ((dst.width - std::min(dw, dst.width)) / 2) & ~1;
    const int oy = ((dst.height - std::min(dh, dst.height)) / 2) & ~1;
    scalePlaneBilinear(src.y.data(), src.width, src.height, 1, dst.y.data(), dst.width,
                       ox, oy, std::min(dw, dst.width), std::min(dh, dst.height));
    scalePlaneBilinear(src.uv.data(), src.width / 2, src.height / 2, 2, dst.uv.data(),
                       dst.width, ox / 2, oy / 2, std::min(dw, dst.width) / 2,
                       std::min(dh, dst.height) / 2);
}

/// 不透明度 alpha で黒の上に重ねた結果にする（alpha=0 で真っ黒）。
/// BT.601 limited range なので黒は Y=16 / UV=128。
void darkenNv12(OwnedNv12& img, float alpha) {
    if (alpha >= 1.0f) return;
    if (alpha <= 0.0f) { img.fillBlack(); return; }
    const int a = static_cast<int>(alpha * 65536.0f + 0.5f);
    for (auto& v : img.y)
        v = static_cast<uint8_t>(16 + (((static_cast<int>(v) - 16) * a) / 65536));
    for (auto& v : img.uv)
        v = static_cast<uint8_t>(128 + (((static_cast<int>(v) - 128) * a) / 65536));
}

/// RGBA（ストレートアルファ）の重ね画像を NV12 フレームへアルファブレンドする。
/// 色変換は BT.601 limited range（黒フレームや暗転と同じ規約）。クロマは 2x2 画素の
/// アルファ加重平均で求め、文字の縁で色がにじまないようにする。
void blendOverlayNv12(OwnedNv12& img, const OverlayImage& ov) {
    if (ov.width <= 0 || ov.height <= 0 ||
        ov.rgba.size() < static_cast<size_t>(ov.width) * ov.height * 4)
        return;
    const int W = img.width, H = img.height;
    const int x0 = std::max(0, ov.x), y0 = std::max(0, ov.y);
    const int x1 = std::min(W, ov.x + ov.width), y1 = std::min(H, ov.y + ov.height);
    if (x0 >= x1 || y0 >= y1) return;
    auto px = [&](int fx, int fy) -> const uint8_t* {
        return &ov.rgba[(static_cast<size_t>(fy - ov.y) * ov.width + (fx - ov.x)) * 4];
    };
    // 輝度
    for (int fy = y0; fy < y1; ++fy) {
        uint8_t* yrow = &img.y[static_cast<size_t>(fy) * W];
        for (int fx = x0; fx < x1; ++fx) {
            const uint8_t* s = px(fx, fy);
            const int a = s[3];
            if (a == 0) continue;
            const int yo = 16 + ((66 * s[0] + 129 * s[1] + 25 * s[2] + 128) >> 8);
            yrow[fx] = static_cast<uint8_t>((yrow[fx] * (255 - a) + yo * a + 127) / 255);
        }
    }
    // 色差（2x2 ブロック単位）
    const int cx0 = x0 / 2, cy0 = y0 / 2;
    const int cx1 = (x1 + 1) / 2, cy1 = (y1 + 1) / 2;
    for (int cy = cy0; cy < cy1; ++cy) {
        uint8_t* uvrow = &img.uv[static_cast<size_t>(cy) * W];
        for (int cx = cx0; cx < cx1; ++cx) {
            int aSum = 0, r = 0, g = 0, b = 0;
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const int fx = cx * 2 + dx, fy = cy * 2 + dy;
                    if (fx < x0 || fx >= x1 || fy < y0 || fy >= y1) continue;
                    const uint8_t* s = px(fx, fy);
                    aSum += s[3];
                    r += s[0] * s[3];
                    g += s[1] * s[3];
                    b += s[2] * s[3];
                }
            if (aSum == 0) continue;
            r /= aSum; g /= aSum; b /= aSum;
            const int a = aSum / 4;
            const int uo = 128 + ((-38 * r - 74 * g + 112 * b + 128) >> 8);
            const int vo = 128 + ((112 * r - 94 * g - 18 * b + 128) >> 8);
            uint8_t* d = &uvrow[static_cast<size_t>(cx) * 2];
            d[0] = static_cast<uint8_t>((d[0] * (255 - a) + uo * a + 127) / 255);
            d[1] = static_cast<uint8_t>((d[1] * (255 - a) + vo * a + 127) / 255);
        }
    }
}

/// 1 ソースファイル分の順次デコーダ。出力時刻ごとに「その時刻までに表示されている
/// 最新フレーム」を保持する（後退・大ジャンプ時のみ正確シーク）。
struct TimelineSourceDecoder {
    std::unique_ptr<pbVideoEngine> engine;
    bool opened = false;
    double frameDur = 1.0 / 30.0;  ///< ソースの 1 フレーム長 [秒]
    double heldSec = -1.0;         ///< 保持フレームの表示時刻
    bool sequential = false;       ///< decodeNextFrame で前進してよい状態か
    bool eof = false;
    bool hasImage = false;
    OwnedNv12 image;

    bool open(const std::string& path) {
        engine = std::make_unique<pbVideoEngine>();
        if (!engine->open(path)) return false;
        const StreamInfo info = engine->getStreamInfo();
        if (!info.hasVideo()) return false;
        const auto& fr = info.videoStreams[0].frameRate;
        if (fr.num > 0 && fr.den > 0) frameDur = static_cast<double>(fr.den) / fr.num;
        opened = true;
        return true;
    }

    /// ソース内時刻 srcSec に表示されるフレームを image に用意する。
    bool frameAt(double srcSec) {
        if (!opened) return false;
        const double eps = frameDur * 0.25;
        const bool behind = hasImage && srcSec < heldSec - eps;
        const bool farAhead = hasImage && srcSec > heldSec + std::max(1.0, frameDur * 12);
        if (!sequential || !hasImage || behind || farAhead) {
            VideoFrame f = engine->seekToSecondsAccurate(std::max(0.0, srcSec));
            eof = false;
            if (f.isValid() && frameToOwnedNv12(f, image)) {
                heldSec = f.presentationTimeSec();
                hasImage = true;
                sequential = true;
            } else {
                sequential = false;
            }
            return hasImage;
        }
        // 次フレームの表示時刻が目標以下である間だけ前進する（先の絵を出さない）。
        while (!eof && heldSec + frameDur <= srcSec + eps) {
            VideoFrame f = engine->decodeNextFrame();
            if (!f.isValid()) { eof = true; break; }  // 素材末尾: 直近フレームを保持
            const double t = f.presentationTimeSec();
            if (t + eps < heldSec) continue;           // 並べ替え残りの古いフレーム
            if (t + frameDur <= srcSec + eps) { heldSec = t; continue; } // まだ手前
            if (frameToOwnedNv12(f, image)) hasImage = true;
            heldSec = t;
            break;
        }
        return hasImage;
    }
};

} // namespace

bool pbVideoEngine::exportTimelineRange(const EditTimeline& timeline,
                                         int64_t startPts,
                                         int64_t endPts,
                                         const ExportProfile& profile,
                                         ProgressCallback progressCb) {
    const auto setErr = [this](PbveError e, const std::string& msg) {
        std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
        m_impl->setError(e, msg);
        return false;
    };
    const auto cancelled = [&profile]() -> bool {
        return profile.cancelRequested != nullptr &&
               profile.cancelRequested->load(std::memory_order_relaxed);
    };

    const TimeBase tlTb = timeline.getTimeBase();
    if (tlTb.num <= 0 || tlTb.den <= 0 || endPts <= startPts)
        return setErr(PbveError::InvalidArgument, "exportTimelineRange: invalid range");
    const double rangeStartSec = ptsToSeconds(startPts, tlTb);
    const double rangeEndSec   = ptsToSeconds(endPts, tlTb);

    // --- 出力寸法/レートの既定値: 区間内で最初に現れる映像クリップのソース ---
    VideoEncodeSettings vs = profile.video;
    {
        const Clip* first = nullptr;
        for (const auto& trackId : timeline.getAllTrackIds()) {
            const Track* track = timeline.getTrack(trackId);
            if (!track || track->mute) continue;
            for (const auto& clip : track->clips) {
                if (clip.source.filePath.empty() || clip.timelineEndPts() <= startPts ||
                    clip.timelineStartPts >= endPts)
                    continue;
                if (!first || clip.timelineStartPts < first->timelineStartPts) first = &clip;
            }
        }
        if (first && (vs.width <= 0 || vs.height <= 0 ||
                      vs.frameRate.num <= vs.frameRate.den)) {
            pbVideoEngine probe;
            if (probe.open(first->source.filePath)) {
                const StreamInfo info = probe.getStreamInfo();
                if (info.hasVideo()) {
                    const auto& vsi = info.videoStreams[0];
                    if (vs.width <= 0 || vs.height <= 0) {
                        vs.width = vsi.width;
                        vs.height = vsi.height;
                    }
                    // 1fps 以下はプレースホルダ扱い（exportRange と同じ規則）
                    if (vs.frameRate.num <= vs.frameRate.den &&
                        vsi.frameRate.num > 0 && vsi.frameRate.den > 0)
                        vs.frameRate = vsi.frameRate;
                }
            }
        }
    }
    if (vs.width <= 0 || vs.height <= 0) { vs.width = 1920; vs.height = 1080; }
    if (vs.frameRate.num <= vs.frameRate.den) vs.frameRate = TimeBase{30, 1};
    vs.width &= ~1;
    vs.height &= ~1;
    const double fps = static_cast<double>(vs.frameRate.num) / vs.frameRate.den;
    const TimeBase outTb{vs.frameRate.den, vs.frameRate.num};  // 1 PTS = 1 フレーム
    const int64_t totalFrames =
        std::max<int64_t>(1, static_cast<int64_t>(std::llround((rangeEndSec - rangeStartSec) * fps)));

    std::string fmtName = "mp4";
    if (const auto dot = profile.outputPath.find_last_of('.'); dot != std::string::npos) {
        fmtName = profile.outputPath.substr(dot + 1);
        for (char& c : fmtName) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    auto muxer = std::make_unique<Muxer>();
    if (!muxer->open(profile.outputPath, fmtName))
        return setErr(PbveError::IoError, "Cannot open output: " + profile.outputPath);

    auto vEncoder = std::make_unique<VideoEncoder>();
    if (!vEncoder->init(vs, m_impl->hwAccelMgr.get()))
        return setErr(PbveError::EncodeFailed, "Video encoder init failed");
    {
        std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
        m_impl->lastVideoEncoderName = vEncoder->getEncoderName();
    }

    const bool useExternalAudio = !profile.externalAudioData.empty() &&
                                  profile.externalAudioChannels > 0 &&
                                  !profile.externalAudioData[0].empty();
    std::unique_ptr<AudioEncoder> aEncoder;
    if (useExternalAudio && !profile.copyAudioStream) {
        aEncoder = std::make_unique<AudioEncoder>();
        if (!aEncoder->init(profile.audio)) aEncoder.reset();  // 音声なしで続行
    }
    if (!muxer->writeHeader())
        return setErr(PbveError::IoError, "Muxer writeHeader failed");

    const int extCh = aEncoder ? profile.externalAudioChannels : 0;
    const int extSR = profile.externalAudioSampleRate > 0 ? profile.externalAudioSampleRate : 48000;
    const int64_t rangeSamples =
        static_cast<int64_t>(std::llround((rangeEndSec - rangeStartSec) * extSR));
    const int64_t extTotal = aEncoder
        ? std::min<int64_t>(static_cast<int64_t>(profile.externalAudioData[0].size()), rangeSamples)
        : 0;
    if (aEncoder) muxer->preallocateAudioTrack(extSR, extCh, profile.audio.codec, profile.audio.bitrate);
    int64_t extPos = 0;
    // 区間先頭からの経過秒 untilSec までの外部音声をチャンク単位で書き込む（映像とインターリーブ）。
    const auto writeAudioUpTo = [&](double untilSec) {
        if (!aEncoder) return;
        const int64_t target = std::min<int64_t>(extTotal, static_cast<int64_t>(untilSec * extSR));
        constexpr int kChunk = 1024;
        while (extPos < target && !cancelled()) {
            const int n = static_cast<int>(std::min<int64_t>(kChunk, target - extPos));
            AudioFrame af;
            af.pts = extPos;
            af.timeBase = TimeBase{1, extSR};
            af.sampleRate = extSR;
            af.channels = extCh;
            af.numSamples = n;
            af.format = SampleFormat::FLT;
            af.data.resize(1);
            af.data[0].resize(static_cast<size_t>(n) * extCh * sizeof(float));
            auto* dst = reinterpret_cast<float*>(af.data[0].data());
            for (int i = 0; i < n; ++i)
                for (int c = 0; c < extCh; ++c) {
                    const float v = (c < static_cast<int>(profile.externalAudioData.size()))
                        ? profile.externalAudioData[c][static_cast<size_t>(extPos + i)] : 0.0f;
                    dst[i * extCh + c] = std::clamp(v, -1.0f, 1.0f);
                }
            auto enc = aEncoder->encode(af);
            if (enc.isValid()) muxer->writePacket(enc);
            extPos += n;
        }
    };

    // --- 映像ループ: 出力フレームごとに最前面クリップのソースフレーム、無ければ黒 ---
    std::map<std::string, std::unique_ptr<TimelineSourceDecoder>> decoders;
    std::string lastSourcePath;
    ClipId lastShot = kInvalidClipId - 1;  // 直前フレームの表示内容（クリップID / 黒=kInvalidClipId）
    OwnedNv12 outImage;
    outImage.allocate(vs.width, vs.height);

    for (int64_t n = 0; n < totalFrames; ++n) {
        if (cancelled())
            return setErr(PbveError::ExportCancelled, "Export cancelled: " + profile.outputPath);

        const double tSec = rangeStartSec + static_cast<double>(n) / fps;
        const int64_t tlPts = secondsToPts(tSec + 1e-9, tlTb);
        const Clip* active = nullptr;
        for (const Clip* c : timeline.getActiveClipsSorted(tlPts))
            if (!c->source.filePath.empty()) active = c;  // 昇順なので最後が最前面

        bool drawn = false;
        if (active) {
            const std::string& path = active->source.filePath;
            // 使わなくなったソースは閉じる（同時に保持するデコーダは直近 2 本まで）
            if (path != lastSourcePath && decoders.size() >= 2) {
                for (auto it = decoders.begin(); it != decoders.end();) {
                    if (it->first != lastSourcePath && it->first != path) it = decoders.erase(it);
                    else ++it;
                }
            }
            auto& dec = decoders[path];
            if (!dec) {
                dec = std::make_unique<TimelineSourceDecoder>();
                if (!dec->open(path))
                    m_impl->log(LogLevel::Warning, "exportTimelineRange: cannot open " + path);
            }
            lastSourcePath = path;
            const TimeBase ctb = (active->timeBase.num > 0 && active->timeBase.den > 0)
                                     ? active->timeBase : tlTb;
            const double srcSec = ptsToSeconds(active->sourceInPts, ctb) +
                                  (tSec - ptsToSeconds(active->timelineStartPts, tlTb));
            if (dec->frameAt(srcSec)) {
                placeNv12Fit(dec->image, outImage);
                // クリップの不透明度（Opacity キーフレームがあればその時刻の値）で黒へ暗転。
                const float alpha = std::clamp(
                    timeline.evaluateProperty(active->id, ClipProperty::Opacity, tlPts),
                    0.0f, 1.0f);
                darkenNv12(outImage, alpha);
                drawn = true;
            }
        }
        if (!drawn) outImage.fillBlack();

        // カット（別クリップへの切替・黒との出入り）では IDR にする。差分符号化のままだと
        // 高い量子化で前のショットの残像が数フレーム残る（黒区間に前の映像が透ける）。
        const ClipId shot = drawn ? active->id : kInvalidClipId;
        if (n > 0 && shot != lastShot) vEncoder->forceKeyframeAtPts(n);
        lastShot = shot;

        // テロップ等の重ね画像（クリップの有無・暗転に関係なく最前面に載せる）。
        if (profile.overlayProvider) {
            OverlayImage ov;
            if (profile.overlayProvider(tSec, outImage.width, outImage.height, ov))
                blendOverlayNv12(outImage, ov);
        }

        VideoFrame vf;
        vf.pts = n;
        vf.timeBase = outTb;
        vf.width = outImage.width;
        vf.height = outImage.height;
        vf.format = PixelFormat::NV12;
        vf.data = {outImage.y.data(), outImage.uv.data()};
        vf.linesize = {outImage.width, outImage.width};
        auto encoded = vEncoder->encode(vf);
        if (encoded.isValid()) muxer->writePacket(encoded);

        writeAudioUpTo(static_cast<double>(n + 1) / fps);
        if (progressCb) progressCb(static_cast<double>(n + 1) / totalFrames * 0.99);
    }

    if (cancelled())
        return setErr(PbveError::ExportCancelled, "Export cancelled: " + profile.outputPath);

    while (true) {
        auto ep = vEncoder->drain();
        if (!ep.isValid()) break;
        muxer->writePacket(ep);
    }
    vEncoder.reset();
    if (aEncoder) muxer->markVideoAsFinished();
    writeAudioUpTo(rangeEndSec - rangeStartSec + 1.0);
    if (aEncoder) {
        while (true) {
            auto ep = aEncoder->drain();
            if (!ep.isValid()) break;
            muxer->writePacket(ep);
        }
    }
    if (cancelled())
        return setErr(PbveError::ExportCancelled, "Export cancelled: " + profile.outputPath);
    if (!muxer->finalize())
        return setErr(PbveError::IoError, "Muxer finalize failed");

    if (progressCb) progressCb(1.0);
    m_impl->log(LogLevel::Info, "Timeline export completed: " + profile.outputPath);
    return true;
}

// ============================================================
// フェーズ2: Premiereクラス - タスク12: プロキシメディア
// ============================================================

bool pbVideoEngine::registerProxyMedia(const std::string& originalPath,
                                        const std::string& proxyPath) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->proxyMap[originalPath] = proxyPath;
    return true;
}

void pbVideoEngine::setUseProxyMedia(bool useProxy) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->useProxyMedia = useProxy;
}

bool pbVideoEngine::isUsingProxyMedia() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->useProxyMedia;
}

// ============================================================
// Round2: 音声レイテンシ補正
// ============================================================

void pbVideoEngine::setAudioLatencyCompensation(int64_t samples) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->latencyCompensator->setAudioLatencySamples(samples);
    // サンプルレートも設定する
    if (m_impl->isOpen) {
        auto info = m_impl->demuxer->getStreamInfo();
        if (!info.audioStreams.empty()) {
            m_impl->latencyCompensator->setSampleRate(info.audioStreams[0].sampleRate);
        }
    }
}

int64_t pbVideoEngine::getAudioLatencyCompensation() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->latencyCompensator->getAudioLatencySamples();
}

double pbVideoEngine::getAudioLatencySeconds() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->latencyCompensator->getLatencySeconds();
}

// ============================================================
// Round2: リアルタイム再生
// ============================================================

void pbVideoEngine::setVideoCallback(VideoFrameCallback cb) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->setVideoCallback(std::move(cb));
}

void pbVideoEngine::setAudioCallback(AudioFrameCallback cb) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->setAudioCallback(std::move(cb));
}

bool pbVideoEngine::startRealtimePlayback() {
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });
    if (!m_impl->isOpen) {
        m_impl->setError(PbveError::NotInitialized, "startRealtimePlayback: no file open");
        return false;
    }
    PlaybackController::Components comps;
    comps.demuxer        = m_impl->demuxer.get();
    comps.videoDecoder   = m_impl->videoDecoder.get();
    comps.audioDecoder   = m_impl->audioDecoder.get();
    comps.audioProcessor = m_impl->audioProcessor.get();
    comps.timeline       = m_impl->timeline.get();
    comps.frameCache     = m_impl->frameCache.get();
    return m_impl->playbackController->start(comps);
}

void pbVideoEngine::stopRealtimePlayback() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->stop();
}

void pbVideoEngine::pausePlayback() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->pause();
}

void pbVideoEngine::resumePlayback() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->resume();
}

bool pbVideoEngine::isPlaying() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->playbackController->isPlaying();
}

bool pbVideoEngine::isPaused() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->playbackController->isPaused();
}

PlaybackState pbVideoEngine::getPlaybackState() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen) return PlaybackState::Error;
    return m_impl->playbackController->getState();
}

RealtimeStatistics pbVideoEngine::getRealtimeStatistics() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->playbackController) return {};
    return m_impl->playbackController->getStatistics();
}

void pbVideoEngine::resetRealtimeStatistics() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->playbackController) {
        m_impl->playbackController->resetStatistics();
    }
}

void pbVideoEngine::setRealtimeQueueLimit(int maxVideoPackets, int maxAudioPackets) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->playbackController) {
        m_impl->playbackController->setFrameQueueLimit(maxVideoPackets, maxAudioPackets);
    }
}

void pbVideoEngine::setVideoQueueLimit(int maxPackets) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->playbackController) {
        m_impl->playbackController->setVideoQueueLimit(maxPackets);
    }
}

void pbVideoEngine::setAudioQueueLimit(int maxPackets) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->playbackController) {
        m_impl->playbackController->setAudioQueueLimit(maxPackets);
    }
}

void pbVideoEngine::setPlaybackSpeed(double speed) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->playbackController->setPlaybackSpeed(speed);
}

double pbVideoEngine::getPlaybackPositionSeconds() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->playbackController->getPlaybackPositionSeconds();
}

// ============================================================
// Round2: 非同期音声ピーク解析
// ============================================================

void pbVideoEngine::getAudioPeaksAsync(double startSec,
                                        double endSec,
                                        int numBands,
                                        AudioPeakCallback cb) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen || m_impl->currentFilePath.empty()) {
        // ファイル未オープン時は失敗コールバックを呼ぶ
        if (cb) cb(AudioPeakData{}, false);
        return;
    }
    m_impl->asyncPeakAnalyzer->analyze(
        m_impl->currentFilePath, startSec, endSec, numBands, std::move(cb));
}

void pbVideoEngine::cancelAudioPeakAnalysis() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->asyncPeakAnalyzer->cancel();
}

bool pbVideoEngine::isAudioPeakAnalysisRunning() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->asyncPeakAnalyzer->isRunning();
}

double pbVideoEngine::getAudioPeakAnalysisProgress() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->asyncPeakAnalyzer->getProgress();
}

std::optional<AudioPeakData> pbVideoEngine::getCachedAudioPeaks(
    double startSec, double endSec, int numBands) const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->isOpen || m_impl->currentFilePath.empty()) return std::nullopt;
    return m_impl->asyncPeakAnalyzer->getCached(
        m_impl->currentFilePath, startSec, endSec, numBands);
}

// ============================================================
// Round2: バックグラウンドエクスポート
// ============================================================

bool pbVideoEngine::startBackgroundExport(
    int64_t startPts,
    int64_t endPts,
    const ExportProfile& profile,
    BgExportProgressCallback progressCb,
    BgExportCompleteCallback completeCb)
{
    PbveGuard guard(m_impl->mutex, [this]{ m_impl->flushLogs(); });
    if (!m_impl->isOpen) {
        m_impl->setError(PbveError::NotInitialized, "startBackgroundExport: no file open");
        return false;
    }
    return m_impl->backgroundExporter->start(
        this, startPts, endPts, profile, progressCb, completeCb);
}

void pbVideoEngine::cancelBackgroundExport() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->backgroundExporter->cancel();
}

bool pbVideoEngine::isBackgroundExportRunning() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->backgroundExporter->isRunning();
}

double pbVideoEngine::getBackgroundExportProgress() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->backgroundExporter->getProgress();
}

void pbVideoEngine::waitForBackgroundExport() {
    // waitはロックを保持したままだとデッドロックになるため、ロックなしで呼ぶ
    m_impl->backgroundExporter->waitForCompletion();
}

// ============================================================
// Round2: プリフェッチスレッド制御
// ============================================================

void pbVideoEngine::enablePrefetch(bool enable) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (!m_impl->frameCache) return;
    if (enable) {
        if (m_impl->frameCache->isPrefetchRunning()) return;
        if (!m_impl->isOpen) return;
        // デコードコールバック: PTSを指定してVideFrameを返す
        auto decodeCallback = [this](int64_t pts) -> VideoFrame {
            return seekToPts(pts);
        };
        // タイムベースを取得
        TimeBase tb{1, 90000};
        auto info = m_impl->demuxer->getStreamInfo();
        if (!info.videoStreams.empty()) {
            tb = info.videoStreams[0].timeBase;
        }
        m_impl->frameCache->startPrefetchThread(decodeCallback, tb);
    } else {
        m_impl->frameCache->stopPrefetchThread();
    }
}

void pbVideoEngine::requestPrefetch(int64_t pts) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    if (m_impl->frameCache && m_impl->frameCache->isPrefetchRunning()) {
        m_impl->frameCache->requestPrefetch(pts);
    }
}

// ============================================================
// マルチトラック音声ミキサー
// ============================================================

void pbVideoEngine::setAudioTrackMixSettings(const AudioTrackMixSettings& settings) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->audioTrackMixMap[settings.trackIndex] = settings;
}

AudioTrackMixSettings pbVideoEngine::getAudioTrackMixSettings(int trackIndex) const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    auto it = m_impl->audioTrackMixMap.find(trackIndex);
    if (it != m_impl->audioTrackMixMap.end()) {
        return it->second;
    }
    // 未登録の場合はデフォルト値を返す
    AudioTrackMixSettings def;
    def.trackIndex = trackIndex;
    return def;
}

void pbVideoEngine::resetAllAudioTrackMixSettings() {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->audioTrackMixMap.clear();
    m_impl->masterVolume = 1.0f;
}

void pbVideoEngine::setMasterVolume(float vol) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    m_impl->masterVolume = std::clamp(vol, 0.0f, 4.0f);
}

float pbVideoEngine::getMasterVolume() const {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
    return m_impl->masterVolume;
}

/**
 * @brief AudioFrame から正規化 float サンプルを読み出すファイルスコープヘルパー
 *
 * 平面形式 (FLTP, S16P, S32P 等) とインターリーブ形式 (FLT, S16, S32 等) の
 * 両方に対応する。チャンネル ch のサンプルインデックス s の値を
 * -1.0〜+1.0 に正規化して返す。データ不足・未対応フォーマットは 0.0f を返す。
 *
 * @param frame   対象 AudioFrame
 * @param ch      チャンネルインデックス
 * @param s       サンプルインデックス
 * @return 正規化サンプル値 (-1.0〜+1.0)
 */
static float mixerReadNormalizedSample(const AudioFrame& frame, int ch, int s) {
    // 平面形式: ch 番目のプレーンからサンプルを読む
    auto readPlanar = [&](int bps, auto readFn) -> float {
        if (ch >= static_cast<int>(frame.data.size())) return 0.0f;
        const auto& plane = frame.data[static_cast<size_t>(ch)];
        const size_t offset = static_cast<size_t>(s) * static_cast<size_t>(bps);
        if (offset + static_cast<size_t>(bps) > plane.size()) return 0.0f;
        return readFn(plane.data() + offset);
    };
    // インターリーブ形式: data[0] からチャンネル間隔でサンプルを読む
    auto readInterleaved = [&](int bps, auto readFn) -> float {
        if (frame.data.empty()) return 0.0f;
        const auto& plane = frame.data[0];
        const int nch = frame.channels > 0 ? frame.channels : 1;
        const size_t offset =
            static_cast<size_t>(s * nch + ch) * static_cast<size_t>(bps);
        if (offset + static_cast<size_t>(bps) > plane.size()) return 0.0f;
        return readFn(plane.data() + offset);
    };

    switch (frame.format) {
        case SampleFormat::FLTP:
            return readPlanar(4, [](const uint8_t* p) {
                return *reinterpret_cast<const float*>(p);
            });
        case SampleFormat::FLT:
            return readInterleaved(4, [](const uint8_t* p) {
                return *reinterpret_cast<const float*>(p);
            });
        case SampleFormat::S16P:
            return readPlanar(2, [](const uint8_t* p) {
                return *reinterpret_cast<const int16_t*>(p) / 32768.0f;
            });
        case SampleFormat::S16:
            return readInterleaved(2, [](const uint8_t* p) {
                return *reinterpret_cast<const int16_t*>(p) / 32768.0f;
            });
        case SampleFormat::S32P:
            return readPlanar(4, [](const uint8_t* p) {
                return static_cast<float>(
                    *reinterpret_cast<const int32_t*>(p)) / 2147483648.0f;
            });
        case SampleFormat::S32:
            return readInterleaved(4, [](const uint8_t* p) {
                return static_cast<float>(
                    *reinterpret_cast<const int32_t*>(p)) / 2147483648.0f;
            });
        default:
            // 未対応フォーマットは 0 として扱う
            return 0.0f;
    }
}

AudioFrame pbVideoEngine::mixAudioTracksAtPts(int64_t pts) {
    std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);

    // デマルチプレクサと音声デコーダが有効かを確認する
    if (!m_impl->isOpen || !m_impl->demuxer || !m_impl->audioDecoder) {
        return AudioFrame{};
    }

    // ファイル内の音声ストリーム数を取得する
    const auto& info = m_impl->demuxer->getStreamInfo();
    const int numAudioStreams = static_cast<int>(info.audioStreams.size());
    if (numAudioStreams == 0) return AudioFrame{};

    // ソロが設定されているトラックが存在するか確認する
    bool hasSolo = false;
    for (const auto& kv : m_impl->audioTrackMixMap) {
        if (kv.second.solo) {
            hasSolo = true;
            break;
        }
    }

    // 現在のアクティブストリームインデックスを保存する（処理後に復元するため）
    const int savedTrack = m_impl->activeAudioStreamIndex;

    // 出力バッファ (FLTP: チャンネル数 x サンプル数 の float 平面形式)
    // 最初に有効なトラックを処理したタイミングで初期化する
    int outChannels      = 0;
    int outSamples       = 0;
    int outSampleRate    = 0;
    int64_t outPts       = 0;
    TimeBase outTimeBase;
    uint64_t outChannelLayout = 0;
    std::vector<std::vector<float>> mixBuf;  // mixBuf[ch][sample] = 加算済みサンプル値
    bool initialized = false;

    for (int trackIdx = 0; trackIdx < numAudioStreams; ++trackIdx) {
        // ミックス設定を取得する（未登録はデフォルト値を使う）
        AudioTrackMixSettings cfg;
        auto it = m_impl->audioTrackMixMap.find(trackIdx);
        if (it != m_impl->audioTrackMixMap.end()) {
            cfg = it->second;
        } else {
            cfg.trackIndex = trackIdx;
        }

        // ミュートされているトラックはスキップする
        if (cfg.muted) continue;
        // ソロが有効な場合、ソロでないトラックはスキップする
        if (hasSolo && !cfg.solo) continue;

        // このトラックをアクティブにしてデコードする
        m_impl->activeAudioStreamIndex = trackIdx;

        // seekAudioToPts → decodeNextAudio の流れでデコードする
        // seekAudioToPts 内でも mutex を取得しようとするが recursive_mutex のため再入可能
        AudioFrame frame = seekAudioToPts(pts);
        if (!frame.isValid()) {
            // デコード失敗は警告に留め次のトラックへ進む
            m_impl->log(LogLevel::Debug,
                "mixAudioTracksAtPts: track " + std::to_string(trackIdx)
                + " decode failed, skipping");
            continue;
        }

        // 初回の有効トラック: 出力バッファのサイズを決定して初期化する
        if (!initialized) {
            outChannels      = frame.channels;
            outSamples       = frame.numSamples;
            outSampleRate    = frame.sampleRate;
            outPts           = frame.pts;
            outTimeBase      = frame.timeBase;
            outChannelLayout = frame.channelLayout;

            if (outChannels <= 0 || outSamples <= 0) {
                // フレーム情報が不正な場合は次のトラックへスキップする
                continue;
            }
            // float 平面形式のゼロバッファを確保する
            mixBuf.assign(
                static_cast<size_t>(outChannels),
                std::vector<float>(static_cast<size_t>(outSamples), 0.0f));
            initialized = true;
        }

        // 処理するチャンネル数・サンプル数を出力バッファの範囲内にクランプする
        const int numCh  = std::min(frame.channels, outChannels);
        const int numSmp = std::min(frame.numSamples, outSamples);

        // 線形パンニングゲイン:
        //   pan=0   → 左=1.0, 右=1.0
        //   pan=+1  → 左=0.0, 右=1.0（完全右）
        //   pan=-1  → 左=1.0, 右=0.0（完全左）
        const float panL = (cfg.pan <= 0.0f) ? 1.0f : (1.0f - cfg.pan);
        const float panR = (cfg.pan >= 0.0f) ? 1.0f : (1.0f + cfg.pan);

        for (int s = 0; s < numSmp; ++s) {
            for (int ch = 0; ch < numCh; ++ch) {
                // フォーマットに応じて正規化 float サンプルを読み出す
                const float rawSample = mixerReadNormalizedSample(frame, ch, s);

                // パンゲインはステレオ (2ch) の場合のみ適用する
                // ch==0 が左、ch==1 が右として扱う
                float panGain = 1.0f;
                if (outChannels == 2) {
                    panGain = (ch == 0) ? panL : panR;
                }

                // ボリュームとパンゲインを乗算して加算バッファに加える
                mixBuf[static_cast<size_t>(ch)][static_cast<size_t>(s)]
                    += rawSample * cfg.volume * panGain;
            }
        }
    }

    // アクティブストリームインデックスを処理前の状態に戻す
    m_impl->activeAudioStreamIndex = savedTrack;

    // 有効なトラックが 1 つもなかった場合は空フレームを返す
    if (!initialized) return AudioFrame{};

    // マスターボリュームを適用し、全サンプルを -1.0〜+1.0 にクランプする
    for (auto& chBuf : mixBuf) {
        for (auto& sample : chBuf) {
            sample = std::clamp(sample * m_impl->masterVolume, -1.0f, 1.0f);
        }
    }

    // 出力 AudioFrame を FLTP (32bit float 平面形式) で組み立てる
    AudioFrame result;
    result.pts           = outPts;
    result.timeBase      = outTimeBase;
    result.sampleRate    = outSampleRate;
    result.channels      = outChannels;
    result.numSamples    = outSamples;
    result.format        = SampleFormat::FLTP;
    result.channelLayout = outChannelLayout;

    result.data.resize(static_cast<size_t>(outChannels));
    for (int ch = 0; ch < outChannels; ++ch) {
        // float 値を uint8_t バイト列として data に格納する
        const auto& src = mixBuf[static_cast<size_t>(ch)];
        result.data[static_cast<size_t>(ch)].resize(src.size() * sizeof(float));
        std::memcpy(
            result.data[static_cast<size_t>(ch)].data(),
            src.data(),
            src.size() * sizeof(float));
    }

    return result;
}

// ============================================================
// グローバルユーティリティ
// ============================================================

const char* getVersion() {
    return "pbVideoEngine 1.0.0";
}

const char* getBackendInfo() {
#if defined(__APPLE__)
    // macOS: VideoToolbox バージョン情報
    static std::string info;
    if (info.empty()) {
        info = "NativeOnly: VideoToolbox";
        // 利用可能 HW アクセラを列挙して付記
        HwAccelManager mgr;
        auto avail = mgr.getAvailable();
        for (auto hw : avail) {
            if (hw == HwAccelType::VideoToolbox) info += " [HW]";
        }
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED)
        info += " (macOS SDK "
              + std::to_string(__MAC_OS_X_VERSION_MAX_ALLOWED / 10000)
              + "." + std::to_string((__MAC_OS_X_VERSION_MAX_ALLOWED / 100) % 100) + ")";
#endif
    }
    return info.c_str();
#elif defined(_WIN32)
    static std::string info;
    if (info.empty()) {
        info = "NativeOnly: MediaFoundation";
        HwAccelManager mgr;
        auto avail = mgr.getAvailable();
        for (auto hw : avail) {
            if (hw == HwAccelType::D3D11VA) info += " [D3D11VA]";
            else if (hw == HwAccelType::QSV) info += " [QSV]";
        }
    }
    return info.c_str();
#else
    return "NativeOnly (platform unknown)";
#endif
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
        case PbveError::IoError:               return "IoError";
        case PbveError::HwDecoderUnavailable:  return "HwDecoderUnavailable";
        case PbveError::SwFallbackUsed:        return "SwFallbackUsed";
        case PbveError::ExportCancelled:       return "ExportCancelled";
        case PbveError::NotSupported:          return "NotSupported";
        default:                               return "Unknown";
    }
}

} // namespace pbve
