#include <pbVideoEngine/SeekPlanner.h>

#include <cmath>
#include <cstdint>
#include <iostream>

#define TASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] " << msg << std::endl; \
            return 1; \
        } \
    } while (0)

int main() {
    using namespace pbve;

    {
        const auto p = planVideoSeek(3000, 2400, 100, 8);
        TASSERT(p.demuxSeekPts == 2400, "demux seek should start at keyframe");
        TASSERT(p.decodeStartPts == 2400, "decode start should not go before keyframe");
        TASSERT(p.estimatedFramesToDecode == 7, "estimated frame count mismatch");
    }

    {
        const auto p = planVideoSeek(3000, 3500, 100, 8);
        TASSERT(p.demuxSeekPts == 3000, "future keyframe must not move seek forward");
        TASSERT(p.decodeStartPts == 3000, "decode start mismatch when keyframe unavailable");
    }

    {
        const TimeBase audioTb{1, 48000};
        const int64_t aligned = alignAudioPtsToSampleGrid(12345, audioTb, 48000);
        TASSERT(aligned == 12345, "already sample-aligned pts should remain unchanged");
    }

    {
        const TimeBase videoTb{1, 1000};
        const TimeBase audioTb{1, 48000};
        const int64_t audioPts = computeAudioSeekPtsForVideoTarget(1001, videoTb, audioTb, 48000);

        const double sec = ptsToSeconds(audioPts, audioTb);
        const double samplePos = sec * 48000.0;
        TASSERT(std::llround(samplePos) == static_cast<int64_t>(samplePos),
            "audio seek pts must land on integer sample boundary");
    }

    std::cout << "[PASS] seek regression tests" << std::endl;
    return 0;
}

