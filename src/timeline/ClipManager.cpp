/**
 * @file ClipManager.cpp
 * @brief EditTimeline の完全実装
 *
 * マルチトラック編集タイムラインの内部ストレージ・操作・補間ロジックを実装する。
 * スレッドセーフ（std::mutex によるロック）。
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/Timeline.h"
#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <stdexcept>

namespace pbve {

// ============================================================
// 内部実装構造体
// ============================================================

struct EditTimeline::Impl {
    /// タイムライン全体のタイムベース
    TimeBase timeBase{ 1, 90000 };

    /// タイムラインの総尺（PTS単位）
    int64_t durationPts = 0;

    /// 全トラックをIDで管理するマップ（挿入順保持のためvectorと組み合わせ）
    std::vector<TrackId> trackOrder;
    std::unordered_map<TrackId, Track> tracks;

    /// ClipId → TrackId の逆引きマップ（高速検索用）
    std::unordered_map<ClipId, TrackId> clipToTrack;

    /// ID採番カウンタ
    TrackId nextTrackId = 0;
    ClipId  nextClipId  = 0;

    /// スレッドセーフ用ミューテックス
    mutable std::mutex mutex;

    // ================================================================
    // 内部ヘルパー：IDからクリップへのポインタを返す（ロック不要の内部用）
    // ================================================================
    Clip* findClipNoLock(ClipId id) {
        auto it = clipToTrack.find(id);
        if (it == clipToTrack.end()) return nullptr;
        auto tit = tracks.find(it->second);
        if (tit == tracks.end()) return nullptr;
        for (auto& c : tit->second.clips) {
            if (c.id == id) return &c;
        }
        return nullptr;
    }

    const Clip* findClipNoLock(ClipId id) const {
        auto it = clipToTrack.find(id);
        if (it == clipToTrack.end()) return nullptr;
        auto tit = tracks.find(it->second);
        if (tit == tracks.end()) return nullptr;
        for (const auto& c : tit->second.clips) {
            if (c.id == id) return &c;
        }
        return nullptr;
    }

    // ================================================================
    // 内部ヘルパー：IDからトラックへのポインタを返す（ロック不要の内部用）
    // ================================================================
    Track* findTrackNoLock(TrackId id) {
        auto it = tracks.find(id);
        return (it != tracks.end()) ? &it->second : nullptr;
    }

    const Track* findTrackNoLock(TrackId id) const {
        auto it = tracks.find(id);
        return (it != tracks.end()) ? &it->second : nullptr;
    }
};

// ============================================================
// コンストラクタ・デストラクタ
// ============================================================

EditTimeline::EditTimeline() : m_impl(std::make_unique<Impl>()) {}
EditTimeline::~EditTimeline() {}

// ============================================================
// タイムライン設定
// ============================================================

void EditTimeline::setTimeBase(const TimeBase& tb) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->timeBase = tb;
}

TimeBase EditTimeline::getTimeBase() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->timeBase;
}

void EditTimeline::setDuration(int64_t durationPts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->durationPts = durationPts;
}

int64_t EditTimeline::getDuration() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->durationPts;
}

// ============================================================
// トラック操作
// ============================================================

TrackId EditTimeline::addTrack(const std::string& name) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    TrackId newId = m_impl->nextTrackId++;
    Track track;
    track.id   = newId;
    track.name = name.empty() ? ("Track " + std::to_string(newId)) : name;
    // zOrder はデフォルトで挿入順を使う
    track.zOrder = static_cast<int>(m_impl->trackOrder.size());
    m_impl->tracks[newId] = std::move(track);
    m_impl->trackOrder.push_back(newId);
    return newId;
}

bool EditTimeline::removeTrack(TrackId trackId) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto tit = m_impl->tracks.find(trackId);
    if (tit == m_impl->tracks.end()) return false;

    // このトラックに属するクリップをすべて逆引きマップから削除
    for (const auto& c : tit->second.clips) {
        m_impl->clipToTrack.erase(c.id);
    }
    m_impl->tracks.erase(tit);

    // trackOrder から除去
    auto oit = std::find(m_impl->trackOrder.begin(), m_impl->trackOrder.end(), trackId);
    if (oit != m_impl->trackOrder.end()) {
        m_impl->trackOrder.erase(oit);
    }
    return true;
}

Track* EditTimeline::getTrack(TrackId trackId) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->findTrackNoLock(trackId);
}

const Track* EditTimeline::getTrack(TrackId trackId) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->findTrackNoLock(trackId);
}

std::vector<TrackId> EditTimeline::getAllTrackIds() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->trackOrder;  // 挿入順を維持して返す
}

int EditTimeline::getTrackCount() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return static_cast<int>(m_impl->tracks.size());
}

void EditTimeline::setTrackMute(TrackId trackId, bool mute) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* t = m_impl->findTrackNoLock(trackId);
    if (t) t->mute = mute;
}

void EditTimeline::setTrackSolo(TrackId trackId, bool solo) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* t = m_impl->findTrackNoLock(trackId);
    if (t) t->solo = solo;
}

void EditTimeline::setTrackVolume(TrackId trackId, float volume) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* t = m_impl->findTrackNoLock(trackId);
    if (t) t->volume = volume;
}

void EditTimeline::setTrackZOrder(TrackId trackId, int zOrder) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* t = m_impl->findTrackNoLock(trackId);
    if (t) t->zOrder = zOrder;
}

// ============================================================
// クリップ操作
// ============================================================

ClipId EditTimeline::addClip(TrackId trackId, const Clip& clip) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* t = m_impl->findTrackNoLock(trackId);
    if (!t) return kInvalidClipId;

    // 新しいIDを採番してクリップをコピー登録
    Clip newClip = clip;
    newClip.id   = m_impl->nextClipId++;
    t->clips.push_back(newClip);

    // 逆引きマップに登録
    m_impl->clipToTrack[newClip.id] = trackId;

    return newClip.id;
}

bool EditTimeline::removeClip(ClipId clipId) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto cit = m_impl->clipToTrack.find(clipId);
    if (cit == m_impl->clipToTrack.end()) return false;

    auto* t = m_impl->findTrackNoLock(cit->second);
    if (!t) return false;

    // クリップをvectorから削除
    auto it = std::remove_if(t->clips.begin(), t->clips.end(),
                             [clipId](const Clip& c) { return c.id == clipId; });
    if (it == t->clips.end()) return false;
    t->clips.erase(it, t->clips.end());

    // 逆引きマップからも削除
    m_impl->clipToTrack.erase(cit);
    return true;
}

bool EditTimeline::moveClip(ClipId clipId, int64_t newTimelineStartPts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    c->timelineStartPts = newTimelineStartPts;
    return true;
}

ClipId EditTimeline::splitClip(ClipId clipId, int64_t splitTimelinePts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // 分割元クリップを検索
    auto cit = m_impl->clipToTrack.find(clipId);
    if (cit == m_impl->clipToTrack.end()) return kInvalidClipId;
    TrackId trackId = cit->second;

    auto* t = m_impl->findTrackNoLock(trackId);
    if (!t) return kInvalidClipId;

    // クリップを特定
    Clip* origClip = nullptr;
    for (auto& c : t->clips) {
        if (c.id == clipId) {
            origClip = &c;
            break;
        }
    }
    if (!origClip) return kInvalidClipId;

    // 分割PTSがクリップ範囲外なら失敗
    if (splitTimelinePts <= origClip->timelineStartPts ||
        splitTimelinePts >= origClip->timelineEndPts()) {
        return kInvalidClipId;
    }

    // 分割位置のソース内PTSを計算
    int64_t offset     = splitTimelinePts - origClip->timelineStartPts;
    int64_t splitSrcPts = origClip->sourceInPts + offset;

    // 後半クリップを作成（前半の属性をコピー）
    Clip backHalf = *origClip;
    backHalf.id                = m_impl->nextClipId++;
    backHalf.timelineStartPts  = splitTimelinePts;
    backHalf.sourceInPts       = splitSrcPts;
    // 後半のキーフレームは分割点以降のものだけを保持
    for (auto& kfPair : backHalf.keyframes) {
        auto& kfVec = kfPair.second;
        kfVec.erase(std::remove_if(kfVec.begin(), kfVec.end(),
                    [splitTimelinePts](const KeyframePoint& kf) {
                        return kf.timePts < splitTimelinePts;
                    }), kfVec.end());
    }

    // 前半クリップのout点を分割点に変更
    origClip->sourceOutPts = splitSrcPts;
    // 前半のキーフレームは分割点以前のものだけを保持
    for (auto& kfPair : origClip->keyframes) {
        auto& kfVec = kfPair.second;
        kfVec.erase(std::remove_if(kfVec.begin(), kfVec.end(),
                    [splitTimelinePts](const KeyframePoint& kf) {
                        return kf.timePts >= splitTimelinePts;
                    }), kfVec.end());
    }

    // 後半クリップをトラックに追加して逆引きマップを更新
    ClipId newId = backHalf.id;
    t->clips.push_back(std::move(backHalf));
    m_impl->clipToTrack[newId] = trackId;

    return newId;
}

bool EditTimeline::trimClipIn(ClipId clipId, int64_t newSourceInPts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    // in点はout点より前でなければならない
    if (newSourceInPts >= c->sourceOutPts) return false;

    // タイムライン上の開始位置もin点の変化量に合わせてずらす
    int64_t delta = newSourceInPts - c->sourceInPts;
    c->sourceInPts        = newSourceInPts;
    c->timelineStartPts  += delta;
    return true;
}

bool EditTimeline::trimClipOut(ClipId clipId, int64_t newSourceOutPts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    // out点はin点より後でなければならない
    if (newSourceOutPts <= c->sourceInPts) return false;
    c->sourceOutPts = newSourceOutPts;
    return true;
}

Clip* EditTimeline::getClip(ClipId clipId) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->findClipNoLock(clipId);
}

const Clip* EditTimeline::getClip(ClipId clipId) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->findClipNoLock(clipId);
}

std::vector<ClipId> EditTimeline::getClipsAtPts(int64_t timelinePts) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    std::vector<ClipId> result;
    for (const auto& trackId : m_impl->trackOrder) {
        const auto* t = m_impl->findTrackNoLock(trackId);
        if (!t) continue;
        for (const auto& c : t->clips) {
            // [timelineStartPts, timelineEndPts) の半開区間で判定
            if (timelinePts >= c.timelineStartPts && timelinePts < c.timelineEndPts()) {
                result.push_back(c.id);
            }
        }
    }
    return result;
}

// ============================================================
// プロパティ・変形
// ============================================================

bool EditTimeline::setClipTransform(ClipId clipId, const TransformParams& params) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    c->transform = params;
    return true;
}

bool EditTimeline::setClipOpacity(ClipId clipId, float opacity) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    c->opacity = opacity;
    return true;
}

bool EditTimeline::setClipBlendMode(ClipId clipId, BlendMode mode) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    c->blendMode = mode;
    return true;
}

// ============================================================
// キーフレームアニメーション
// ============================================================

bool EditTimeline::addKeyframe(ClipId clipId, ClipProperty property, const KeyframePoint& kf) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;

    auto& vec = c->keyframes[property];
    // 同一PTSの既存点は上書き
    for (auto& existing : vec) {
        if (existing.timePts == kf.timePts) {
            existing = kf;
            return true;
        }
    }
    // 新規追加してPTS昇順でソート
    vec.push_back(kf);
    std::sort(vec.begin(), vec.end(),
              [](const KeyframePoint& a, const KeyframePoint& b) {
                  return a.timePts < b.timePts;
              });
    return true;
}

bool EditTimeline::removeKeyframe(ClipId clipId, ClipProperty property, int64_t timePts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;

    auto kit = c->keyframes.find(property);
    if (kit == c->keyframes.end()) return false;

    auto& vec = kit->second;
    auto it = std::remove_if(vec.begin(), vec.end(),
                             [timePts](const KeyframePoint& kf) {
                                 return kf.timePts == timePts;
                             });
    if (it == vec.end()) return false;
    vec.erase(it, vec.end());
    return true;
}

std::vector<KeyframePoint> EditTimeline::getKeyframes(ClipId clipId, ClipProperty property) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return {};
    auto kit = c->keyframes.find(property);
    if (kit == c->keyframes.end()) return {};
    return kit->second;  // すでにPTS昇順でソート済み
}

// ============================================================
// 補間評価ヘルパー（非メンバー）
// ============================================================

namespace {

/**
 * @brief ベジェ補間の t パラメータから値を計算する（1D スカラー）
 *
 * 制御点 P0, P1, P2, P3 のキュービックベジェ曲線上の値を返す。
 * P0 = prevValue, P3 = nextValue, P1 = P0 + handleOut, P2 = P3 + handleIn
 */
float cubicBezier(float t, float p0, float p1, float p2, float p3) {
    float u  = 1.0f - t;
    float tt = t * t;
    float uu = u * u;
    return uu * u * p0
         + 3.0f * uu * t * p1
         + 3.0f * u * tt * p2
         + tt * t * p3;
}

/**
 * @brief 2つのキーフレーム間で補間を行い値を返す
 *
 * @param prev  直前のキーフレーム
 * @param next  直後のキーフレーム
 * @param pts   評価するPTS
 */
float interpolate(const KeyframePoint& prev, const KeyframePoint& next, int64_t pts) {
    if (prev.timePts == next.timePts) return prev.value;

    // 正規化パラメータ t = [0, 1]
    double range = static_cast<double>(next.timePts - prev.timePts);
    float  t     = static_cast<float>((pts - prev.timePts) / range);
    // 安全クランプ
    t = std::max(0.0f, std::min(1.0f, t));

    switch (prev.interp) {
    case InterpolationType::Hold:
        // ステップ: 次点に達するまで前値を保持
        return prev.value;

    case InterpolationType::Linear:
        // 線形補間
        return prev.value + (next.value - prev.value) * t;

    case InterpolationType::EaseIn: {
        // イーズイン: t^2 で遅く始まる
        float easedT = t * t;
        return prev.value + (next.value - prev.value) * easedT;
    }

    case InterpolationType::EaseOut: {
        // イーズアウト: (1-(1-t)^2) で遅く終わる
        float easedT = 1.0f - (1.0f - t) * (1.0f - t);
        return prev.value + (next.value - prev.value) * easedT;
    }

    case InterpolationType::Bezier: {
        // キュービックベジェ補間
        // handleOutY/handleInY を制御点のValue方向オフセットとして使用
        float p1 = prev.value + prev.handleOutY;
        float p2 = next.value + next.handleInY;
        return cubicBezier(t, prev.value, p1, p2, next.value);
    }

    default:
        return prev.value + (next.value - prev.value) * t;
    }
}

} // anonymous namespace

float EditTimeline::evaluateProperty(ClipId clipId, ClipProperty property, int64_t timePts) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return 0.0f;

    // キーフレームが登録されていない場合はクリップ固有のデフォルト値を返す
    auto kit = c->keyframes.find(property);
    if (kit == c->keyframes.end() || kit->second.empty()) {
        // プロパティごとのデフォルト値を返す
        switch (property) {
        case ClipProperty::Opacity:   return c->opacity;
        case ClipProperty::PosX:      return c->transform.x;
        case ClipProperty::PosY:      return c->transform.y;
        case ClipProperty::ScaleX:    return c->transform.scaleX;
        case ClipProperty::ScaleY:    return c->transform.scaleY;
        case ClipProperty::Rotation:  return c->transform.rotation;
        case ClipProperty::Volume:    return 1.0f;
        case ClipProperty::CropLeft:  return static_cast<float>(c->transform.cropLeft);
        case ClipProperty::CropRight: return static_cast<float>(c->transform.cropRight);
        case ClipProperty::CropTop:   return static_cast<float>(c->transform.cropTop);
        case ClipProperty::CropBottom:return static_cast<float>(c->transform.cropBottom);
        default:                      return 0.0f;
        }
    }

    const auto& kfVec = kit->second;

    // キーフレームが1点のみ → その値をそのまま返す
    if (kfVec.size() == 1) return kfVec[0].value;

    // 先頭より前 → 先頭の値を返す
    if (timePts <= kfVec.front().timePts) return kfVec.front().value;

    // 末尾より後 → 末尾の値を返す
    if (timePts >= kfVec.back().timePts) return kfVec.back().value;

    // 挟むキーフレームペアを二分探索で見つける
    // upper_bound で timePts より大きい最初の要素を取得
    auto it = std::upper_bound(kfVec.begin(), kfVec.end(), timePts,
                               [](int64_t pts, const KeyframePoint& kf) {
                                   return pts < kf.timePts;
                               });

    // it が先頭なら前フレームが存在しない（上記チェック済みなので通常ここには来ない）
    if (it == kfVec.begin()) return kfVec.front().value;

    const KeyframePoint& next = *it;
    const KeyframePoint& prev = *std::prev(it);

    return interpolate(prev, next, timePts);
}

// ============================================================
// トランジション
// ============================================================

bool EditTimeline::setTransition(ClipId clipId, const Transition& transition) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    auto* c = m_impl->findClipNoLock(clipId);
    if (!c) return false;
    c->transitionOut = transition;
    return true;
}

// ============================================================
// タイムライン全体操作
// ============================================================

void EditTimeline::clear() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->tracks.clear();
    m_impl->trackOrder.clear();
    m_impl->clipToTrack.clear();
    m_impl->nextTrackId = 0;
    m_impl->nextClipId  = 0;
    m_impl->durationPts = 0;
}

std::vector<const Clip*> EditTimeline::getActiveClipsSorted(int64_t timelinePts) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // 指定PTSに存在するクリップをすべて収集
    std::vector<std::pair<int, const Clip*>> zOrderedClips;
    for (const auto& trackId : m_impl->trackOrder) {
        const auto* t = m_impl->findTrackNoLock(trackId);
        if (!t || t->mute) continue;  // ミュートトラックはスキップ

        for (const auto& c : t->clips) {
            if (timelinePts >= c.timelineStartPts && timelinePts < c.timelineEndPts()) {
                zOrderedClips.emplace_back(t->zOrder, &c);
            }
        }
    }

    // zOrder 昇順（背面→前面）でソートする
    std::stable_sort(zOrderedClips.begin(), zOrderedClips.end(),
                     [](const std::pair<int, const Clip*>& a,
                        const std::pair<int, const Clip*>& b) {
                         return a.first < b.first;
                     });

    // ポインタのみを抽出して返す
    std::vector<const Clip*> result;
    result.reserve(zOrderedClips.size());
    for (const auto& p : zOrderedClips) {
        result.push_back(p.second);
    }
    return result;
}

} // namespace pbve
