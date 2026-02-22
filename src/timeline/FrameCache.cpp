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

#include <map>
#include <list>
#include <mutex>
#include <atomic>

namespace pbve {

struct FrameCache::Impl {
    int maxFrames;
    mutable std::mutex mutex;

    // LRU実装: list の要素を map が参照する
    struct CacheEntry {
        int64_t pts;
        VideoFrame frame;
    };

    std::list<CacheEntry>              lruList;   // 先頭=最近使用
    std::map<int64_t, std::list<CacheEntry>::iterator> ptxIndex; // PTS → iteratorマップ

    // 統計
    mutable std::atomic<uint64_t> hitCount{0};
    mutable std::atomic<uint64_t> missCount{0};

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
        // LRU先頭に移動
        m_impl->lruList.splice(m_impl->lruList.begin(), m_impl->lruList, it->second);
        it->second->frame = frame;
        return;
    }

    // 新規追加
    m_impl->lruList.push_front({frame.pts, frame});
    m_impl->ptxIndex[frame.pts] = m_impl->lruList.begin();

    // 上限超えたら末尾（最古）を削除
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

    // 完全一致を先に確認
    auto exactIt = m_impl->ptxIndex.find(pts);
    if (exactIt != m_impl->ptxIndex.end()) {
        // LRU先頭に移動
        m_impl->lruList.splice(m_impl->lruList.begin(),
                               m_impl->lruList, exactIt->second);
        ++m_impl->hitCount;
        return exactIt->second->frame;
    }

    // 許容誤差内の最近傍を探す
    if (tolerancePts < 0) {
        // デフォルト許容誤差: キャッシュ内で最も小さいPTS差 * 1.5
        // （1フレーム分を推定）
        if (m_impl->ptxIndex.size() >= 2) {
            auto b = m_impl->ptxIndex.begin();
            auto n = std::next(b);
            tolerancePts = (n->first - b->first) * 3 / 2;
        } else {
            tolerancePts = 3000;  // 仮の許容誤差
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

} // namespace pbve
