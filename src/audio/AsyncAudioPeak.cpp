/**
 * @file AsyncAudioPeak.cpp
 * @brief 非同期音声波形ピーク解析実装
 *
 * AudioPeakData の構造:
 *   peak[ch][band], rms[ch][band] — 2次元配列（チャンネル × バンド数）
 *
 * Demuxer/AudioDecoder の正しい使い方:
 *   - シーク: demuxer.seekToPts(streamIndex, pts)
 *   - デコード: decoder.sendPacketAndReceiveFrame(packet) + decoder.drain()
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/AsyncAudioPeak.h"
#include "pbVideoEngine/Demuxer.h"
#include "pbVideoEngine/Decoder.h"

#include <thread>
#include <mutex>
#include <atomic>
#include <map>
#include <deque>
#include <cmath>
#include <algorithm>

namespace pbve {

// ============================================================
// キャッシュキー
// ============================================================

/// キャッシュの識別キー（ファイルパス + 解析範囲 + バンド数）
struct PeakCacheKey {
    std::string filePath;
    double      startSec;
    double      endSec;
    int         numBands;

    bool operator<(const PeakCacheKey& o) const {
        if (filePath != o.filePath) return filePath < o.filePath;
        if (startSec != o.startSec) return startSec < o.startSec;
        if (endSec   != o.endSec)   return endSec   < o.endSec;
        return numBands < o.numBands;
    }
};

// ============================================================
// Impl（PIMPLイディオム）
// ============================================================

struct AsyncAudioPeakAnalyzer::Impl {
    // バックグラウンドスレッド管理
    std::thread           worker;
    std::atomic<bool>     running{false};
    std::atomic<bool>     cancelFlag{false};
    std::atomic<double>   progress{0.0};

    // キャッシュ（cacheMutex で保護）
    mutable std::mutex                        cacheMutex;
    std::map<PeakCacheKey, AudioPeakData>     cache;
    std::deque<PeakCacheKey>                  cacheOrder;  ///< LRU管理用キュー
    int                                       maxCacheEntries = 32;

    /**
     * @brief キャッシュにエントリを追加する（LRU eviction付き）
     */
    void addToCache(const PeakCacheKey& key, const AudioPeakData& data) {
        std::lock_guard<std::mutex> lock(cacheMutex);
        // 既存エントリの更新（順序は変えない）
        auto it = cache.find(key);
        if (it != cache.end()) {
            it->second = data;
            return;
        }
        // 容量超過時は最古エントリを削除する
        while (static_cast<int>(cache.size()) >= maxCacheEntries && !cacheOrder.empty()) {
            cache.erase(cacheOrder.front());
            cacheOrder.pop_front();
        }
        cache[key] = data;
        cacheOrder.push_back(key);
    }

    /**
     * @brief キャッシュからエントリを検索する
     */
    std::optional<AudioPeakData> findCache(const PeakCacheKey& key) const {
        std::lock_guard<std::mutex> lock(cacheMutex);
        auto it = cache.find(key);
        if (it != cache.end()) return it->second;
        return std::nullopt;
    }

    /**
     * @brief AudioFrame のサンプルデータをバンドバッファに積算する
     *
     * @param frame       デコード済みオーディオフレーム
     * @param bandIdx     積算先バンドインデックス
     * @param channels    チャンネル数
     * @param peakAccum   ピーク値積算バッファ [ch][band]
     * @param rmsAccum    RMS二乗和積算バッファ [ch][band]
     * @param rmsCounts   RMSサンプル数カウンタ [ch][band]
     */
    static void accumulateSamples(
        const AudioFrame& frame,
        int bandIdx,
        int channels,
        std::vector<std::vector<float>>& peakAccum,
        std::vector<std::vector<float>>& rmsAccum,
        std::vector<std::vector<int>>&   rmsCounts)
    {
        if (frame.numSamples <= 0) return;

        // S16 インターリーブ
        if (frame.format == SampleFormat::S16
            && !frame.data.empty()
            && frame.data[0].size() >= 2)
        {
            const int16_t* samples = reinterpret_cast<const int16_t*>(
                frame.data[0].data());
            const int total = frame.numSamples * channels;
            for (int i = 0; i < total; ++i) {
                const int ch = i % channels;
                const float v = static_cast<float>(samples[i]) / 32768.0f;
                const float a = std::fabs(v);
                if (a > peakAccum[ch][bandIdx]) peakAccum[ch][bandIdx] = a;
                rmsAccum[ch][bandIdx] += v * v;
            }
            for (int ch = 0; ch < channels; ++ch) {
                rmsCounts[ch][bandIdx] += frame.numSamples;
            }
        }
        // S16P 平面形式
        else if (frame.format == SampleFormat::S16P
                 && static_cast<int>(frame.data.size()) >= channels)
        {
            for (int ch = 0; ch < channels; ++ch) {
                if (frame.data[ch].size() < 2) continue;
                const int16_t* p = reinterpret_cast<const int16_t*>(
                    frame.data[ch].data());
                float rmsSum = 0.0f;
                for (int s = 0; s < frame.numSamples; ++s) {
                    const float v = static_cast<float>(p[s]) / 32768.0f;
                    const float a = std::fabs(v);
                    if (a > peakAccum[ch][bandIdx]) peakAccum[ch][bandIdx] = a;
                    rmsSum += v * v;
                }
                rmsAccum[ch][bandIdx]  += rmsSum;
                rmsCounts[ch][bandIdx] += frame.numSamples;
            }
        }
        // FLTP 平面形式（32bit float）
        else if (frame.format == SampleFormat::FLTP
                 && static_cast<int>(frame.data.size()) >= channels)
        {
            for (int ch = 0; ch < channels; ++ch) {
                if (frame.data[ch].size() < 4) continue;
                const float* p = reinterpret_cast<const float*>(
                    frame.data[ch].data());
                float rmsSum = 0.0f;
                for (int s = 0; s < frame.numSamples; ++s) {
                    const float v = p[s];
                    const float a = std::fabs(v);
                    if (a > peakAccum[ch][bandIdx]) peakAccum[ch][bandIdx] = a;
                    rmsSum += v * v;
                }
                rmsAccum[ch][bandIdx]  += rmsSum;
                rmsCounts[ch][bandIdx] += frame.numSamples;
            }
        }
        // FLT インターリーブ（32bit float）
        else if (frame.format == SampleFormat::FLT
                 && !frame.data.empty())
        {
            const float* samples = reinterpret_cast<const float*>(
                frame.data[0].data());
            const int total = frame.numSamples * channels;
            for (int i = 0; i < total; ++i) {
                const int ch = i % channels;
                const float v = samples[i];
                const float a = std::fabs(v);
                if (a > peakAccum[ch][bandIdx]) peakAccum[ch][bandIdx] = a;
                rmsAccum[ch][bandIdx] += v * v;
            }
            for (int ch = 0; ch < channels; ++ch) {
                rmsCounts[ch][bandIdx] += frame.numSamples;
            }
        }
        // その他のフォーマットは現バージョンではスキップする
    }

    /**
     * @brief 解析ワーカー本体（バックグラウンドスレッドで実行される）
     */
    void runAnalysis(const std::string& filePath,
                     double startSec, double endSec, int numBands,
                     AudioPeakCallback callback);
};

// ============================================================
// 解析ワーカー本体
// ============================================================

void AsyncAudioPeakAnalyzer::Impl::runAnalysis(
        const std::string& filePath,
        double startSec, double endSec, int numBands,
        AudioPeakCallback callback)
{
    progress.store(0.0);

    // --- Demuxer を開く ---
    Demuxer demuxer;
    if (!demuxer.open(filePath)) {
        if (callback) callback({}, false);
        running.store(false);
        return;
    }

    auto info = demuxer.getStreamInfo();
    if (info.audioStreams.empty()) {
        if (callback) callback({}, false);
        running.store(false);
        return;
    }

    const auto& audioStream = info.audioStreams[0];
    const int audioStreamIndex = audioStream.streamIndex;
    const int channels = audioStream.channels > 0 ? audioStream.channels : 1;

    // --- AudioDecoder を初期化する ---
    AudioDecoder decoder;
    if (!decoder.init(audioStream)) {
        if (callback) callback({}, false);
        running.store(false);
        return;
    }

    // endSec が 0 以下ならストリームの末尾まで解析する
    if (endSec <= 0.0) {
        if (audioStream.timeBase.den > 0 && audioStream.timeBase.num > 0
            && audioStream.durationPts > 0)
        {
            endSec = static_cast<double>(audioStream.durationPts)
                     * audioStream.timeBase.num / audioStream.timeBase.den;
        }
        // それでも 0 なら StreamInfo の durationSec を使う
        if (endSec <= 0.0) endSec = info.durationSec;
    }
    const double duration = endSec - startSec;
    if (duration <= 0.0) {
        if (callback) callback({}, false);
        running.store(false);
        return;
    }

    // startSec へシーク（Demuxer::seekToPts を使う）
    if (startSec > 0.0
        && audioStream.timeBase.den > 0
        && audioStream.timeBase.num > 0)
    {
        int64_t seekPts = static_cast<int64_t>(
            startSec * audioStream.timeBase.den / audioStream.timeBase.num);
        demuxer.seekToPts(audioStreamIndex, seekPts);
        decoder.flush();  // シーク後はデコーダのバッファをフラッシュする
    }

    // バンドごとのピーク / RMS 積算バッファを確保する
    // AudioPeakData は peak[channels][numBands] の2次元構造
    std::vector<std::vector<float>> peakAccum(channels, std::vector<float>(numBands, 0.0f));
    std::vector<std::vector<float>> rmsAccum(channels,  std::vector<float>(numBands, 0.0f));
    std::vector<std::vector<int>>   rmsCounts(channels, std::vector<int>(numBands, 0));

    const double bandDuration = duration / numBands;

    // --- パケット読み出し → デコード → 積算ループ ---
    while (!cancelFlag.load()) {
        RawPacket packet = demuxer.readNextPacket();

        // EOS（ストリーム終端）
        if (!packet.isValid()) {
            // ドレイン処理：デコーダに残っているフレームを取り出す
            while (!cancelFlag.load()) {
                AudioFrame drainFrame = decoder.drain();
                if (!drainFrame.isValid()) break;

                double frameSec = drainFrame.presentationTimeSec();
                if (frameSec >= endSec) break;
                if (frameSec < startSec) continue;

                double prog = (frameSec - startSec) / duration;
                progress.store(std::min(prog, 1.0));

                int bandIdx = static_cast<int>((frameSec - startSec) / bandDuration);
                bandIdx = std::max(0, std::min(bandIdx, numBands - 1));

                accumulateSamples(drainFrame, bandIdx, channels,
                                  peakAccum, rmsAccum, rmsCounts);
            }
            break;
        }

        // 音声ストリーム以外のパケットはスキップする
        if (packet.streamIndex != audioStreamIndex) continue;

        // PTSを秒に変換して範囲チェックする
        double packetSec = 0.0;
        if (packet.timeBase.den > 0 && packet.timeBase.num > 0) {
            packetSec = static_cast<double>(packet.pts)
                        * packet.timeBase.num / packet.timeBase.den;
        }
        if (packetSec >= endSec) break;

        // デコードしてフレームを受け取る
        AudioFrame frame = decoder.sendPacketAndReceiveFrame(packet);
        if (!frame.isValid()) continue;

        double frameSec = frame.presentationTimeSec();
        if (frameSec >= endSec) break;
        if (frameSec < startSec) continue;

        // 進捗を更新する（0.0〜1.0）
        double prog = (frameSec - startSec) / duration;
        progress.store(std::min(prog, 1.0));

        // バンドインデックスを計算する
        int bandIdx = static_cast<int>((frameSec - startSec) / bandDuration);
        bandIdx = std::max(0, std::min(bandIdx, numBands - 1));

        // サンプルをバンドバッファに積算する
        accumulateSamples(frame, bandIdx, channels, peakAccum, rmsAccum, rmsCounts);
    }

    // キャンセルされた場合はコールバックを呼ばずに終了する
    if (cancelFlag.load()) {
        running.store(false);
        return;
    }

    // AudioPeakData を構築する（peak[channels][numBands] / rms[channels][numBands] 形式）
    AudioPeakData result;
    result.channels = channels;
    result.numBands = numBands;
    result.startSec = startSec;
    result.endSec   = endSec;

    result.peak.resize(channels, std::vector<float>(numBands, 0.0f));
    result.rms.resize(channels,  std::vector<float>(numBands, 0.0f));

    for (int ch = 0; ch < channels; ++ch) {
        for (int b = 0; b < numBands; ++b) {
            result.peak[ch][b] = peakAccum[ch][b];
            result.rms[ch][b]  = (rmsCounts[ch][b] > 0)
                ? std::sqrt(rmsAccum[ch][b] / static_cast<float>(rmsCounts[ch][b]))
                : 0.0f;
        }
    }

    progress.store(1.0);

    // 結果をキャッシュに登録する
    PeakCacheKey key{filePath, startSec, endSec, numBands};
    addToCache(key, result);

    // 完了コールバックを呼び出す
    if (callback) callback(result, true);
    running.store(false);
}

// ============================================================
// 公開 API 実装
// ============================================================

AsyncAudioPeakAnalyzer::AsyncAudioPeakAnalyzer()
    : m_impl(std::make_unique<Impl>()) {}

AsyncAudioPeakAnalyzer::~AsyncAudioPeakAnalyzer() {
    // デストラクタでキャンセルしてスレッドを待機する
    cancel();
    if (m_impl->worker.joinable()) {
        m_impl->worker.join();
    }
}

void AsyncAudioPeakAnalyzer::analyze(const std::string& filePath,
                                      double startSec,
                                      double endSec,
                                      int numBands,
                                      AudioPeakCallback callback)
{
    // キャッシュヒット確認：ヒットした場合は即時（同スレッドで）コールバックを呼ぶ
    PeakCacheKey key{filePath, startSec, endSec, numBands};
    auto cached = m_impl->findCache(key);
    if (cached.has_value()) {
        if (callback) callback(cached.value(), true);
        return;
    }

    // 実行中の解析をキャンセルして完了を待つ
    cancel();
    if (m_impl->worker.joinable()) {
        m_impl->worker.join();
    }

    m_impl->cancelFlag.store(false);
    m_impl->running.store(true);

    // バックグラウンドスレッドで解析を開始する
    m_impl->worker = std::thread([this, filePath, startSec, endSec, numBands, callback]() {
        m_impl->runAnalysis(filePath, startSec, endSec, numBands, callback);
    });
}

void AsyncAudioPeakAnalyzer::cancel() {
    m_impl->cancelFlag.store(true);
}

bool AsyncAudioPeakAnalyzer::isRunning() const {
    return m_impl->running.load();
}

double AsyncAudioPeakAnalyzer::getProgress() const {
    return m_impl->progress.load();
}

std::optional<AudioPeakData> AsyncAudioPeakAnalyzer::getCached(
        const std::string& filePath,
        double startSec, double endSec, int numBands) const
{
    PeakCacheKey key{filePath, startSec, endSec, numBands};
    return m_impl->findCache(key);
}

void AsyncAudioPeakAnalyzer::clearCache() {
    std::lock_guard<std::mutex> lock(m_impl->cacheMutex);
    m_impl->cache.clear();
    m_impl->cacheOrder.clear();
}

void AsyncAudioPeakAnalyzer::setMaxCacheEntries(int maxEntries) {
    if (maxEntries > 0) {
        m_impl->maxCacheEntries = maxEntries;
    }
}

} // namespace pbve
