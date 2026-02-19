/**
 * @file FrameCache.h
 * @brief LRUフレームキャッシュ
 *
 * 責務:
 *  - デコード済みVideoFrameのLRUキャッシュ管理
 *  - PTSをキーとした高速ルックアップ
 *  - メモリ上限管理（フレーム数 or メモリサイズ）
 *  - スレッドセーフなアクセス
 *  - シーク時のキャッシュ戦略（無効化 or 再利用）
 *
 * キャッシュにより以下を効率化:
 *  - シーク後の連続再生（近傍フレームが残存）
 *  - サムネイル生成（同じPTS）
 */

#pragma once

#include "Types.h"
#include <memory>
#include <optional>

namespace pbve {

/**
 * @class FrameCache
 * @brief PTSベースのLRUビデオフレームキャッシュ
 */
class FrameCache {
public:
    explicit FrameCache(int maxFrames = 30);
    ~FrameCache();

    FrameCache(const FrameCache&) = delete;
    FrameCache& operator=(const FrameCache&) = delete;

    /**
     * @brief フレームをキャッシュに追加する
     * @param frame キャッシュするVideoFrame
     */
    void put(const VideoFrame& frame);

    /**
     * @brief PTSに最も近いキャッシュフレームを取得する
     * @param pts 取得したいPTS
     * @param tolerancePts 許容誤差[PTS単位]（デフォルト=1フレーム分）
     * @return キャッシュヒット時はVideoFrame、ミス時はstd::nullopt
     */
    std::optional<VideoFrame> get(int64_t pts, int64_t tolerancePts = -1) const;

    /**
     * @brief キャッシュを全クリアする
     */
    void clear();

    /**
     * @brief 指定PTS以前のフレームをキャッシュから削除する
     * @param beforePts このPTS未満のフレームを削除
     */
    void evictBefore(int64_t beforePts);

    /**
     * @brief キャッシュ内フレーム数を返す
     */
    int size() const;

    /**
     * @brief 最大キャッシュフレーム数を変更する
     */
    void setMaxFrames(int maxFrames);

    /**
     * @brief キャッシュヒット率を返す（0.0〜1.0）
     */
    double getHitRate() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
