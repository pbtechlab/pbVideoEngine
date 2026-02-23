/**
 * @file KeyframeEngine.cpp
 * @brief キーフレームアニメーションエンジン実装
 *
 * KeyframeEngine の完全な実装。
 * ストレージ: map<ClipId, map<ClipProperty, vector<KeyframePoint>>>
 * vector<KeyframePoint> は常に timePts 昇順ソートを維持する。
 *
 * 補間タイプ別ロジック:
 *  - Hold    : 前 KF の値をそのまま返す（ステップ関数）
 *  - Linear  : t に対して線形補間
 *  - EaseIn  : t^2 でイーズイン
 *  - EaseOut : 1-(1-t)^2 でイーズアウト
 *  - Bezier  : 3次ベジェ（handleOut/handleIn 使用）
 */
#include "pbVideoEngine/KeyframeEngine.h"
#include <algorithm>
#include <cmath>
#include <cassert>

namespace pbve {

// ============================================================
// 内部ユーティリティ
// ============================================================
namespace {

/**
 * @brief 線形補間
 * @param a 開始値
 * @param b 終了値
 * @param t 補間係数（0.0〜1.0）
 */
inline float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

/**
 * @brief 3次ベジェ補間（値軸のみ）
 *
 * P0 = kfA.value
 * P3 = kfB.value
 * P1 = kfA.value + kfA.handleOutY  （kfA の出口制御点の値）
 * P2 = kfB.value + kfB.handleInY   （kfB の入口制御点の値）
 *
 * ベジェ式: B(t) = (1-t)^3*P0 + 3*(1-t)^2*t*P1 + 3*(1-t)*t^2*P2 + t^3*P3
 *
 * @param p0  開始値（kfA.value）
 * @param p3  終了値（kfB.value）
 * @param handleOutY  kfA のハンドル出口 Y 成分
 * @param handleInY   kfB のハンドル入口 Y 成分
 * @param t   補間係数（0.0〜1.0）
 */
inline float cubicBezier(float p0, float p3,
                          float handleOutY, float handleInY,
                          float t)
{
    float p1 = p0 + handleOutY;  // kfA 出口制御点の値
    float p2 = p3 + handleInY;   // kfB 入口制御点の値

    float u  = 1.0f - t;
    float u2 = u * u;
    float u3 = u2 * u;
    float t2 = t * t;
    float t3 = t2 * t;

    // B(t) = u^3*P0 + 3*u^2*t*P1 + 3*u*t^2*P2 + t^3*P3
    return u3 * p0 + 3.0f * u2 * t * p1 + 3.0f * u * t2 * p2 + t3 * p3;
}

/**
 * @brief 2つのキーフレーム間を補間して値を返す
 *
 * kfA の interp タイプに従い補間する。
 *
 * @param kfA  前側のキーフレーム
 * @param kfB  後側のキーフレーム
 * @param timePts 評価時刻（kfA.timePts <= timePts < kfB.timePts）
 */
float interpolateBetween(const KeyframePoint& kfA, const KeyframePoint& kfB, int64_t timePts)
{
    // 区間長が 0 の場合は前 KF の値を返す（ゼロ除算防止）
    int64_t span = kfB.timePts - kfA.timePts;
    if (span <= 0) return kfA.value;

    // 正規化された補間係数 t（0.0〜1.0）
    float t = static_cast<float>(timePts - kfA.timePts) / static_cast<float>(span);
    // 安全クランプ（浮動小数誤差対策）
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

    switch (kfA.interp) {

    case InterpolationType::Hold:
        // ステップ: 前 KF の値をそのまま保持
        return kfA.value;

    case InterpolationType::Linear:
        // 線形補間
        return lerp(kfA.value, kfB.value, t);

    case InterpolationType::EaseIn: {
        // イーズイン: t^2（加速して始まる）
        float t2 = t * t;
        return lerp(kfA.value, kfB.value, t2);
    }

    case InterpolationType::EaseOut: {
        // イーズアウト: 1-(1-t)^2（減速して終わる）
        float inv = 1.0f - t;
        float t2  = 1.0f - inv * inv;
        return lerp(kfA.value, kfB.value, t2);
    }

    case InterpolationType::Bezier:
        // 3次ベジェ補間（ハンドル使用）
        return cubicBezier(kfA.value, kfB.value,
                           kfA.handleOutY, kfB.handleInY,
                           t);

    default:
        // 未知タイプは線形補間にフォールバック
        return lerp(kfA.value, kfB.value, t);
    }
}

} // namespace (anonymous)

// ============================================================
// KeyframeEngine::Impl — 内部ストレージ
// ============================================================

struct KeyframeEngine::Impl {
    /**
     * @brief キーフレームストレージ
     *
     * outer map key : ClipId
     * inner map key : ClipProperty
     * value         : KeyframePoint の vector（timePts 昇順）
     */
    std::map<ClipId, std::map<ClipProperty, std::vector<KeyframePoint>>> store;

    /**
     * @brief キーフレームリストへの参照を返す（なければ空 vector を作成）
     */
    std::vector<KeyframePoint>& getOrCreate(ClipId clipId, ClipProperty prop) {
        return store[clipId][prop];
    }

    /**
     * @brief キーフレームリストへの const 参照を返す
     * @return 存在しない場合は nullptr
     */
    const std::vector<KeyframePoint>* getConst(ClipId clipId, ClipProperty prop) const {
        auto it = store.find(clipId);
        if (it == store.end()) return nullptr;
        auto jt = it->second.find(prop);
        if (jt == it->second.end()) return nullptr;
        return &jt->second;
    }
};

// ============================================================
// KeyframeEngine — パブリック API 実装
// ============================================================

KeyframeEngine::KeyframeEngine()
    : m_impl(std::make_unique<Impl>())
{
}

KeyframeEngine::~KeyframeEngine() = default;

// ---- キーフレーム管理 ----

void KeyframeEngine::addKeyframe(ClipId clipId, ClipProperty property,
                                  const KeyframePoint& kf)
{
    auto& kfList = m_impl->getOrCreate(clipId, property);

    // 同じ timePts が既にあれば上書き更新
    auto it = std::find_if(kfList.begin(), kfList.end(),
                            [&kf](const KeyframePoint& k) {
                                return k.timePts == kf.timePts;
                            });
    if (it != kfList.end()) {
        // 既存エントリを上書き
        *it = kf;
    } else {
        // 新規追加
        kfList.push_back(kf);
    }

    // timePts 昇順を維持するためにソート
    std::sort(kfList.begin(), kfList.end(),
              [](const KeyframePoint& a, const KeyframePoint& b) {
                  return a.timePts < b.timePts;
              });
}

bool KeyframeEngine::removeKeyframe(ClipId clipId, ClipProperty property, int64_t timePts)
{
    auto it = m_impl->store.find(clipId);
    if (it == m_impl->store.end()) return false;

    auto jt = it->second.find(property);
    if (jt == it->second.end()) return false;

    auto& kfList = jt->second;

    // timePts が一致するキーフレームを検索
    auto kt = std::find_if(kfList.begin(), kfList.end(),
                            [timePts](const KeyframePoint& k) {
                                return k.timePts == timePts;
                            });
    if (kt == kfList.end()) return false;

    kfList.erase(kt);

    // 空になったキーフレームリストを削除してメモリを解放
    if (kfList.empty()) {
        it->second.erase(jt);
    }
    // クリップ全体のエントリが空になった場合も削除
    if (it->second.empty()) {
        m_impl->store.erase(it);
    }

    return true;
}

std::vector<KeyframePoint> KeyframeEngine::getKeyframes(ClipId clipId,
                                                         ClipProperty property) const
{
    const auto* kfList = m_impl->getConst(clipId, property);
    if (!kfList) return {};
    return *kfList;  // コピーを返す（呼び出し元が自由に使えるようにする）
}

void KeyframeEngine::clearClip(ClipId clipId) {
    m_impl->store.erase(clipId);
}

void KeyframeEngine::clearAll() {
    m_impl->store.clear();
}

// ---- 評価 ----

float KeyframeEngine::evaluate(ClipId clipId, ClipProperty property,
                                int64_t timePts, float defaultValue) const
{
    const auto* kfList = m_impl->getConst(clipId, property);

    // キーフレームが存在しない → デフォルト値を返す
    if (!kfList || kfList->empty()) {
        return defaultValue;
    }

    const auto& kfs = *kfList;

    // キーフレームが1個 → その値を返す
    if (kfs.size() == 1) {
        return kfs[0].value;
    }

    // 最初の KF 以前 → 最初の値を返す（クランプ）
    if (timePts <= kfs.front().timePts) {
        return kfs.front().value;
    }

    // 最後の KF 以降 → 最後の値を返す（クランプ）
    if (timePts >= kfs.back().timePts) {
        return kfs.back().value;
    }

    // timePts を含む区間 [kfA, kfB) を二分探索で特定する
    // kfA.timePts <= timePts < kfB.timePts となる境界を求める
    //
    // std::lower_bound は「timePts <= kf.timePts」の最初のイテレータを返す。
    // それを kfB とし、その1つ前を kfA とする。
    auto kfBIt = std::lower_bound(kfs.begin(), kfs.end(), timePts,
                                   [](const KeyframePoint& k, int64_t pts) {
                                       return k.timePts < pts;
                                   });

    // timePts == kfB.timePts の場合はそのまま kfB の値を返す
    if (kfBIt != kfs.end() && kfBIt->timePts == timePts) {
        return kfBIt->value;
    }

    // kfA を1つ前に移動
    if (kfBIt == kfs.begin()) {
        // ここには到達しないはず（上の「最初の KF 以前」判定で弾かれている）
        return kfs.front().value;
    }
    auto kfAIt = std::prev(kfBIt);

    // 2 KF 間の補間
    return interpolateBetween(*kfAIt, *kfBIt, timePts);
}

bool KeyframeEngine::hasKeyframes(ClipId clipId, ClipProperty property) const {
    const auto* kfList = m_impl->getConst(clipId, property);
    return kfList && !kfList->empty();
}

} // namespace pbve
