/**
 * @file TimelineController.h
 * @brief PTSベースタイムライン制御
 *
 * 責務:
 *  - 編集タイムライン上でのPTS管理
 *  - AudioマスタークロックとVideo PTSの同期
 *  - 選択範囲 (in/out点) の管理
 *  - GOP跨ぎシークの解決（前キーフレームからデコードしてin点に到達）
 *  - VFR素材の正確なフレーム時刻計算
 *  - スロー再生時のPTSスケーリング
 *  - PTSの連続性検証・修正
 */

#pragma once

#include "Types.h"
#include <memory>
#include <optional>

namespace pbve {

/**
 * @struct EditRange
 * @brief 編集選択範囲（in/out点）
 */
struct EditRange {
    int64_t inPts = 0;     ///< 開始PTS
    int64_t outPts = 0;    ///< 終了PTS（inclusive）
    TimeBase timeBase;

    double durationSec() const {
        return ptsToSeconds(outPts - inPts, timeBase);
    }
};

/**
 * @class TimelineController
 * @brief Audioマスタークロックベースのタイムライン制御
 */
class TimelineController {
public:
    TimelineController();
    ~TimelineController();

    TimelineController(const TimelineController&) = delete;
    TimelineController& operator=(const TimelineController&) = delete;

    /**
     * @brief タイムラインを初期化する
     * @param info 動画ストリーム情報
     */
    void init(const StreamInfo& info);

    // ============================================================
    // マスタークロック（Audio基準）
    // ============================================================

    /**
     * @brief 音声PTSを更新してマスタークロックを進める
     * @param audioPtsSec 音声の現在時刻[秒]
     */
    void updateMasterClock(double audioPtsSec);

    /**
     * @brief マスタークロックの現在時刻[秒]を返す
     */
    double getMasterClockSec() const;

    /**
     * @brief 指定VideoフレームPTSがマスタークロックと同期しているか判定
     * @param videoPts 動画PTS
     * @param videoTimeBase 動画タイムベース
     * @return true=表示すべき, false=スキップまたは待機
     */
    bool isVideoFrameOnTime(int64_t videoPts, const TimeBase& videoTimeBase) const;

    // ============================================================
    // シーク制御
    // ============================================================

    /**
     * @brief 指定PTSへのシーク計画を立てる
     * @param targetPts シーク先PTS
     * @return GOP前端のキーフレームPTS（ここからデコードを開始する）
     */
    int64_t resolveSeekKeyframePts(int64_t targetPts) const;

    /**
     * @brief シーク後の状態をリセットする
     */
    void onSeek(int64_t newPts);

    // ============================================================
    // 選択範囲管理
    // ============================================================

    void setEditRange(const EditRange& range);
    EditRange getEditRange() const;

    /**
     * @brief 指定PTSが選択範囲内か
     */
    bool isInRange(int64_t pts) const;

    // ============================================================
    // VFR対応
    // ============================================================

    /**
     * @brief VFRタイムスタンプを修正する（重複・不正PTS）
     */
    int64_t sanitizePts(int64_t rawPts) const;

    /**
     * @brief 前フレームのPTSから次フレームのPTSを推定する
     */
    int64_t estimateNextPts(int64_t currentPts, int64_t duration) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
