/**
 * @file TimelineController.cpp
 * @brief PTSベースタイムライン制御実装
 *
 * AudioマスタークロックとVideo PTSの同期、シーク制御、VFR対応を実装する。
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/TimelineController.h"
#include <algorithm>
#include <cmath>

namespace pbve {

struct TimelineController::Impl {
    StreamInfo streamInfo;
    double masterClockSec = 0.0;
    double syncThresholdSec = 0.005;  // 旧フィールド（互換性のため残す）
    double syncTolerance_ = 0.005;    // フェーズ2: 可変同期許容誤差 [秒]（デフォルト40ms）
    int sampleRate_ = 44100;          // フェーズ2: 音声サンプルレート [Hz]
    EditRange editRange;
    int64_t lastSeekPts = 0;
    bool initialized = false;
};

TimelineController::TimelineController() : m_impl(std::make_unique<Impl>()) {}
TimelineController::~TimelineController() {}

void TimelineController::init(const StreamInfo& info) {
    m_impl->streamInfo = info;
    m_impl->initialized = true;
    m_impl->masterClockSec = 0.0;

    // EditRangeをファイル全体に設定
    if (!info.videoStreams.empty()) {
        const auto& vs = info.videoStreams[0];
        m_impl->editRange = {
            0, vs.durationPts, vs.timeBase
        };
    }
}

void TimelineController::updateMasterClock(double audioPtsSec) {
    m_impl->masterClockSec = audioPtsSec;
}

double TimelineController::getMasterClockSec() const {
    return m_impl->masterClockSec;
}

bool TimelineController::isVideoFrameOnTime(int64_t videoPts,
                                             const TimeBase& videoTimeBase) const
{
    double videoPtsSec = ptsToSeconds(videoPts, videoTimeBase);
    double diff = videoPtsSec - m_impl->masterClockSec;
    // 映像が音声より大幅に先行している → 待機（false）
    // 映像が遅れている → 表示せずスキップ（false）
    // 同期範囲内 → 表示（true）
    return std::abs(diff) <= m_impl->syncTolerance_;
}

int64_t TimelineController::resolveSeekKeyframePts(int64_t targetPts) const {
    // 実際のGOP検索はDemuxer側が担うため、
    // ここでは目標PTSをそのまま返す（シークはキーフレームに自動スナップされる）
    return targetPts;
}

void TimelineController::onSeek(int64_t newPts) {
    m_impl->lastSeekPts = newPts;
    if (!m_impl->streamInfo.videoStreams.empty()) {
        double seekSec = ptsToSeconds(newPts, m_impl->streamInfo.videoStreams[0].timeBase);
        m_impl->masterClockSec = seekSec;
    }
}

void TimelineController::setEditRange(const EditRange& range) {
    m_impl->editRange = range;
}

EditRange TimelineController::getEditRange() const {
    return m_impl->editRange;
}

bool TimelineController::isInRange(int64_t pts) const {
    return pts >= m_impl->editRange.inPts && pts <= m_impl->editRange.outPts;
}

int64_t TimelineController::sanitizePts(int64_t rawPts) const {
    // AV_NOPTS_VALUE (INT64_MIN) を0に変換
    if (rawPts == INT64_MIN) return 0;
    return rawPts;
}

int64_t TimelineController::estimateNextPts(int64_t currentPts, int64_t duration) const {
    if (duration <= 0) {
        // VFR素材でduration不明の場合: 1フレーム分を推定
        if (!m_impl->streamInfo.videoStreams.empty()) {
            const auto& vs = m_impl->streamInfo.videoStreams[0];
            if (vs.frameRate.num > 0 && vs.frameRate.den > 0) {
                // 1フレームのPTS長 = timeBase.den / (frameRate.num/frameRate.den * timeBase.num)
                double frameDurationSec = (double)vs.frameRate.den / vs.frameRate.num;
                return currentPts + secondsToPts(frameDurationSec, vs.timeBase);
            }
        }
        return currentPts + 1;
    }
    return currentPts + duration;
}


// ============================================================
// フェーズ2: サンプルクロック（タスク1）
// ============================================================

void TimelineController::setSampleRate(int sampleRate) {
    // サンプルレートを登録する（0以下は無効なので無視）
    if (sampleRate <= 0) return;
    m_impl->sampleRate_ = sampleRate;
}

int64_t TimelineController::sampleToPts(int64_t sampleIndex, const TimeBase& timeBase) const {
    // サンプルインデックスを秒に変換してからPTSへ変換する
    double sec = static_cast<double>(sampleIndex) / m_impl->sampleRate_;
    return secondsToPts(sec, timeBase);
}

int64_t TimelineController::ptsToSample(int64_t pts, const TimeBase& timeBase) const {
    // PTSを秒に変換してからサンプルインデックスへ変換する
    double sec = ptsToSeconds(pts, timeBase);
    return static_cast<int64_t>(sec * m_impl->sampleRate_);
}

int64_t TimelineController::getTotalSamples(double durationSec) const {
    // 総時間[秒] × サンプルレート でサンプル総数を返す
    return static_cast<int64_t>(durationSec * m_impl->sampleRate_);
}

// ============================================================
// フェーズ2: 同期精度制御（タスク2）
// ============================================================

void TimelineController::setSyncTolerance(double seconds) {
    // 0より小さい値は無効。最小1msに制限する
    if (seconds < 0.001) seconds = 0.001;
    m_impl->syncTolerance_ = seconds;
    // 旧フィールドも同期させて互換性を維持する
    m_impl->syncThresholdSec = seconds;
}

double TimelineController::getSyncTolerance() const {
    return m_impl->syncTolerance_;
}

} // namespace pbve
