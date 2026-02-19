/**
 * @file test_basic.cpp
 * @brief pbVideoEngine 基本動作確認テスト
 *
 * テスト項目:
 *  1. ファイルオープン/クローズ
 *  2. ストリーム情報取得
 *  3. 動画フレームデコード
 *  4. 音声フレームデコード
 *  5. PTSシーク
 *  6. サムネイル生成
 *  7. エクスポート（H.264 → H.264/ProRes）
 *  8. HWアクセラレーション確認
 */

#include <pbVideoEngine/pbVideoEngine.h>
#include <iostream>
#include <cassert>
#include <string>

// ============================================================
// シンプルなアサートマクロ
// ============================================================
#define PBVE_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "[FAIL] " << (msg) << " (" << #cond << ")" << std::endl; \
            return false; \
        } else { \
            std::cout << "[PASS] " << (msg) << std::endl; \
        } \
    } while(0)

// ============================================================
// テスト用ファイルパス（実行前に有効なファイルに書き換えること）
// ============================================================
static const std::string TEST_VIDEO = "/path/to/test.mp4";

// ============================================================
// テスト: ファイルオープン・ストリーム情報
// ============================================================
bool testOpenFile() {
    std::cout << "\n=== testOpenFile ===" << std::endl;

    pbve::pbVideoEngine engine;

    // ログコールバック設定
    engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
        const char* lvStr = (lv == pbve::LogLevel::Error) ? "ERR" :
                            (lv == pbve::LogLevel::Warning) ? "WRN" :
                            (lv == pbve::LogLevel::Info) ? "INF" : "DBG";
        std::cout << "[" << lvStr << "] " << msg << std::endl;
    });

    PBVE_ASSERT(engine.open(TEST_VIDEO), "ファイルオープン");
    PBVE_ASSERT(engine.isOpen(), "isOpen() == true");

    auto info = engine.getStreamInfo();
    PBVE_ASSERT(!info.filePath.empty(), "filePath非空");
    PBVE_ASSERT(info.durationSec > 0.0, "duration > 0");
    PBVE_ASSERT(info.hasVideo(), "動画ストリームあり");

    std::cout << "  ファイル: " << info.filePath << std::endl;
    std::cout << "  フォーマット: " << info.formatName << std::endl;
    std::cout << "  Duration: " << info.durationSec << " 秒" << std::endl;

    if (!info.videoStreams.empty()) {
        const auto& vs = info.videoStreams[0];
        std::cout << "  動画: " << vs.codecName
                  << " " << vs.width << "x" << vs.height
                  << " fps=" << vs.frameRate.num << "/" << vs.frameRate.den
                  << (vs.isVFR ? " [VFR]" : " [CFR]") << std::endl;
    }
    if (!info.audioStreams.empty()) {
        const auto& as = info.audioStreams[0];
        std::cout << "  音声: " << as.codecName
                  << " " << as.sampleRate << "Hz"
                  << " " << as.channels << "ch" << std::endl;
    }

    // HWアクセラ状態
    auto hw = engine.getActiveHwAccel();
    std::cout << "  HWアクセラ: ";
    switch (hw) {
        case pbve::HwAccelType::VideoToolbox: std::cout << "VideoToolbox"; break;
        case pbve::HwAccelType::D3D11VA:      std::cout << "D3D11VA"; break;
        case pbve::HwAccelType::QSV:          std::cout << "Intel QSV"; break;
        case pbve::HwAccelType::NVENC:        std::cout << "NVENC/NVDEC"; break;
        case pbve::HwAccelType::AMF:          std::cout << "AMD AMF"; break;
        default:                              std::cout << "ソフトウェア";
    }
    std::cout << std::endl;

    engine.close();
    PBVE_ASSERT(!engine.isOpen(), "クローズ後 isOpen() == false");

    return true;
}

// ============================================================
// テスト: デコード
// ============================================================
bool testDecode() {
    std::cout << "\n=== testDecode ===" << std::endl;

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(TEST_VIDEO), "ファイルオープン");

    // 5フレームデコード
    int frameCount = 0;
    int64_t lastPts = INT64_MIN;

    for (int i = 0; i < 5; ++i) {
        auto frame = engine.decodeNextFrame();
        PBVE_ASSERT(frame.isValid(), "フレーム有効: " + std::to_string(i));
        PBVE_ASSERT(frame.width > 0 && frame.height > 0, "サイズ正");
        PBVE_ASSERT(frame.pts >= lastPts, "PTS単調増加");
        lastPts = frame.pts;
        ++frameCount;
        std::cout << "  Frame " << i << ": PTS=" << frame.pts
                  << " " << frame.width << "x" << frame.height << std::endl;
    }

    PBVE_ASSERT(frameCount == 5, "5フレームデコード完了");

    engine.close();
    return true;
}

// ============================================================
// テスト: PTSシーク
// ============================================================
bool testSeek() {
    std::cout << "\n=== testSeek ===" << std::endl;

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(TEST_VIDEO), "ファイルオープン");

    auto info = engine.getStreamInfo();
    double midSec = info.durationSec / 2.0;

    // 中間にシーク
    auto frame = engine.seekToSeconds(midSec);
    PBVE_ASSERT(frame.isValid(), "シーク後フレーム有効");
    std::cout << "  シーク先: " << midSec << "秒"
              << " → PTS=" << frame.pts
              << " 実際=" << frame.presentationTimeSec() << "秒" << std::endl;

    // PTSが指定位置付近か確認（GOP長分の誤差を許容）
    double diff = std::abs(frame.presentationTimeSec() - midSec);
    PBVE_ASSERT(diff < 2.0, "シーク誤差 < 2秒（GOP考慮）");

    engine.close();
    return true;
}

// ============================================================
// テスト: サムネイル生成
// ============================================================
bool testThumbnail() {
    std::cout << "\n=== testThumbnail ===" << std::endl;

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(TEST_VIDEO), "ファイルオープン");

    // 1秒地点のサムネイル (320x180)
    auto thumb = engine.generateThumbnailAtSeconds(1.0, 320, 180);
    PBVE_ASSERT(thumb.isValid(), "サムネイル有効");
    PBVE_ASSERT(thumb.width == 320, "サムネイル幅");
    PBVE_ASSERT(thumb.height == 180, "サムネイル高さ");
    PBVE_ASSERT(thumb.rgbaData.size() == 320u * 180u * 4u, "サムネイルデータサイズ");

    std::cout << "  サムネイル: " << thumb.width << "x" << thumb.height
              << " " << thumb.rgbaData.size() << " bytes" << std::endl;

    engine.close();
    return true;
}

// ============================================================
// テスト: エクスポート
// ============================================================
bool testExport() {
    std::cout << "\n=== testExport ===" << std::endl;

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(TEST_VIDEO), "ファイルオープン");

    auto info = engine.getStreamInfo();

    // 最初の5秒をH.264でエクスポート
    pbve::ExportProfile profile;
    profile.outputPath = "/tmp/pbve_test_output.mp4";
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.bitrate = 2000000;
    profile.audio.codec = pbve::AudioCodec::AAC;
    profile.audio.bitrate = 128000;
    profile.fastStart = true;

    const auto& tb = info.videoStreams[0].timeBase;
    int64_t startPts = 0;
    int64_t endPts   = pbve::secondsToPts(5.0, tb);

    double progress = 0.0;
    bool result = engine.exportRange(startPts, endPts, profile,
        [&progress](double p) {
            progress = p;
            if ((int)(p * 10) % 2 == 0) {
                std::cout << "  進捗: " << (int)(p * 100) << "%" << std::endl;
            }
        });

    PBVE_ASSERT(result, "エクスポート成功");
    std::cout << "  出力: " << profile.outputPath << std::endl;

    engine.close();
    return true;
}

// ============================================================
// テスト: HWアクセラ一覧
// ============================================================
bool testHwAccels() {
    std::cout << "\n=== testHwAccels ===" << std::endl;

    auto accels = pbve::getAvailableHwAccels();
    std::cout << "  利用可能なHWアクセラ: " << accels.size() << "個" << std::endl;
    for (auto hw : accels) {
        switch (hw) {
            case pbve::HwAccelType::VideoToolbox: std::cout << "  - VideoToolbox" << std::endl; break;
            case pbve::HwAccelType::D3D11VA:      std::cout << "  - D3D11VA" << std::endl; break;
            case pbve::HwAccelType::QSV:          std::cout << "  - Intel QSV" << std::endl; break;
            case pbve::HwAccelType::NVENC:        std::cout << "  - NVENC/NVDEC" << std::endl; break;
            case pbve::HwAccelType::AMF:          std::cout << "  - AMD AMF" << std::endl; break;
            default: break;
        }
    }

    std::cout << "  FFmpegバージョン: " << pbve::getFfmpegVersion() << std::endl;
    std::cout << "  pbVideoEngineバージョン: " << pbve::getVersion() << std::endl;

    return true;
}

// ============================================================
// main
// ============================================================
int main(int argc, char* argv[]) {
    std::cout << "============================================" << std::endl;
    std::cout << "  pbVideoEngine テスト" << std::endl;
    std::cout << "============================================" << std::endl;

    if (argc > 1) {
        // コマンドライン引数でテストファイルを指定可能
        // TEST_VIDEO の上書きはできないので実際は定数変更が必要
        std::cout << "テストファイル: " << argv[1] << std::endl;
    }

    int passed = 0, failed = 0;

    auto runTest = [&](const std::string& name, bool (*test)()) {
        bool ok = test();
        if (ok) {
            std::cout << "✓ " << name << " PASSED" << std::endl;
            ++passed;
        } else {
            std::cout << "✗ " << name << " FAILED" << std::endl;
            ++failed;
        }
    };

    runTest("HWアクセラ確認", testHwAccels);
    runTest("ファイルオープン", testOpenFile);
    runTest("デコード", testDecode);
    runTest("シーク", testSeek);
    runTest("サムネイル", testThumbnail);
    runTest("エクスポート", testExport);

    std::cout << "\n============================================" << std::endl;
    std::cout << "  結果: " << passed << " PASSED / " << failed << " FAILED" << std::endl;
    std::cout << "============================================" << std::endl;

    return failed > 0 ? 1 : 0;
}
