/**
 * @file KeyframeEngine.h
 * @brief キーフレームアニメーションエンジン
 *
 * クリップの各プロパティ（位置・スケール・回転・不透明度など）に対して
 * 複数のキーフレームを登録し、任意の時刻での補間値を評価するエンジン。
 *
 * 補間タイプ:
 *  - Linear  : 線形補間
 *  - Bezier  : 3次ベジェ補間（制御点ハンドル使用）
 *  - Hold    : ステップ（前値保持）
 *  - EaseIn  : イーズイン（t^2 加速）
 *  - EaseOut : イーズアウト（1-(1-t)^2 減速）
 */
#pragma once
#include "Timeline.h"
#include <vector>
#include <map>
#include <memory>

namespace pbve {

/**
 * @class KeyframeEngine
 * @brief クリップアニメーションのキーフレーム補間エンジン
 *
 * 登録されたキーフレームカーブを補間して、
 * 任意の時刻でのプロパティ値を評価する。
 *
 * ストレージ:
 *   map<ClipId, map<ClipProperty, vector<KeyframePoint>>>
 *   - vector<KeyframePoint> は常に timePts 昇順でソートされた状態を保持する。
 *
 * スレッドセーフ: 内部状態の変更は外部のスレッド制御に委ねる
 *   （EditTimeline 側の mutex で保護されることを想定）。
 */
class KeyframeEngine {
public:
    KeyframeEngine();
    ~KeyframeEngine();

    /// コピー禁止（内部マップの整合性を保つため）
    KeyframeEngine(const KeyframeEngine&) = delete;
    KeyframeEngine& operator=(const KeyframeEngine&) = delete;

    // ============================================================
    // キーフレーム管理
    // ============================================================

    /**
     * @brief キーフレームを追加する
     *
     * 同じ clipId / property / timePts のキーフレームが既に存在する場合は
     * 値・補間タイプ・制御点ハンドルを上書き更新する。
     * 追加後、timePts 昇順を維持するように並び替える。
     *
     * @param clipId   対象クリップID
     * @param property 対象プロパティ
     * @param kf       追加するキーフレーム点
     */
    void addKeyframe(ClipId clipId, ClipProperty property, const KeyframePoint& kf);

    /**
     * @brief キーフレームを削除する
     *
     * @param clipId   対象クリップID
     * @param property 対象プロパティ
     * @param timePts  削除するキーフレームの PTS
     * @return 削除成功なら true、存在しない場合は false
     */
    bool removeKeyframe(ClipId clipId, ClipProperty property, int64_t timePts);

    /**
     * @brief キーフレームリストを取得する（PTS昇順）
     *
     * @param clipId   対象クリップID
     * @param property 対象プロパティ
     * @return PTS 昇順にソートされた KeyframePoint の vector
     *         （キーフレームなしの場合は空の vector）
     */
    std::vector<KeyframePoint> getKeyframes(ClipId clipId, ClipProperty property) const;

    /**
     * @brief 指定クリップの全キーフレームをクリアする
     *
     * クリップ削除時に呼び出し、メモリを解放する。
     *
     * @param clipId 削除対象クリップID
     */
    void clearClip(ClipId clipId);

    /**
     * @brief 全クリップ・全プロパティのキーフレームをクリアする
     */
    void clearAll();

    // ============================================================
    // 評価
    // ============================================================

    /**
     * @brief 指定時刻でプロパティ値を補間評価する
     *
     * 補間ロジック:
     *  - キーフレーム 0 個 → defaultValue を返す
     *  - キーフレーム 1 個 → その値を返す
     *  - timePts が最初の KF 以前 → 最初の値を返す（クランプ）
     *  - timePts が最後の KF 以降 → 最後の値を返す（クランプ）
     *  - 2 KF 間 → 前 KF の interp タイプで補間
     *
     * @param clipId       対象クリップID
     * @param property     対象プロパティ
     * @param timePts      評価時刻 [PTS]
     * @param defaultValue キーフレームなし時のデフォルト値
     * @return 補間済み値
     */
    float evaluate(ClipId clipId, ClipProperty property,
                   int64_t timePts, float defaultValue = 0.0f) const;

    /**
     * @brief 指定クリップの指定プロパティにキーフレームが存在するか
     *
     * @param clipId   対象クリップID
     * @param property 対象プロパティ
     * @return キーフレームが1つ以上存在すれば true
     */
    bool hasKeyframes(ClipId clipId, ClipProperty property) const;

private:
    /// PIMPL イディオムによる実装隠蔽
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
