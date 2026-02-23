/**
 * @file AsyncAudioPeak.h
 * @brief 非同期音声波形ピーク解析（DAW波形表示用）
 *
 * getAudioPeaks() のブロッキング問題を解決する非同期版。
 * バックグラウンドスレッドで波形解析を行い、完了時にコールバックで通知する。
 * 解析結果はキャッシュされ、同一範囲の再解析を回避する。
 */

#pragma once

#include "Types.h"
#include <memory>
#include <functional>
#include <optional>
#include <string>

namespace pbve {

/// 波形解析完了コールバック
using AudioPeakCallback = std::function<void(const AudioPeakData& data, bool success)>;

/**
 * @class AsyncAudioPeakAnalyzer
 * @brief 非同期・キャッシュ付き音声ピーク解析クラス
 *
 * ## 設計方針
 * - バックグラウンドスレッドで Demuxer + AudioDecoder を内部生成して解析する
 * - 同一ファイル・同一範囲の結果はメモリキャッシュで高速返却する
 * - 解析中のキャンセルに対応する
 *
 * ## 使用例
 * ```cpp
 * AsyncAudioPeakAnalyzer analyzer;
 *
 * // 非同期で解析開始
 * analyzer.analyze("/path/to/audio.mp4", 0.0, 60.0, 512,
 *     [](const AudioPeakData& data, bool ok) {
 *         if (ok) renderWaveform(data);
 *     });
 *
 * // キャッシュヒットなら即時取得
 * auto cached = analyzer.getCached("/path/to/audio.mp4", 0.0, 60.0, 512);
 * if (cached.has_value()) { ... }
 * ```
 */
class AsyncAudioPeakAnalyzer {
public:
    AsyncAudioPeakAnalyzer();
    ~AsyncAudioPeakAnalyzer();

    AsyncAudioPeakAnalyzer(const AsyncAudioPeakAnalyzer&) = delete;
    AsyncAudioPeakAnalyzer& operator=(const AsyncAudioPeakAnalyzer&) = delete;

    // ============================================================
    // 非同期解析
    // ============================================================

    /**
     * @brief バックグラウンドで音声ピーク解析を開始する
     *
     * 既に解析中の場合は現在の解析をキャンセルして新しい解析を開始する。
     * キャッシュヒット時はコールバックを即時（同スレッドで）呼び出す。
     *
     * @param filePath  解析対象ファイルパス
     * @param startSec  解析開始時刻[秒]
     * @param endSec    解析終了時刻[秒]（0 = ファイル末尾まで）
     * @param numBands  時間軸分割数（デフォルト: 512）
     * @param callback  解析完了コールバック
     */
    void analyze(const std::string& filePath,
                 double startSec,
                 double endSec,
                 int numBands,
                 AudioPeakCallback callback);

    /**
     * @brief 解析を非同期でキャンセルする
     * コールバックは呼ばれない。
     */
    void cancel();

    /**
     * @brief 現在解析中か否か
     */
    bool isRunning() const;

    /**
     * @brief 現在の解析進捗を返す（0.0〜1.0）
     */
    double getProgress() const;

    // ============================================================
    // キャッシュ操作
    // ============================================================

    /**
     * @brief キャッシュから結果を取得する（ノンブロッキング）
     * @return キャッシュヒット時は AudioPeakData、ミス時は nullopt
     */
    std::optional<AudioPeakData> getCached(const std::string& filePath,
                                            double startSec,
                                            double endSec,
                                            int numBands) const;

    /**
     * @brief キャッシュを全クリアする
     */
    void clearCache();

    /**
     * @brief キャッシュの最大エントリ数を設定する（デフォルト: 32）
     * @param maxEntries 最大エントリ数
     */
    void setMaxCacheEntries(int maxEntries);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
