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
    double syncThresholdSec = 0.040;  // 40ms: この差以内は同期とみなす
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
    return std::abs(diff) <= m_impl->syncThresholdSec;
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

} // namespace pbve
