/**
 * @file AudioProcessor.h
 * @brief 音声処理（サンプルレート変換・ビット深度変換・チャンネルリマップ）
 *
 * 責務:
 *  - ネイティブAPIを使ったサンプルレート変換
 *  - ビット深度変換（8/16/24/32bit int, 32/64bit float）
 *  - チャンネルリマップ（最大64ch対応）
 *  - インターリーブ ⇔ 平面形式変換
 *  - Audioマスタークロックとして動画PTSとの同期基準を提供
 */

#pragma once

#include "Types.h"
#include <memory>

namespace pbve {

/**
 * @struct AudioConvertParams
 * @brief 音声変換パラメータ
 */
struct AudioConvertParams {
    int srcSampleRate = 0;
    int dstSampleRate = 0;
    int srcChannels = 0;
    int dstChannels = 0;
    uint64_t srcChannelLayout = 0;
    uint64_t dstChannelLayout = 0;
    SampleFormat srcFormat = SampleFormat::None;
    SampleFormat dstFormat = SampleFormat::None;
};

/**
 * @class AudioProcessor
 * @brief ネイティブAPIベースの音声変換プロセッサ
 *
 * ## 対応変換
 *  - サンプルレート: 8000Hz〜192000Hz（任意）
 *  - チャンネル数: 1〜64ch
 *  - ビット深度: U8/S16/S32/FLT/DBL（インターリーブ・平面両対応）
 *  - インターリーブ ⇔ 平面相互変換
 */
class AudioProcessor {
public:
    AudioProcessor();
    ~AudioProcessor();

    AudioProcessor(const AudioProcessor&) = delete;
    AudioProcessor& operator=(const AudioProcessor&) = delete;

    /**
     * @brief 変換コンテキストを初期化する
     * @param params 変換パラメータ
     * @return 成功=true
     */
    bool init(const AudioConvertParams& params);

    /**
     * @brief 音声フレームを変換する
     * @param input 入力AudioFrame
     * @return 変換済みAudioFrame
     */
    AudioFrame convert(const AudioFrame& input);

    /**
     * @brief 残留サンプルをフラッシュする（EOS時）
     * @return 変換済みAudioFrame（残留なし時はisValid()==false）
     */
    AudioFrame flush();

    /**
     * @brief マスタークロック用：現在の音声PTSを取得する
     * @return 最後に処理した音声フレームのPTS[秒]
     */
    double getMasterClockSeconds() const;

    /**
     * @brief 変換コンテキストをリセットする（シーク後に呼ぶ）
     */
    void reset();

    void close();
    PbveError getLastError() const;

    // ============================================================
    // タイムストレッチ（WSOLA 統合）
    // ============================================================

    /**
     * @brief タイムストレッチ比率を設定する
     * @param ratio          1.0=等速、0.5=半速、2.0=倍速
     * @param preservePitch  true=WSOLA（ピッチ保持）、false=単純リサンプル
     */
    void setTimeStretch(double ratio, bool preservePitch = true);

    /**
     * @brief タイムストレッチ済み変換フレームを返す
     *
     * 内部で convert() を呼んだ後、WSOLAProcessor に通す。
     * ratio が 1.0 に近い場合はストレッチをスキップする。
     */
    AudioFrame convertWithStretch(const AudioFrame& input);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
