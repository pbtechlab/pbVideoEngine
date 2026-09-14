// exportTimelineRange() の回帰テスト。
// 1 本の動画から 2 クリップを切り出して隙間を空けて並べ、前後の余白も含む区間を書き出し、
//  - 出力尺が区間の長さと一致する
//  - クリップの無い区間（先頭・カット直後・末尾）が黒で、前のショットの残像が無い
//  - 各クリップの区間に、ソースの該当時刻の絵が入っている
// ことを出力のデコード結果（Y 平面の平均輝度）で確認する。
// 使い方: pbve_timeline_export_test <3秒以上の動画>
#include <pbVideoEngine/pbVideoEngine.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

int g_failures = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "[PASS] " : "[FAIL] ") << what << std::endl;
    if (!ok) ++g_failures;
}

// NV12 / P010LE フレームの Y 平面平均（8bit スケール）。非対応形式は -1。
double meanLuma(const pbve::VideoFrame& f) {
    if (!f.isValid() || f.isHwFrame || f.data.empty() || !f.data[0]) return -1.0;
    const bool p010 = (f.format == pbve::PixelFormat::P010LE);
    if (f.format != pbve::PixelFormat::NV12 && !p010) return -1.0;
    const int bpp = p010 ? 2 : 1;
    const int stride = (!f.linesize.empty() && f.linesize[0] > 0) ? f.linesize[0] : f.width * bpp;
    double sum = 0.0;
    int64_t n = 0;
    for (int y = 0; y < f.height; y += 4) {
        const uint8_t* row = f.data[0] + static_cast<size_t>(y) * stride;
        for (int x = 0; x < f.width; x += 4, ++n)
            sum += p010 ? (row[x * 2 + 1]) : row[x];  // P010 は上位バイト
    }
    return n > 0 ? sum / n : -1.0;
}

double lumaAt(const std::string& path, double sec) {
    pbve::pbVideoEngine e;
    if (!e.open(path)) return -1.0;
    return meanLuma(e.seekToSecondsAccurate(sec));
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cout << "[SKIP] 動画ファイル未指定: pbve_timeline_export_test <video>" << std::endl;
        return 0;
    }
    const std::string src = argv[1];
    {
        pbve::pbVideoEngine probe;
        if (!probe.open(src) || !probe.getStreamInfo().hasVideo() ||
            probe.getStreamInfo().durationSec < 3.0) {
            std::cout << "[SKIP] 3秒以上の動画ストリームが必要: " << src << std::endl;
            return 0;
        }
    }

    const pbve::TimeBase tb{1, 1000000};
    const auto us = [&tb](double sec) { return pbve::secondsToPts(sec, tb); };

    // 区間 [0, 4.0): 黒 0.5s → クリップ1(ソース0.5〜1.5s) → 黒 1.0s → クリップ2(ソース1.5〜2.5s) → 黒 0.5s
    pbve::EditTimeline tl;
    tl.setTimeBase(tb);
    const pbve::TrackId track = tl.addTrack("V1");
    for (const auto& [at, in] : {std::pair<double, double>{0.5, 0.5}, {2.5, 1.5}}) {
        pbve::Clip c;
        c.source.filePath = src;
        c.source.videoStreamIndex = 0;
        c.timeBase = tb;
        c.timelineStartPts = us(at);
        c.sourceInPts = us(in);
        c.sourceOutPts = us(in + 1.0);
        tl.addClip(track, c);
    }

    const std::string out =
        (std::filesystem::temp_directory_path() / "pbve_timeline_export_test.mp4").string();
    std::filesystem::remove(out);
    pbve::ExportProfile profile;
    profile.outputPath = out;
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.frameRate = {30, 1};

    pbve::pbVideoEngine engine;  // ファイルを開いていないエンジンから書き出せること
    double lastProgress = 0.0;
    const bool ok = engine.exportTimelineRange(tl, us(0.0), us(4.0), profile,
                                               [&](double p) { lastProgress = p; });
    check(ok, "exportTimelineRange 成功: " + engine.getLastErrorMessage());
    if (!ok) return 1;
    check(lastProgress >= 1.0, "進捗が 1.0 に到達");

    {
        pbve::pbVideoEngine o;
        check(o.open(out), "出力を開ける");
        const double dur = o.getStreamInfo().durationSec;
        std::cout << "  出力尺: " << dur << " 秒" << std::endl;
        check(std::fabs(dur - 4.0) < 0.15, "出力尺が区間長 4.0 秒と一致");
    }

    const double black = lumaAt(out, 0.25);
    if (black < 0.0) {
        std::cout << "[SKIP] 出力フレームの画素形式が NV12/P010 以外のため輝度検証を省略" << std::endl;
        return g_failures == 0 ? 0 : 1;
    }
    for (const double t : {0.25, 1.6, 2.0, 3.75}) {
        const double l = lumaAt(out, t);
        std::cout << "  黒区間 t=" << t << " 輝度=" << l << std::endl;
        check(l >= 0.0 && l < 24.0, "クリップの無い時刻 " + std::to_string(t) + "s が黒（残像なし）");
    }
    for (const auto& [t, s] : {std::pair<double, double>{1.0, 1.0}, {3.0, 2.0}}) {
        const double lo = lumaAt(out, t);
        const double ls = lumaAt(src, s);
        std::cout << "  クリップ区間 t=" << t << " 輝度=" << lo << " / ソース " << s << "s 輝度=" << ls
                  << std::endl;
        check(std::fabs(lo - ls) < 12.0,
              "出力 " + std::to_string(t) + "s にソース " + std::to_string(s) + "s の絵が入る");
    }

    std::filesystem::remove(out);
    std::cout << (g_failures == 0 ? "[PASS] timeline export tests" : "[FAIL] timeline export tests")
              << std::endl;
    return g_failures == 0 ? 0 : 1;
}
