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

    // 末尾付近への正確シーク: デコーダが先読みで抱えた末尾フレームまで取り出して返すこと。
    {
        pbve::pbVideoEngine o;
        o.open(out);
        const pbve::VideoFrame f = o.seekToSecondsAccurate(3.9);
        const double t = f.isValid() ? f.presentationTimeSec() : -1.0;
        std::cout << "  末尾シーク 3.9s → " << t << " 秒のフレーム" << std::endl;
        check(t >= 3.85 && t <= 3.95, "末尾付近への正確シークが目標時刻のフレームを返す");
    }
    std::filesystem::remove(out);

    // Opacity キーフレーム: 1→0 で黒へのフェードアウトになること。
    {
        pbve::EditTimeline fadeTl;
        fadeTl.setTimeBase(tb);
        const pbve::TrackId ft = fadeTl.addTrack("V1");
        pbve::Clip c;
        c.source.filePath = src;
        c.source.videoStreamIndex = 0;
        c.timeBase = tb;
        c.timelineStartPts = 0;
        c.sourceInPts = us(1.0);
        c.sourceOutPts = us(3.0);
        const pbve::ClipId id = fadeTl.addClip(ft, c);
        pbve::KeyframePoint k0, k1;
        k0.timePts = us(1.0); k0.value = 1.0f;
        k1.timePts = us(2.0); k1.value = 0.0f;
        fadeTl.addKeyframe(id, pbve::ClipProperty::Opacity, k0);
        fadeTl.addKeyframe(id, pbve::ClipProperty::Opacity, k1);

        const std::string fadeOut =
            (std::filesystem::temp_directory_path() / "pbve_timeline_fade_test.mp4").string();
        std::filesystem::remove(fadeOut);
        profile.outputPath = fadeOut;
        pbve::pbVideoEngine fe;
        check(fe.exportTimelineRange(fadeTl, us(0.0), us(2.0), profile),
              "Opacity キーフレーム付きの書き出し成功");
        const double full = lumaAt(fadeOut, 0.5);
        const double half = lumaAt(fadeOut, 1.5);
        const double dark = lumaAt(fadeOut, 1.97);
        const double srcHalf = lumaAt(src, 2.5);
        const double expectedHalf = 16.0 + (srcHalf - 16.0) * 0.5;
        std::cout << "  フェード 0.5s=" << full << " 1.5s=" << half << "（期待 " << expectedHalf
                  << "） 1.97s=" << dark << std::endl;
        check(std::fabs(half - expectedHalf) < 10.0, "Opacity 0.5 の時刻が黒と素材の中間の明るさ");
        check(dark < 24.0, "Opacity がほぼ 0 の時刻がほぼ黒");
        std::filesystem::remove(fadeOut);
    }

    // 重ね画像（overlayProvider）: クリップの無い黒の区間に、1〜2 秒だけ白い帯を載せる。
    {
        pbve::EditTimeline emptyTl;
        emptyTl.setTimeBase(tb);
        const std::string ovOut =
            (std::filesystem::temp_directory_path() / "pbve_timeline_overlay_test.mp4").string();
        std::filesystem::remove(ovOut);
        pbve::ExportProfile ovProfile = profile;
        ovProfile.outputPath = ovOut;
        ovProfile.video.width = 640;
        ovProfile.video.height = 360;
        ovProfile.overlayProvider = [](double t, int w, int h, pbve::OverlayImage& out) {
            if (t < 1.0 || t >= 2.0) return false;
            out.x = 0;
            out.y = h / 2;
            out.width = w;
            out.height = h / 2;
            out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4, 255);
            return true;
        };
        pbve::pbVideoEngine oe;
        check(oe.exportTimelineRange(emptyTl, us(0.0), us(3.0), ovProfile),
              "重ね画像付きの書き出し成功（クリップ無し）");
        pbve::pbVideoEngine o;
        o.open(ovOut);
        auto meanRows = [](const pbve::VideoFrame& f, int y0, int y1) {
            if (!f.isValid() || f.format != pbve::PixelFormat::NV12) return -1.0;
            const int stride = (!f.linesize.empty() && f.linesize[0] > 0) ? f.linesize[0] : f.width;
            double s = 0.0; int n = 0;
            for (int y = y0; y < y1; y += 2)
                for (int x = 0; x < f.width; x += 4, ++n)
                    s += f.data[0][static_cast<size_t>(y) * stride + x];
            return n ? s / n : -1.0;
        };
        const pbve::VideoFrame during = o.seekToSecondsAccurate(1.5);
        const double topDuring = meanRows(during, 10, 150);
        const double bottomDuring = meanRows(during, 200, 350);
        const pbve::VideoFrame after = o.seekToSecondsAccurate(2.5);
        const double bottomAfter = meanRows(after, 200, 350);
        std::cout << "  重ね画像 1.5s 上=" << topDuring << " 下=" << bottomDuring
                  << " / 2.5s 下=" << bottomAfter << std::endl;
        if (topDuring >= 0.0) {
            check(topDuring < 24.0 && bottomDuring > 220.0, "重ね画像が指定領域だけに載る");
            check(bottomAfter >= 0.0 && bottomAfter < 24.0, "表示時間外は重ならない");
        }
        std::filesystem::remove(ovOut);
    }

    std::cout << (g_failures == 0 ? "[PASS] timeline export tests" : "[FAIL] timeline export tests")
              << std::endl;
    return g_failures == 0 ? 0 : 1;
}
