/**
 * @file PlaybackController.cpp
 * @brief リアルタイム再生コントローラー実装
 *
 * ## スレッドモデル
 *   AudioThread: Demuxerから音声パケットを読み出し → AudioDecoder::sendPacketAndReceiveFrame()
 *                → AudioProcessor::convert() → コールバック呼び出し → マスタークロック更新
 *   VideoThread: Demuxerから映像パケットを読み出し → VideoDecoder::sendPacketAndReceiveFrame()
 *                → マスタークロックとPTSを比較
 *                → syncTolerance 以内なら videoCallback 呼び出し
 *                → 大幅に遅れていればスキップ、先行していれば待機
 *
 * ## スレッド間データフロー
 *   Demuxer から読み出したパケットはストリームインデックスで振り分ける。
 *   映像パケット → videoPacketQueue → VideoThread がデコード
 *   音声パケット → audioPacketQueue → AudioThread がデコード
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/PlaybackController.h"
#include "pbVideoEngine/Demuxer.h"
#include "pbVideoEngine/Decoder.h"
#include "pbVideoEngine/AudioProcessor.h"
#include "pbVideoEngine/TimelineController.h"
#include "pbVideoEngine/FrameCache.h"

#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <queue>
#include <cmath>

namespace pbve {

// ============================================================
// パケットキュー（映像・音声を分離バッファリング）
// ============================================================

/// スレッドセーフなパケットキュー
struct PacketQueue {
    std::queue<RawPacket> queue;
    std::mutex            mtx;
    std::condition_variable cv;

    /// 最大バッファパケット数（デフォルト 60、setMaxSize() で変更可能）
    std::atomic<int> maxSize{60};

    void setMaxSize(int n) {
        maxSize.store(n > 1 ? n : 1, std::memory_order_relaxed);
        // 待機中スレッドを起こして上限を再評価させる
        cv.notify_all();
    }

    int getMaxSize() const {
        return maxSize.load(std::memory_order_relaxed);
    }

    /// パケットを追加する（キューが満杯なら待機）
    bool push(const RawPacket& pkt, const std::atomic<bool>& running) {
        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [this, &running]{
            return static_cast<int>(queue.size()) < maxSize.load(std::memory_order_relaxed)
                || !running.load();
        });
        if (!running.load()) return false;
        queue.push(pkt);
        cv.notify_one();
        return true;
    }

    /// パケットを取り出す（キューが空なら待機、タイムアウト付き）
    bool pop(RawPacket& out, const std::atomic<bool>& running) {
        std::unique_lock<std::mutex> lock(mtx);
        cv.wait_for(lock, std::chrono::milliseconds(20), [this, &running]{
            return !queue.empty() || !running.load();
        });
        if (queue.empty()) return false;
        out = std::move(queue.front());
        queue.pop();
        cv.notify_one();
        return true;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mtx);
        while (!queue.empty()) queue.pop();
        cv.notify_all();
    }

    void notifyAll() {
        cv.notify_all();
    }
};

// ============================================================
// Impl
// ============================================================

struct PlaybackController::Impl {
    // コールバック
    VideoFrameCallback videoCallback;
    AudioFrameCallback audioCallback;

    // コンポーネント参照
    PlaybackController::Components comp;

    // 状態
    std::atomic<bool> running{false};
    std::atomic<bool> paused{false};
    double playbackSpeed = 1.0;
    double syncTolerance = 0.005;  // デフォルト5ms

    // リアルタイム統計カウンタ（アトミック: スレッド間共有）
    std::atomic<uint64_t> droppedFrames{0};     ///< スキップされたフレーム数
    std::atomic<uint64_t> renderedFrames{0};    ///< 表示されたフレーム数
    std::atomic<double>   sumDecodeTimeMs{0.0}; ///< デコード時間合計 [ms]
    std::atomic<uint64_t> decodeCount{0};       ///< デコード回数
    std::atomic<double>   sumLatencyMs{0.0};    ///< レイテンシ合計 [ms]

    // 指数移動平均統計（α=0.1、videoLoop スレッドが更新・任意スレッドが読み出し）
    std::atomic<double>   avgDecodeTimeEma{0.0}; ///< デコード時間指数移動平均 [ms]
    std::atomic<double>   avgLatencyEma{0.0};    ///< A/Vレイテンシ指数移動平均 [ms]
    std::atomic<double>   currentFps{0.0};       ///< 1秒ウィンドウで計測した現在FPS

    // FPS 計測用（videoLoop スレッドのみアクセスするため atomic 不要）
    std::chrono::steady_clock::time_point fpsWindowStart{};
    int fpsWindowCount{0};

    // バッファリング状態フラグ（videoLoop スレッドが更新）
    std::atomic<bool> videoBuffering{false};

    // マスタークロック（音声スレッドが更新、映像スレッドが参照）
    std::atomic<double> masterClockSec{0.0};

    // EOSフラグ（Demuxerスレッドが設定）
    std::atomic<bool> eosReached{false};

    // スレッド管理
    std::thread demuxThread;   // パケット読み出しスレッド
    std::thread videoThread;   // 映像デコードスレッド
    std::thread audioThread;   // 音声デコードスレッド
    std::mutex  pauseMutex;
    std::condition_variable pauseCv;

    // パケットキュー（Demuxスレッド → デコードスレッド）
    PacketQueue videoPacketQueue;
    PacketQueue audioPacketQueue;

    // ストリームインデックス（start()時に設定）
    int videoStreamIndex = -1;
    int audioStreamIndex = -1;

    // ============================================================
    // スレッド本体
    // ============================================================

    /// Demuxスレッド：パケットを読み出して各キューへ振り分ける
    void demuxLoop();

    /// 映像スレッド本体
    void videoLoop();

    /// 音声スレッド本体
    void audioLoop();

    /// 一時停止待機ヘルパー
    void waitIfPaused();
};

// ============================================================
// Demuxスレッド
// ============================================================

void PlaybackController::Impl::demuxLoop() {
    while (running.load()) {
        waitIfPaused();
        if (!running.load()) break;

        RawPacket pkt = comp.demuxer->readNextPacket();

        if (!pkt.isValid()) {
            // EOS または読み出しエラー
            eosReached.store(true);
            // 待機中のデコードスレッドを起こす
            videoPacketQueue.notifyAll();
            audioPacketQueue.notifyAll();
            break;
        }

        // ストリームインデックスで振り分ける
        if (pkt.streamIndex == videoStreamIndex) {
            videoPacketQueue.push(pkt, running);
        } else if (pkt.streamIndex == audioStreamIndex && comp.audioDecoder) {
            audioPacketQueue.push(pkt, running);
        }
        // 未知のストリームは破棄
    }
}

// ============================================================
// 音声スレッドループ
// ============================================================

void PlaybackController::Impl::audioLoop() {
    while (running.load()) {
        waitIfPaused();
        if (!running.load()) break;

        if (!comp.audioDecoder) {
            // 音声デコーダなし → 10ms スリープしてマスタークロックを進める
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            masterClockSec.store(masterClockSec.load() + 0.010 * playbackSpeed);
            continue;
        }

        RawPacket pkt;
        bool gotPacket = audioPacketQueue.pop(pkt, running);

        if (!gotPacket) {
            // タイムアウトまたはEOS
            if (eosReached.load() && audioPacketQueue.queue.empty()) {
                break;
            }
            continue;
        }

        // 音声フレームをデコードする
        AudioFrame rawFrame = comp.audioDecoder->sendPacketAndReceiveFrame(pkt);
        if (!rawFrame.isValid()) {
            continue;
        }

        // 音声変換（サンプルレート変換等）
        AudioFrame frame = rawFrame;
        if (comp.audioProcessor) {
            AudioFrame converted = comp.audioProcessor->convert(rawFrame);
            if (converted.isValid()) {
                frame = converted;
            }
        }

        // マスタークロックを更新する
        double newClock = 0.0;
        if (comp.audioProcessor) {
            newClock = comp.audioProcessor->getMasterClockSeconds();
        }
        if (newClock <= 0.0 && frame.timeBase.den > 0 && frame.timeBase.num > 0) {
            newClock = static_cast<double>(frame.pts)
                       * frame.timeBase.num / frame.timeBase.den;
        }
        if (newClock > 0.0) {
            masterClockSec.store(newClock);
        }

        if (comp.timeline) {
            comp.timeline->updateMasterClock(masterClockSec.load());
        }

        // コールバック呼び出し
        if (audioCallback) {
            audioCallback(frame);
        }
    }
}

// ============================================================
// 映像スレッドループ
// ============================================================

void PlaybackController::Impl::videoLoop() {
    // FPS 計測ウィンドウ初期化（このスレッドのみアクセス）
    fpsWindowStart = std::chrono::steady_clock::now();
    fpsWindowCount = 0;

    while (running.load()) {
        waitIfPaused();
        if (!running.load()) break;

        RawPacket pkt;
        bool gotPacket = videoPacketQueue.pop(pkt, running);

        if (!gotPacket) {
            // タイムアウトまたはEOS → バッファリング状態をセット
            videoBuffering.store(true, std::memory_order_relaxed);
            if (eosReached.load() && videoPacketQueue.queue.empty()) {
                running.store(false);
                break;
            }
            // 10ms待機して再試行
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        // パケット取得成功 → バッファリング解除
        videoBuffering.store(false, std::memory_order_relaxed);

        // デコード時間計測開始
        const auto decodeStart = std::chrono::steady_clock::now();

        // フレームをデコードする
        VideoFrame frame = comp.videoDecoder->sendPacketAndReceiveFrame(pkt);

        // デコード時間計測終了・指数移動平均更新（α=0.1）
        const auto decodeEnd = std::chrono::steady_clock::now();
        const double decodeMsVal = std::chrono::duration<double, std::milli>(
            decodeEnd - decodeStart).count();
        const double prevDecode = avgDecodeTimeEma.load(std::memory_order_relaxed);
        avgDecodeTimeEma.store(prevDecode * 0.9 + decodeMsVal * 0.1,
                               std::memory_order_relaxed);

        // 累積統計にも加算する
        decodeCount.fetch_add(1, std::memory_order_relaxed);
        {
            double prev = sumDecodeTimeMs.load(std::memory_order_relaxed);
            sumDecodeTimeMs.store(prev + decodeMsVal, std::memory_order_relaxed);
        }

        if (!frame.isValid()) {
            continue;
        }

        // フレームをキャッシュに追加する
        if (comp.frameCache) {
            comp.frameCache->put(frame);
        }

        // PTSを秒に変換する
        double frameSec = 0.0;
        if (frame.timeBase.den > 0 && frame.timeBase.num > 0) {
            frameSec = static_cast<double>(frame.pts)
                       * frame.timeBase.num / frame.timeBase.den;
        }

        double clock = masterClockSec.load();
        double diff  = frameSec - clock;

        if (diff < -syncTolerance) {
            // 映像が音声より遅れている → フレームスキップ（ドロップカウント）
            droppedFrames.fetch_add(1, std::memory_order_relaxed);
            continue;
        }

        if (diff > 0.200) {
            // 映像が音声より 200ms 以上先行している → 待機
            std::this_thread::sleep_for(
                std::chrono::milliseconds(
                    static_cast<int>(diff * 1000.0 * 0.8)));
            continue;
        }

        // A/V レイテンシ指数移動平均更新（α=0.1）
        const double latencyMsVal = std::abs(diff) * 1000.0;
        const double prevLatency = avgLatencyEma.load(std::memory_order_relaxed);
        avgLatencyEma.store(prevLatency * 0.9 + latencyMsVal * 0.1,
                            std::memory_order_relaxed);

        // 累積レイテンシにも加算する
        {
            double prev = sumLatencyMs.load(std::memory_order_relaxed);
            sumLatencyMs.store(prev + latencyMsVal, std::memory_order_relaxed);
        }

        // FPS 計測（1秒ウィンドウ）
        ++fpsWindowCount;
        const auto nowFps = std::chrono::steady_clock::now();
        const double windowSec = std::chrono::duration<double>(
            nowFps - fpsWindowStart).count();
        if (windowSec >= 1.0) {
            currentFps.store(fpsWindowCount / windowSec, std::memory_order_relaxed);
            fpsWindowCount = 0;
            fpsWindowStart = nowFps;
        }

        // 表示フレームカウントを更新してコールバックを呼び出す
        renderedFrames.fetch_add(1, std::memory_order_relaxed);
        if (videoCallback) {
            videoCallback(frame);
        }

        // 次フレームまで軽くスリープする（CPU占有を防ぐ）
        if (diff > 0.002) {
            std::this_thread::sleep_for(
                std::chrono::microseconds(
                    static_cast<int>(diff * 900000.0)));
        }
    }
}

// ============================================================
// 一時停止ヘルパー
// ============================================================

void PlaybackController::Impl::waitIfPaused() {
    if (paused.load()) {
        std::unique_lock<std::mutex> lock(pauseMutex);
        pauseCv.wait(lock, [this]{
            return !paused.load() || !running.load();
        });
    }
}

// ============================================================
// PlaybackController 公開API実装
// ============================================================

PlaybackController::PlaybackController()
    : m_impl(std::make_unique<Impl>()) {}

PlaybackController::~PlaybackController() {
    stop();
}

void PlaybackController::setVideoCallback(VideoFrameCallback cb) {
    m_impl->videoCallback = std::move(cb);
}

void PlaybackController::setAudioCallback(AudioFrameCallback cb) {
    m_impl->audioCallback = std::move(cb);
}

bool PlaybackController::start(const Components& components) {
    // 必須コンポーネントのチェック
    if (!components.demuxer || !components.videoDecoder) {
        return false;
    }

    // 既に動いていれば停止する
    if (m_impl->running.load()) {
        stop();
    }

    m_impl->comp          = components;
    m_impl->eosReached.store(false);
    m_impl->masterClockSec.store(0.0);
    m_impl->videoBuffering.store(false);

    // ストリームインデックスを取得する
    m_impl->videoStreamIndex = components.demuxer->getDefaultVideoStreamIndex();
    m_impl->audioStreamIndex = components.demuxer->getDefaultAudioStreamIndex();

    // キューをクリアする
    m_impl->videoPacketQueue.clear();
    m_impl->audioPacketQueue.clear();

    m_impl->running.store(true);
    m_impl->paused.store(false);

    // 音声スレッド起動
    m_impl->audioThread = std::thread([this]{ m_impl->audioLoop(); });

    // 映像スレッド起動
    m_impl->videoThread = std::thread([this]{ m_impl->videoLoop(); });

    // Demuxスレッド起動（映像・音声スレッドの後に起動して安定性を確保）
    m_impl->demuxThread = std::thread([this]{ m_impl->demuxLoop(); });

    return true;
}

void PlaybackController::stop() {
    m_impl->running.store(false);
    m_impl->paused.store(false);
    m_impl->eosReached.store(true);

    // 待機中スレッドを全て起こす
    m_impl->pauseCv.notify_all();
    m_impl->videoPacketQueue.notifyAll();
    m_impl->audioPacketQueue.notifyAll();

    if (m_impl->demuxThread.joinable()) {
        m_impl->demuxThread.join();
    }
    if (m_impl->audioThread.joinable()) {
        m_impl->audioThread.join();
    }
    if (m_impl->videoThread.joinable()) {
        m_impl->videoThread.join();
    }
}

void PlaybackController::pause() {
    m_impl->paused.store(true);
}

void PlaybackController::resume() {
    {
        std::lock_guard<std::mutex> lock(m_impl->pauseMutex);
        m_impl->paused.store(false);
    }
    m_impl->pauseCv.notify_all();
}

bool PlaybackController::isPlaying() const {
    return m_impl->running.load() && !m_impl->paused.load();
}

bool PlaybackController::isPaused() const {
    return m_impl->running.load() && m_impl->paused.load();
}

PlaybackState PlaybackController::getState() const {
    if (!m_impl->running.load()) {
        // 停止中: EOS に達していれば EndOfStream、それ以外は Idle
        return m_impl->eosReached.load()
            ? PlaybackState::EndOfStream
            : PlaybackState::Idle;
    }
    if (m_impl->paused.load()) return PlaybackState::Paused;

    // バッファリング判定: videoBuffering フラグ（videoLoop スレッドが更新）
    if (m_impl->videoBuffering.load(std::memory_order_relaxed)) {
        return PlaybackState::Buffering;
    }
    return PlaybackState::Playing;
}

PlaybackState PlaybackController::getPlaybackState() const {
    // getState() の別名
    return getState();
}

RealtimeStatistics PlaybackController::getStatistics() const {
    RealtimeStatistics stats;
    stats.droppedFrames  = m_impl->droppedFrames.load(std::memory_order_relaxed);
    stats.renderedFrames = m_impl->renderedFrames.load(std::memory_order_relaxed);
    stats.totalFrames    = stats.renderedFrames; // totalFrames は renderedFrames の別名

    uint64_t cnt = m_impl->decodeCount.load(std::memory_order_relaxed);
    if (cnt > 0) {
        stats.avgDecodeTimeMs = m_impl->sumDecodeTimeMs.load(std::memory_order_relaxed) / cnt;
        stats.avgLatencyMs    = m_impl->sumLatencyMs.load(std::memory_order_relaxed) / cnt;
    }

    // 指数移動平均値が取得できている場合はそちらを優先する
    const double emaDecodeMs = m_impl->avgDecodeTimeEma.load(std::memory_order_relaxed);
    if (emaDecodeMs > 0.0) {
        stats.avgDecodeTimeMs = emaDecodeMs;
    }
    const double emaLatencyMs = m_impl->avgLatencyEma.load(std::memory_order_relaxed);
    if (emaLatencyMs > 0.0) {
        stats.avgLatencyMs = emaLatencyMs;
    }

    // FPS は 1秒ウィンドウで計測した値を使用する
    stats.currentFps = m_impl->currentFps.load(std::memory_order_relaxed);
    // ウィンドウ値が0（起動直後）の場合は累積値で補完する
    if (stats.currentFps <= 0.0) {
        double elapsed = m_impl->masterClockSec.load(std::memory_order_relaxed);
        stats.currentFps = (elapsed > 0.0)
            ? static_cast<double>(stats.renderedFrames) / elapsed
            : 0.0;
    }

    // キューサイズとキュー上限を取得する
    {
        std::lock_guard<std::mutex> lk(m_impl->videoPacketQueue.mtx);
        stats.videoQueueSize = static_cast<int>(m_impl->videoPacketQueue.queue.size());
    }
    {
        std::lock_guard<std::mutex> lk(m_impl->audioPacketQueue.mtx);
        stats.audioQueueSize = static_cast<int>(m_impl->audioPacketQueue.queue.size());
    }
    stats.videoQueueLimit = m_impl->videoPacketQueue.getMaxSize();
    stats.audioQueueLimit = m_impl->audioPacketQueue.getMaxSize();
    return stats;
}

RealtimeStatistics PlaybackController::getRealtimeStatistics() const {
    // getStatistics() の別名
    return getStatistics();
}

void PlaybackController::resetStatistics() {
    m_impl->droppedFrames.store(0, std::memory_order_relaxed);
    m_impl->renderedFrames.store(0, std::memory_order_relaxed);
    m_impl->sumDecodeTimeMs.store(0.0, std::memory_order_relaxed);
    m_impl->decodeCount.store(0, std::memory_order_relaxed);
    m_impl->sumLatencyMs.store(0.0, std::memory_order_relaxed);
    m_impl->avgDecodeTimeEma.store(0.0, std::memory_order_relaxed);
    m_impl->avgLatencyEma.store(0.0, std::memory_order_relaxed);
    m_impl->currentFps.store(0.0, std::memory_order_relaxed);
    // fpsWindowCount / fpsWindowStart は videoLoop スレッドのみがアクセスするため
    // ここでは初期化しない（次の start() 呼び出し時に videoLoop() 冒頭で初期化される）
}

void PlaybackController::resetRealtimeStatistics() {
    // resetStatistics() の別名
    resetStatistics();
}

void PlaybackController::setFrameQueueLimit(int maxVideoPackets, int maxAudioPackets) {
    if (maxVideoPackets < 1) return;
    m_impl->videoPacketQueue.setMaxSize(maxVideoPackets);
    m_impl->audioPacketQueue.setMaxSize(
        maxAudioPackets < 1 ? maxVideoPackets : maxAudioPackets);
}

void PlaybackController::setVideoQueueLimit(int maxPackets) {
    if (maxPackets >= 1) {
        m_impl->videoPacketQueue.setMaxSize(maxPackets);
    }
}

void PlaybackController::setAudioQueueLimit(int maxPackets) {
    if (maxPackets >= 1) {
        m_impl->audioPacketQueue.setMaxSize(maxPackets);
    }
}

int PlaybackController::getVideoQueueLimit() const {
    return m_impl->videoPacketQueue.getMaxSize();
}

int PlaybackController::getAudioQueueLimit() const {
    return m_impl->audioPacketQueue.getMaxSize();
}

void PlaybackController::setPlaybackSpeed(double speed) {
    if (speed > 0.0) {
        m_impl->playbackSpeed = speed;
    }
}

double PlaybackController::getPlaybackPositionSeconds() const {
    return m_impl->masterClockSec.load();
}

int64_t PlaybackController::getPlaybackPositionPts() const {
    // 秒をPTSに変換（映像タイムベース 1/90000 を仮定）
    return static_cast<int64_t>(m_impl->masterClockSec.load() * 90000.0);
}

void PlaybackController::setSyncTolerance(double toleranceSec) {
    if (toleranceSec >= 0.001) {
        m_impl->syncTolerance = toleranceSec;
    }
}

} // namespace pbve
