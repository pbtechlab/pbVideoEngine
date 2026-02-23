#include <pbVideoEngine/SeekPlanner.h>
#include <pbVideoEngine/pbVideoEngine.h>

#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

#define TASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] " << msg << std::endl; \
            return 1; \
        } \
    } while (0)

// ============================================================
// SeekPlanner ユニットテスト（ファイル不要）
// ============================================================
static int runSeekPlannerTests() {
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

    std::cout << "[PASS] seek regression tests (SeekPlanner)" << std::endl;
    return 0;
}

// ============================================================
// 往復シークテスト: A→B→A で同じ PTS 範囲のフレームが返るか確認
// ============================================================
static int testRoundTripSeek(const std::string& videoPath) {
    using namespace pbve;

    pbVideoEngine engine;
    TASSERT(engine.open(videoPath), "往復シーク: ファイルオープン");

    auto info = engine.getStreamInfo();
    TASSERT(info.hasVideo() && info.durationSec >= 3.0,
        "往復シーク: 動画ストリームあり かつ 3秒以上");

    const double posA = 0.5;
    const double posB = info.durationSec * 0.6;

    // A地点にシーク
    auto frameA1 = engine.seekToSeconds(posA);
    TASSERT(frameA1.isValid(), "往復シーク: A地点（1回目）有効");
    const int64_t ptsA1 = frameA1.pts;

    // B地点にシーク
    auto frameB = engine.seekToSeconds(posB);
    TASSERT(frameB.isValid(), "往復シーク: B地点有効");

    // 再びA地点にシーク
    auto frameA2 = engine.seekToSeconds(posA);
    TASSERT(frameA2.isValid(), "往復シーク: A地点（2回目）有効");
    const int64_t ptsA2 = frameA2.pts;

    // A→B→A で PTS が同じキーフレーム以内であることを確認（GOP長を考慮して2秒以内）
    const double ptsDiffSec = std::abs(
        ptsToSeconds(ptsA1, frameA1.timeBase) - ptsToSeconds(ptsA2, frameA2.timeBase));
    TASSERT(ptsDiffSec < 2.0, "往復シーク: A地点の再現性（誤差2秒以内）");

    std::cout << "  往復シーク: A-PTS1=" << ptsA1 << " A-PTS2=" << ptsA2
              << " 差=" << ptsDiffSec << "秒" << std::endl;

    engine.close();
    std::cout << "[PASS] 往復シークテスト" << std::endl;
    return 0;
}

// ============================================================
// 連続細かいシークテスト: 0.1秒刻みで5回シークして全フレームが valid であるか確認
// ============================================================
static int testConsecutiveFineSeek(const std::string& videoPath) {
    using namespace pbve;

    pbVideoEngine engine;
    TASSERT(engine.open(videoPath), "連続細かいシーク: ファイルオープン");

    auto info = engine.getStreamInfo();
    TASSERT(info.hasVideo() && info.durationSec >= 1.0,
        "連続細かいシーク: 動画ストリームあり かつ 1秒以上");

    const int seekCount = 5;
    const double step = 0.1;

    for (int i = 0; i < seekCount; ++i) {
        const double targetSec = step * (i + 1);
        auto frame = engine.seekToSeconds(targetSec);
        TASSERT(frame.isValid(), "連続細かいシーク: フレーム有効 @" + std::to_string(targetSec) + "秒");
        std::cout << "  シーク " << (i + 1) << "/" << seekCount
                  << ": target=" << targetSec << "秒"
                  << " PTS=" << frame.pts
                  << " actual=" << frame.presentationTimeSec() << "秒" << std::endl;
    }

    engine.close();
    std::cout << "[PASS] 連続細かいシークテスト" << std::endl;
    return 0;
}

// ============================================================
// 音声サンプルシークテスト: seekToSample() → decodeAudioAtSample() が成功するか確認
// ============================================================
static int testAudioSampleSeek(const std::string& videoPath) {
    using namespace pbve;

    pbVideoEngine engine;
    TASSERT(engine.open(videoPath), "音声サンプルシーク: ファイルオープン");

    auto info = engine.getStreamInfo();
    if (!info.hasAudio()) {
        std::cout << "  音声ストリームなし（スキップ）" << std::endl;
        engine.close();
        return 0;
    }

    const int sampleRate = info.audioStreams[0].sampleRate;
    // 1秒地点（サンプル番号）にシーク
    const int64_t targetSample = static_cast<int64_t>(sampleRate);

    bool seekOk = engine.seekToSample(targetSample);
    TASSERT(seekOk, "音声サンプルシーク: seekToSample() 成功");

    auto audioFrame = engine.decodeAudioAtSample(targetSample);
    TASSERT(audioFrame.isValid(), "音声サンプルシーク: decodeAudioAtSample() 有効フレーム");

    std::cout << "  音声サンプルシーク: sampleRate=" << sampleRate
              << " targetSample=" << targetSample
              << " PTS=" << audioFrame.pts
              << " channels=" << audioFrame.channels << std::endl;

    engine.close();
    std::cout << "[PASS] 音声サンプルシークテスト" << std::endl;
    return 0;
}

// ============================================================
// main
// ============================================================
int main(int argc, char* argv[]) {
    // SeekPlanner ユニットテスト（常に実行）
    const int plannerResult = runSeekPlannerTests();
    if (plannerResult != 0) return plannerResult;

    // 実ファイルを必要とするシーク強化テスト
    if (argc < 2) {
        std::cout << "テストファイル未指定のため実ファイルシークテストをスキップ" << std::endl;
        return 0;
    }

    const std::string videoPath = argv[1];

    {
        const int r = testRoundTripSeek(videoPath);
        if (r != 0) return r;
    }
    {
        const int r = testConsecutiveFineSeek(videoPath);
        if (r != 0) return r;
    }
    {
        const int r = testAudioSampleSeek(videoPath);
        if (r != 0) return r;
    }

    std::cout << "[PASS] 全シーク回帰テスト完了" << std::endl;
    return 0;
}

