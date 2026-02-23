/**
 * @file WSOLAProcessor.h
 * @brief WSOLA（Waveform Similarity Overlap-Add）音声タイムストレッチ
 *
 * ピッチを保持したままテンポを変更する。
 * 低レイテンシ・純粋C++実装。依存ライブラリ不要。
 */
#pragma once
#include "Types.h"
#include <vector>
#include <memory>

namespace pbve {

/**
 * @class WSOLAProcessor
 * @brief WSOLA ベースのオーディオタイムストレッチ
 *
 * 使い方:
 * 1. init(sampleRate, channels)
 * 2. setRatio(ratio, preservePitch)
 * 3. process(inputFrame) で変換済み AudioFrame を取得
 *
 * スレッドセーフ: 呼び出し元でロックすること（本クラス内部にロックなし）
 */
class WSOLAProcessor {
public:
    WSOLAProcessor();
    ~WSOLAProcessor();

    // コピー禁止
    WSOLAProcessor(const WSOLAProcessor&) = delete;
    WSOLAProcessor& operator=(const WSOLAProcessor&) = delete;

    /**
     * @brief 初期化する
     * @param sampleRate サンプルレート [Hz]
     * @param channels   チャンネル数（1〜8）
     * @return 成功なら true
     */
    bool init(int sampleRate, int channels);

    /**
     * @brief タイムストレッチ比率を設定する
     * @param ratio          変換比率（1.0=等速、0.5=半速、2.0=倍速）
     * @param preservePitch  true=ピッチ保持（WSOLA）、false=単純リサンプル
     */
    void setRatio(double ratio, bool preservePitch = true);

    /**
     * @brief 音声フレームを処理する
     *
     * 入力フレームを内部バッファに蓄積し、出力バッファが FRAME_SIZE 以上に
     * なった時点で AudioFrame を返す。溜まっていない場合は isValid()==false。
     *
     * @param input 入力 AudioFrame（S16 インターリーブ推奨）
     * @return ストレッチ済み AudioFrame（バッファ不足時は空フレーム）
     */
    AudioFrame process(const AudioFrame& input);

    /**
     * @brief 残バッファをフラッシュする（EOS 時）
     * @return 残余サンプルを含む AudioFrame（なければ空）
     */
    AudioFrame flush();

    /**
     * @brief 状態をリセットする（シーク後に呼ぶ）
     */
    void reset();

    /** @brief 現在の変換比率を返す */
    double getRatio() const;

    /** @brief ピッチ保持モードかどうかを返す */
    bool isPreservePitch() const;

    // 内部実装構造体（.cpp内のフリー関数からもアクセス可能にするため公開宣言）
    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
