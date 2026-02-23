/**
 * @file LatencyCompensator.h
 * @brief 音声レイテンシ補正（ASIO/AudioUnit等の外部デバイス同期用）
 *
 * 音声出力デバイスのバッファレイテンシを補正し、
 * 映像と音声の実際の出力タイミングを一致させる。
 */

#pragma once

#include "Types.h"
#include <memory>

namespace pbve {

/**
 * @class LatencyCompensator
 * @brief 音声出力レイテンシ補正クラス
 *
 * ## 使用例
 * ```cpp
 * pbve::LatencyCompensator comp;
 * comp.setAudioLatency(512);   // ASIOバッファサイズ512サンプル
 * comp.setSampleRate(48000);
 *
 * // 補正後の映像PTS取得
 * int64_t adjustedPts = comp.compensateVideoPts(rawPts, videoTimeBase);
 * ```
 */
class LatencyCompensator {
public:
    LatencyCompensator();
    ~LatencyCompensator();

    LatencyCompensator(const LatencyCompensator&) = delete;
    LatencyCompensator& operator=(const LatencyCompensator&) = delete;

    /**
     * @brief 音声出力レイテンシをサンプル数で設定する
     * @param samples レイテンシ量（サンプル数）
     *        例: ASIO 512サンプル、CoreAudio 256サンプル
     *        正の値 = 映像を遅らせる（音声が先に出る）
     *        負の値 = 映像を早める
     */
    void setAudioLatencySamples(int64_t samples);

    /**
     * @brief 現在設定されている音声レイテンシ（サンプル数）を返す
     */
    int64_t getAudioLatencySamples() const;

    /**
     * @brief サンプルレートを設定する（補正量の秒換算に使用）
     * @param sampleRate 音声サンプルレート [Hz]（デフォルト: 44100）
     */
    void setSampleRate(int sampleRate);

    /**
     * @brief レイテンシを秒単位で返す
     * @return レイテンシ [秒]
     */
    double getLatencySeconds() const;

    /**
     * @brief 映像PTSをレイテンシ補正する
     *
     * 音声レイテンシ分だけ映像の表示タイミングを調整する。
     * 正のレイテンシ = 映像を遅らせる（PTSを大きくする）
     *
     * @param videoPts    元の映像PTS
     * @param videoTimeBase 映像タイムベース
     * @return 補正後の映像PTS
     */
    int64_t compensateVideoPts(int64_t videoPts, const TimeBase& videoTimeBase) const;

    /**
     * @brief 音声PTSを補正なし（そのまま）で返す
     * @note 音声はマスタークロックなので補正しない
     */
    int64_t getAudioPts(int64_t audioPts) const;

    /**
     * @brief 補正設定をリセットする（レイテンシ = 0）
     */
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
