/**
 * @file SeekPlanner.h
 * @brief DAW/動画編集向けシーク計画ユーティリティ
 */

#pragma once

#include "Types.h"

namespace pbve {

struct VideoSeekPlan {
    int64_t demuxSeekPts = 0;           ///< demuxerへ渡すseek先(通常キーフレーム)
    int64_t decodeStartPts = 0;         ///< 再デコード開始PTS
    int64_t targetPts = 0;              ///< ユーザー要求PTS
    int64_t estimatedFramesToDecode = 0;
};

VideoSeekPlan planVideoSeek(
    int64_t targetPts,
    int64_t nearestKeyframePts,
    int64_t estimatedFrameDurationPts,
    int maxPrerollFrames = 8);

int64_t alignAudioPtsToSampleGrid(
    int64_t audioPts,
    const TimeBase& audioTimeBase,
    int sampleRate);

int64_t computeAudioSeekPtsForVideoTarget(
    int64_t videoTargetPts,
    const TimeBase& videoTimeBase,
    const TimeBase& audioTimeBase,
    int audioSampleRate);

} // namespace pbve

