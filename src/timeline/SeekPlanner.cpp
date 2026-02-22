/**
 * @file SeekPlanner.cpp
 * @brief DAW/動画編集向けシーク計画ユーティリティ実装
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/SeekPlanner.h"

#include <algorithm>
#include <cmath>

namespace pbve {

VideoSeekPlan planVideoSeek(
    int64_t targetPts,
    int64_t nearestKeyframePts,
    int64_t estimatedFrameDurationPts,
    int maxPrerollFrames)
{
    VideoSeekPlan plan;
    plan.targetPts = targetPts;
    plan.demuxSeekPts = std::min(targetPts, nearestKeyframePts <= targetPts ? nearestKeyframePts : targetPts);

    if (estimatedFrameDurationPts <= 0) {
        plan.decodeStartPts = plan.demuxSeekPts;
        plan.estimatedFramesToDecode = (targetPts >= plan.decodeStartPts) ? (targetPts - plan.decodeStartPts + 1) : 1;
        return plan;
    }

    const int64_t distancePts = std::max<int64_t>(0, targetPts - plan.demuxSeekPts);
    const int64_t framesFromKey = distancePts / estimatedFrameDurationPts;
    const int64_t prerollFrames = std::min<int64_t>(std::max(0, maxPrerollFrames), framesFromKey);
    const int64_t prerollPts = prerollFrames * estimatedFrameDurationPts;

    plan.decodeStartPts = std::max<int64_t>(plan.demuxSeekPts, targetPts - prerollPts);
    plan.estimatedFramesToDecode =
        std::max<int64_t>(1, (targetPts - plan.decodeStartPts) / estimatedFrameDurationPts + 1);
    return plan;
}

int64_t alignAudioPtsToSampleGrid(
    int64_t audioPts,
    const TimeBase& audioTimeBase,
    int sampleRate)
{
    if (sampleRate <= 0 || audioTimeBase.num <= 0 || audioTimeBase.den <= 0) return audioPts;

    const double sec = ptsToSeconds(audioPts, audioTimeBase);
    const int64_t sampleIndex = static_cast<int64_t>(std::llround(sec * static_cast<double>(sampleRate)));
    const double alignedSec = static_cast<double>(sampleIndex) / static_cast<double>(sampleRate);
    return secondsToPts(alignedSec, audioTimeBase);
}

int64_t computeAudioSeekPtsForVideoTarget(
    int64_t videoTargetPts,
    const TimeBase& videoTimeBase,
    const TimeBase& audioTimeBase,
    int audioSampleRate)
{
    const double targetSec = ptsToSeconds(videoTargetPts, videoTimeBase);
    const int64_t rawAudioPts = secondsToPts(targetSec, audioTimeBase);
    return alignAudioPtsToSampleGrid(rawAudioPts, audioTimeBase, audioSampleRate);
}

} // namespace pbve

