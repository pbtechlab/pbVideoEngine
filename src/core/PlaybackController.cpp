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

namespace pbve {

// ============================================================
// パケットキュー（映像・音声を分離バッファリング）
// ============================================================

/// スレッドセーフなパケットキュー
struct PacketQueue {
    std::queue<RawPacket> queue;
    std::mutex            mtx;
    std::condition_variable cv;

    /// 最大バッファパケット数（メモリ過多防止）
    static constexpr int kMaxSize = 60;

    /// パケットを追加する（キューが満杯なら待機）
    bool push(const RawPacket& pkt, const std::atomic<bool>& running) {
        std::unique_lock<std::mutex> lock(mtx);
        cv.wait(lock, [this, &running]{
            return static_cast<int>(queue.size()) < kMaxSize || !running.load();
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
    while (running.load()) {
        waitIfPaused();
        if (!running.load()) break;

        RawPacket pkt;
        bool gotPacket = videoPacketQueue.pop(pkt, running);

        if (!gotPacket) {
            // タイムアウトまたはEOS
            if (eosReached.load() && videoPacketQueue.queue.empty()) {
                running.store(false);
                break;
            }
            // 10ms待機して再試行
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        // フレームをデコードする
        VideoFrame frame = comp.videoDecoder->sendPacketAndReceiveFrame(pkt);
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
            // 映像が音声より遅れている → フレームスキップ
            continue;
        }

        if (diff > 0.200) {
            // 映像が音声より 200ms 以上先行している → 待機
            std::this_thread::sleep_for(
                std::chrono::milliseconds(
                    static_cast<int>(diff * 1000.0 * 0.8)));
            continue;
        }

        // 同期範囲内 → コールバック呼び出し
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
