/**
 * @file FrameCache.cpp
 * @brief LRUフレームキャッシュ実装
 *
 * 実装: std::map (PTSソート済み) + std::list (LRU順序管理)
 * スレッドセーフ: std::mutex で保護
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/FrameCache.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace pbve {

struct FrameCache::Impl {
    int maxFrames;
    mutable std::mutex mutex;

    // LRU実装: list の要素を map が参照する
    struct CacheEntry {
        int64_t pts;
        VideoFrame frame;
    };

    // 先頭=最近使用 の LRU リスト
    std::list<CacheEntry>                                  lruList;
    // PTS → list イテレータの高速ルックアップマップ
    std::map<int64_t, std::list<CacheEntry>::iterator>     ptxIndex;

    // 統計
    mutable std::atomic<uint64_t> hitCount{0};
    mutable std::atomic<uint64_t> missCount{0};

    // ============================================================
    // スクラブ最適化用フィールド
    // ============================================================
    int preloadAhead  = 5; // 先読みフレーム数
    int preloadBehind = 2; // 後読みフレーム数
    std::vector<int64_t> keyframeIndex; // ソート済みキーフレーム PTS リスト

    // プリフェッチ関連フィールド
    std::thread                             prefetchThread;
    std::atomic<bool>                       prefetchRunning{false};
    std::atomic<int64_t>                    prefetchCenterPts{0};
    std::atomic<bool>                       prefetchRequested{false};
    std::mutex                              prefetchMutex;
    std::condition_variable                 prefetchCv;
    std::function<VideoFrame(int64_t)>      decodeCallback;
    TimeBase                                prefetchTimeBase{1, 90000};
    double                                  frameDurationSec = 1.0 / 30.0;  // 仮定フレーム間隔

    explicit Impl(int max) : maxFrames(max) {}
};

FrameCache::FrameCache(int maxFrames)
    : m_impl(std::make_unique<Impl>(maxFrames)) {}

FrameCache::~FrameCache() {}

void FrameCache::put(const VideoFrame& frame) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // 既存エントリの更新
    auto it = m_impl->ptxIndex.find(frame.pts);
    if (it != m_impl->ptxIndex.end()) {
        // LRU先頭に移動する
        m_impl->lruList.splice(m_impl->lruList.begin(), m_impl->lruList, it->second);
        it->second->frame = frame;
        return;
    }

    // 新規追加
    m_impl->lruList.push_front({frame.pts, frame});
    m_impl->ptxIndex[frame.pts] = m_impl->lruList.begin();

    // 上限超えたら末尾（最古）を削除する
    while ((int)m_impl->lruList.size() > m_impl->maxFrames) {
        auto last = std::prev(m_impl->lruList.end());
        m_impl->ptxIndex.erase(last->pts);
        m_impl->lruList.pop_back();
    }
}

std::optional<VideoFrame> FrameCache::get(int64_t pts, int64_t tolerancePts) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    if (m_impl->ptxIndex.empty()) {
        ++m_impl->missCount;
        return std::nullopt;
    }

    // 完全一致を先に確認する
    auto exactIt = m_impl->ptxIndex.find(pts);
    if (exactIt != m_impl->ptxIndex.end()) {
        // LRU先頭に移動する
        m_impl->lruList.splice(m_impl->lruList.begin(),
                               m_impl->lruList, exactIt->second);
        ++m_impl->hitCount;
        return exactIt->second->frame;
    }

    // 許容誤差内の最近傍を探す
    if (tolerancePts < 0) {
        // デフォルト許容誤差: キャッシュ内で最も小さいPTS差 * 1.5（1フレーム分を推定）
        if (m_impl->ptxIndex.size() >= 2) {
            auto b = m_impl->ptxIndex.begin();
            auto n = std::next(b);
            tolerancePts = (n->first - b->first) * 3 / 2;
        } else {
            tolerancePts = 3000;  // デフォルト許容誤差
        }
    }

    // lower_bound で pts に最も近いエントリを探す
    auto lb = m_impl->ptxIndex.lower_bound(pts);
    auto bestIt = m_impl->ptxIndex.end();
    int64_t bestDist = tolerancePts + 1;

    if (lb != m_impl->ptxIndex.end()) {
        int64_t d = lb->first - pts;
        if (d >= 0 && d <= tolerancePts) { bestIt = lb; bestDist = d; }
    }
    if (lb != m_impl->ptxIndex.begin()) {
        --lb;
        int64_t d = pts - lb->first;
        if (d >= 0 && d < bestDist) { bestIt = lb; }
    }

    if (bestIt != m_impl->ptxIndex.end()) {
        m_impl->lruList.splice(m_impl->lruList.begin(),
                               m_impl->lruList, bestIt->second);
        ++m_impl->hitCount;
        return bestIt->second->frame;
    }

    ++m_impl->missCount;
    return std::nullopt;
}

void FrameCache::clear() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->lruList.clear();
    m_impl->ptxIndex.clear();
}

void FrameCache::evictBefore(int64_t beforePts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    auto it = m_impl->ptxIndex.begin();
    while (it != m_impl->ptxIndex.end()) {
        if (it->first < beforePts) {
            m_impl->lruList.erase(it->second);
            it = m_impl->ptxIndex.erase(it);
        } else {
            ++it;
        }
    }
}

int FrameCache::size() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return static_cast<int>(m_impl->lruList.size());
}

void FrameCache::setMaxFrames(int maxFrames) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->maxFrames = maxFrames;
}

double FrameCache::getHitRate() const {
    uint64_t hits   = m_impl->hitCount.load();
    uint64_t misses = m_impl->missCount.load();
    uint64_t total  = hits + misses;
    return total > 0 ? static_cast<double>(hits) / total : 0.0;
}

// ============================================================
// スクラブ最適化実装
// ============================================================

void FrameCache::setPreloadAhead(int frames) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    // 負値は無効なので 0 にクランプする
    m_impl->preloadAhead = std::max(0, frames);
}

void FrameCache::setPreloadBehind(int frames) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    // 負値は無効なので 0 にクランプする
    m_impl->preloadBehind = std::max(0, frames);
}

void FrameCache::setKeyframeIndex(const std::vector<int64_t>& keyframePts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    // コピーしてソートして保持する
    m_impl->keyframeIndex = keyframePts;
    std::sort(m_impl->keyframeIndex.begin(), m_impl->keyframeIndex.end());
}

int64_t FrameCache::getNearestKeyframePts(int64_t pts) const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // インデックスが空なら pts をそのまま返す
    if (m_impl->keyframeIndex.empty()) return pts;

    // lower_bound で pts 以上の最初のエントリを探す
    auto it = std::lower_bound(m_impl->keyframeIndex.begin(),
                               m_impl->keyframeIndex.end(),
                               pts);

    if (it == m_impl->keyframeIndex.begin()) {
        // pts がインデックス最小値以下 → 先頭を返す
        return *it;
    }
    if (it == m_impl->keyframeIndex.end()) {
        // pts がインデックス最大値超過 → 末尾を返す
        return m_impl->keyframeIndex.back();
    }

    // 前後の候補から距離が小さい方を選ぶ
    const int64_t ptsCeil  = *it;         // pts 以上で最小
    const int64_t ptsFloor = *std::prev(it); // pts 未満で最大

    const int64_t distCeil  = ptsCeil  - pts;
    const int64_t distFloor = pts - ptsFloor;

    return (distFloor <= distCeil) ? ptsFloor : ptsCeil;
}

std::vector<int64_t> FrameCache::getCachedPtsList() const {
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // LRU リストを走査して全 PTS を収集する
    std::vector<int64_t> result;
    result.reserve(m_impl->lruList.size());

    for (const auto& entry : m_impl->lruList) {
        result.push_back(entry.pts);
    }

    // スクラブ UI の利便性のため昇順でソートして返す
    std::sort(result.begin(), result.end());
    return result;
}

// ============================================================
// プリフェッチスレッド実装
// ============================================================

void FrameCache::startPrefetchThread(
    std::function<VideoFrame(int64_t pts)> decodeCallback,
    const TimeBase& timeBase)
{
    // 既存スレッドを停止してから開始する
    stopPrefetchThread();

    m_impl->decodeCallback    = std::move(decodeCallback);
    m_impl->prefetchTimeBase  = timeBase;
    // フレーム間隔を計算する（タイムベースが不明な場合は 30fps を仮定する）
    m_impl->frameDurationSec  = 1.0 / 30.0;
    m_impl->prefetchRunning.store(true);
    m_impl->prefetchRequested.store(false);

    m_impl->prefetchThread = std::thread([this]() {
        while (m_impl->prefetchRunning.load()) {
            // プリフェッチリクエストが来るまで待機する
            {
                std::unique_lock<std::mutex> lock(m_impl->prefetchMutex);
                m_impl->prefetchCv.wait_for(lock, std::chrono::milliseconds(50),
                    [this]{ return m_impl->prefetchRequested.load()
                                || !m_impl->prefetchRunning.load(); });
            }

            if (!m_impl->prefetchRunning.load()) break;
            if (!m_impl->prefetchRequested.load()) continue;

            m_impl->prefetchRequested.store(false);

            int64_t centerPts = m_impl->prefetchCenterPts.load();

            // フレーム間隔PTS を計算する
            int64_t frameStepPts = 0;
            if (m_impl->prefetchTimeBase.den > 0 && m_impl->prefetchTimeBase.num > 0) {
                frameStepPts = static_cast<int64_t>(
                    m_impl->frameDurationSec
                    * static_cast<double>(m_impl->prefetchTimeBase.den)
                    / static_cast<double>(m_impl->prefetchTimeBase.num));
            }
            // フォールバック: 29.97fps 相当の PTS ステップ
            if (frameStepPts <= 0) frameStepPts = 3003;

            // preloadAhead / preloadBehind を読み取る（atomic ではないが int の読み取りは安全）
            int ahead  = m_impl->preloadAhead;
            int behind = m_impl->preloadBehind;

            // 先行フレームをデコードしてキャッシュに追加する

            for (int i = 1; i <= ahead && m_impl->prefetchRunning.load(); ++i) {
                int64_t pts = centerPts + frameStepPts * i;
                // 既にキャッシュ済みならスキップする
                if (get(pts, frameStepPts / 2).has_value()) continue;

                if (m_impl->decodeCallback) {
                    VideoFrame frame = m_impl->decodeCallback(pts);
                    if (frame.isValid()) {
                        put(frame);
                    }
                }
            }

            // 後行フレームをデコードしてキャッシュに追加する
            for (int i = 1; i <= behind && m_impl->prefetchRunning.load(); ++i) {
                int64_t pts = centerPts - frameStepPts * i;
                if (pts < 0) break;
                if (get(pts, frameStepPts / 2).has_value()) continue;

                if (m_impl->decodeCallback) {
                    VideoFrame frame = m_impl->decodeCallback(pts);
                    if (frame.isValid()) {
                        put(frame);
                    }
                }
            }
        }
    });
}

void FrameCache::stopPrefetchThread() {
    // 停止フラグを立てて条件変数を起こす
    m_impl->prefetchRunning.store(false);
    m_impl->prefetchCv.notify_all();
    if (m_impl->prefetchThread.joinable()) {
        m_impl->prefetchThread.join();
    }
}

void FrameCache::requestPrefetch(int64_t centerPts) {
    // スレッドが起動していなければ何もしない
    if (!m_impl->prefetchRunning.load()) return;
    m_impl->prefetchCenterPts.store(centerPts);
    m_impl->prefetchRequested.store(true);
    m_impl->prefetchCv.notify_one();
}

bool FrameCache::isPrefetchRunning() const {
    return m_impl->prefetchRunning.load();
}

} // namespace pbve
