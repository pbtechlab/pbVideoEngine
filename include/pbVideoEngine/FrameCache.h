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
#include <vector>
#include <functional>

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

    // ============================================================
    // スクラブ最適化
    // ============================================================

    /**
     * @brief 先読みフレーム数を設定する（スクラブ用）
     *
     * 現在再生位置より先のフレームをキャッシュに保持しておく数。
     * デフォルトは 5。
     *
     * @param frames 先読みフレーム数（0以上）
     */
    void setPreloadAhead(int frames);

    /**
     * @brief 後読みフレーム数を設定する（スクラブ用）
     *
     * スクラブ時の逆方向シーク対応として直前フレームを保持する数。
     * デフォルトは 2。
     *
     * @param frames 後読みフレーム数（0以上）
     */
    void setPreloadBehind(int frames);

    /**
     * @brief キーフレームインデックスを登録する
     *
     * スクラブ時に最近傍キーフレームへ効率的にシークするために使用する。
     * 登録後は内部でソートされる。
     *
     * @param keyframePts キーフレームの PTS リスト（任意順で渡してよい）
     */
    void setKeyframeIndex(const std::vector<int64_t>& keyframePts);

    /**
     * @brief 指定 PTS に最も近いキーフレーム PTS を返す
     *
     * lower_bound で二分探索し、前後の候補から距離が小さい方を選ぶ。
     * キーフレームインデックスが空の場合は pts をそのまま返す。
     *
     * @param pts 基準 PTS
     * @return 最近傍キーフレームの PTS
     */
    int64_t getNearestKeyframePts(int64_t pts) const;

    /**
     * @brief キャッシュ済みフレームの PTS リストを返す（スクラブ UI 用）
     *
     * LRU リストを走査して全 PTS を収集して昇順で返す。
     * スクラブバーのサムネイルプレビュー等に使用する。
     *
     * @return キャッシュ中の全 PTS リスト（昇順）
     */
    std::vector<int64_t> getCachedPtsList() const;

    // ============================================================
    // プリフェッチスレッド（先行デコード）
    // ============================================================

    /**
     * @brief デコードコールバックを登録してプリフェッチスレッドを開始する
     *
     * setPreloadAhead() / setPreloadBehind() で設定した枚数分だけ
     * バックグラウンドで先行・後行デコードしてキャッシュを満たす。
     *
     * @param decodeCallback 指定PTSのフレームをデコードして返す関数
     *        (int64_t pts) -> VideoFrame
     * @param timeBase 映像タイムベース（フレーム間隔計算用）
     */
    void startPrefetchThread(
        std::function<VideoFrame(int64_t pts)> decodeCallback,
        const TimeBase& timeBase);

    /**
     * @brief プリフェッチスレッドを停止する（再生停止・シーク時に呼ぶ）
     */
    void stopPrefetchThread();

    /**
     * @brief 指定PTSを中心としたプリフェッチをリクエストする
     *
     * スレッドが起動中の場合、このPTSを中心に
     * preloadAhead + preloadBehind 枚のデコードを要求する。
     *
     * @param centerPts  現在の再生位置PTS
     */
    void requestPrefetch(int64_t centerPts);

    /**
     * @brief プリフェッチスレッドが稼働中か否か
     */
    bool isPrefetchRunning() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
