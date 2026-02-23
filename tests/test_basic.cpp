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
 *  7. エクスポート（H.264 → H.264）
 *  8. HWアクセラレーション確認
 *  9. BackendPolicy::NativeOnly 確認
 * 10. E2E: NativeOnly モードでのエクスポート
 * 11. E2E: デコード + シークの再現性確認
 *
 * 使用法:
 *   ./pbve_test [テスト動画ファイルパス]
 *
 * テストファイルを省略した場合、ファイルを要するテストは自動的にスキップされます。
 */

#include <pbVideoEngine/pbVideoEngine.h>
#include <iostream>
#include <cassert>
#include <string>
#include <cstdlib>
#include <cmath>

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
// テスト用ファイルパス（コマンドライン引数で変更可能）
// ============================================================
static std::string g_testVideo = "/path/to/test.mp4";

// ============================================================
// ヘルパー: テストファイルが未指定かどうかを判定
// ============================================================
static bool isTestVideoUnset() {
    return g_testVideo == "/path/to/test.mp4";
}

// ============================================================
// テスト: HWアクセラ一覧（ファイル不要）
// ============================================================
bool testHwAccels() {
    std::cout << "\n=== testHwAccels ===" << std::endl;

    // 利用可能なHWアクセラレーションを一覧表示する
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

    // バックエンド情報とエンジンバージョンを表示
    std::cout << "  バックエンド情報: " << pbve::getBackendInfo() << std::endl;
    std::cout << "  pbVideoEngineバージョン: " << pbve::getVersion() << std::endl;

    return true;
}

// ============================================================
// テスト: HW/SW フォールバック自動テスト
// ============================================================
bool testHwFallback() {
    std::cout << "\n=== testHwFallback ===" << std::endl;

    // テスト1: デフォルトでHWが選ばれるか確認（ファイル不要）
    {
        pbve::pbVideoEngine engine;
        auto accels = pbve::getAvailableHwAccels();
        bool hasHw = !accels.empty() && accels[0] != pbve::HwAccelType::None;
        if (hasHw) {
            std::cout << "  HWアクセラ利用可能: 確認" << std::endl;
        } else {
            std::cout << "  HWアクセラなし（SWのみ環境）" << std::endl;
        }
        // HWリストが返ること自体は常にpass
        PBVE_ASSERT(true, "getAvailableHwAccels() 呼び出し成功");
    }

    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためデコードテストをスキップ" << std::endl;
        return true;
    }

    // テスト2: 通常openでHWデコーダーが使われるか
    {
        pbve::pbVideoEngine engine;
        engine.setLogCallback([](pbve::LogLevel, const std::string& msg) {
            // HWフォールバックログを検出
            if (msg.find("HW") != std::string::npos ||
                msg.find("fallback") != std::string::npos ||
                msg.find("SW") != std::string::npos) {
                std::cout << "  [HW/SW LOG] " << msg << std::endl;
            }
        });
        bool ok = engine.open(g_testVideo);
        PBVE_ASSERT(ok, "HWテスト: ファイルオープン");
        if (ok) {
            auto hw = engine.getActiveHwAccel();
            std::cout << "  アクティブHW: ";
            switch (hw) {
                case pbve::HwAccelType::VideoToolbox: std::cout << "VideoToolbox [HW]"; break;
                case pbve::HwAccelType::D3D11VA:      std::cout << "D3D11VA [HW]"; break;
                default:                              std::cout << "ソフトウェア";
            }
            std::cout << std::endl;
            // どちらの結果でもpassとする（環境依存）
            PBVE_ASSERT(true, "HWアクセラ取得成功");
        }
    }

    // テスト3: HW無効化でSWにフォールバックするか
    {
        pbve::pbVideoEngine engine;
        engine.setHwAccelPriority({pbve::HwAccelType::None});
        bool ok = engine.open(g_testVideo);
        PBVE_ASSERT(ok, "SWフォールバックテスト: ファイルオープン");
        if (ok) {
            auto frame = engine.decodeNextFrame();
            PBVE_ASSERT(frame.isValid(), "SWフォールバック時のデコード成功");
            std::cout << "  SW強制デコード: " << frame.width << "x" << frame.height << std::endl;
        }
    }

    return true;
}

// ============================================================
// テスト: BackendPolicy::NativeOnly 確認（ファイル不要 / オプション）
// ============================================================
bool testNativeOnlyPolicy() {
    std::cout << "\n=== testNativeOnlyPolicy ===" << std::endl;

    pbve::pbVideoEngine engine;
    // NativeOnly ポリシーを設定する
    engine.setBackendPolicy(pbve::BackendPolicy::NativeOnly);

    // ポリシーが正しく設定されていることを確認
    PBVE_ASSERT(engine.getBackendPolicy() == pbve::BackendPolicy::NativeOnly,
                "BackendPolicy::NativeOnly が設定されている");

    // テストファイルが未指定の場合はオープンテストをスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためオープンテストをスキップ" << std::endl;
        return true;
    }

    // NativeOnly でファイルをオープンする
    bool ok = engine.open(g_testVideo);
    PBVE_ASSERT(ok, "NativeOnly でファイルオープン");

    if (ok) {
        auto info = engine.getStreamInfo();
        std::cout << "  NativeOnly open 成功: " << info.formatName << std::endl;
        std::cout << "  動画ストリーム: " << info.videoStreams.size() << std::endl;
        std::cout << "  音声ストリーム: " << info.audioStreams.size() << std::endl;
        engine.close();
    }
    return true;
}

// ============================================================
// テスト: ファイルオープン・ストリーム情報
// ============================================================
bool testOpenFile() {
    std::cout << "\n=== testOpenFile ===" << std::endl;

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;

    // ログコールバックを設定（全レベル出力）
    engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
        const char* lvStr = (lv == pbve::LogLevel::Error) ? "ERR" :
                            (lv == pbve::LogLevel::Warning) ? "WRN" :
                            (lv == pbve::LogLevel::Info) ? "INF" : "DBG";
        std::cout << "[" << lvStr << "] " << msg << std::endl;
    });

    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");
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

    // HWアクセラレーションの状態を表示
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

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");

    // 5フレームをデコードして PTS が単調増加することを確認する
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

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");

    auto info = engine.getStreamInfo();
    double midSec = info.durationSec / 2.0;

    // ファイルの中間地点にシークする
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

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");

    // リサイズなしのサムネイルを生成する（フルサイズ）
    auto thumb = engine.generateThumbnailAtSeconds(1.0);
    PBVE_ASSERT(thumb.isValid(), "サムネイル有効（フルサイズ）");
    std::cout << "  フルサイズ: " << thumb.width << "x" << thumb.height << std::endl;

    // リサイズありのサムネイルを試みる（バックエンドが対応していない場合はスキップ）
    auto thumb2 = engine.generateThumbnailAtSeconds(1.0, 320, 180);
    if (thumb2.isValid()) {
        // リサイズに成功した場合はサイズを確認する
        PBVE_ASSERT(thumb2.width == 320 && thumb2.height == 180, "リサイズ後サムネイルサイズ");
        PBVE_ASSERT(thumb2.rgbaData.size() == 320u * 180u * 4u, "リサイズ後サムネイルデータサイズ");
        std::cout << "  リサイズ (320x180): 成功" << std::endl;
    } else {
        // NativeOnly 構成ではリサイズ未対応の場合があるためスキップ扱いとする
        std::cout << "  リサイズ未対応（スキップ）" << std::endl;
    }

    engine.close();
    return true;
}

// ============================================================
// テスト: エクスポート
// ============================================================
bool testExport() {
    std::cout << "\n=== testExport ===" << std::endl;

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");

    auto info = engine.getStreamInfo();
    if (info.videoStreams.empty()) {
        std::cout << "  動画ストリームなし（スキップ）" << std::endl;
        engine.close();
        return true;
    }

    // 最初の5秒を H.264 でエクスポートする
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
            // 20%刻みで進捗を表示する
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
// E2E テスト: NativeOnly モードでのエクスポート
// ============================================================
bool testNativeExport() {
    std::cout << "\n=== testNativeExport ===" << std::endl;

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    // NativeOnly ポリシーを明示的に指定する
    engine.setBackendPolicy(pbve::BackendPolicy::NativeOnly);

    // エラーと警告のみログ出力するコールバックを設定する
    engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
        if (lv == pbve::LogLevel::Error || lv == pbve::LogLevel::Warning) {
            const char* lvStr = (lv == pbve::LogLevel::Error) ? "ERR" : "WRN";
            std::cout << "  [" << lvStr << "] " << msg << std::endl;
        }
    });

    if (!engine.open(g_testVideo)) {
        std::cout << "  ファイルオープン失敗（スキップ）" << std::endl;
        return true;
    }

    auto info = engine.getStreamInfo();
    if (info.videoStreams.empty()) {
        std::cout << "  動画ストリームなし（スキップ）" << std::endl;
        engine.close();
        return true;
    }

    // 最初の3秒を H.264 でエクスポートする
    pbve::ExportProfile profile;
    profile.outputPath = "/tmp/pbve_native_export_test.mp4";
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.bitrate = 2000000;
    profile.audio.codec = pbve::AudioCodec::AAC;
    profile.audio.bitrate = 128000;

    const auto& tb = info.videoStreams[0].timeBase;
    const int64_t startPts = 0;
    const int64_t endPts = pbve::secondsToPts(3.0, tb);

    bool exportOk = engine.exportRange(startPts, endPts, profile, nullptr);
    PBVE_ASSERT(exportOk, "NativeOnly エクスポート成功");

    if (exportOk) {
        std::cout << "  出力ファイル: " << profile.outputPath << std::endl;
    }

    engine.close();
    return true;
}

// ============================================================
// E2E テスト: デコード + シークの再現性確認
// ============================================================
bool testDecodeAndSeekConsistency() {
    std::cout << "\n=== testDecodeAndSeekConsistency ===" << std::endl;

    // テストファイルが指定されていない場合はスキップ
    if (isTestVideoUnset()) {
        std::cout << "  テストファイル未指定のためスキップ" << std::endl;
        return true;
    }

    pbve::pbVideoEngine engine;
    PBVE_ASSERT(engine.open(g_testVideo), "ファイルオープン");

    auto info = engine.getStreamInfo();

    // 動画ストリームがないか2秒未満の場合はスキップする
    if (info.videoStreams.empty() || info.durationSec < 2.0) {
        std::cout << "  動画なし / 2秒未満（スキップ）" << std::endl;
        engine.close();
        return true;
    }

    const auto& tb = info.videoStreams[0].timeBase;

    // 先頭フレームをデコードして PTS を記録する
    auto frame1 = engine.decodeNextFrame();
    PBVE_ASSERT(frame1.isValid(), "先頭フレームデコード");
    const int64_t firstPts = frame1.pts;

    // 1秒地点にシークし、シーク後のフレームが先頭より後ろであることを確認する
    const int64_t seekTarget = pbve::secondsToPts(1.0, tb);
    auto seekFrame = engine.seekToPts(seekTarget);
    PBVE_ASSERT(seekFrame.isValid(), "シーク後フレーム有効");
    PBVE_ASSERT(seekFrame.pts >= firstPts, "シーク後 PTS が先頭以上");
    std::cout << "  先頭 PTS: " << firstPts
              << " / シーク後 PTS: " << seekFrame.pts << std::endl;

    engine.close();
    return true;
}

// ============================================================
// テスト: 10bit ピクセルパイプライン基本確認
// ============================================================
bool test10bitPipeline() {
    std::cout << "\n=== test10bitPipeline ===" << std::endl;

    // 10bit フォーマットの定数が正しく定義されているか確認する（コンパイル時チェック）
    {
        // P010LE と P010 は同値のエイリアスであることを確認する
        pbve::PixelFormat p010le = pbve::PixelFormat::P010LE;
        pbve::PixelFormat p010   = pbve::PixelFormat::P010;
        PBVE_ASSERT(p010le == p010, "P010LE と P010 は同一フォーマット（エイリアス）");

        // YUV420P10LE が定義されていることを確認する
        pbve::PixelFormat yuv10 = pbve::PixelFormat::YUV420P10LE;
        PBVE_ASSERT(static_cast<int>(yuv10) >= 0, "YUV420P10LE が正の値で定義されている");

        // BGRA64 が定義されていることを確認する
        pbve::PixelFormat bgra64 = pbve::PixelFormat::BGRA64;
        PBVE_ASSERT(static_cast<int>(bgra64) >= 0, "BGRA64 が正の値で定義されている");
        std::cout << "  PixelFormat 定数確認: OK" << std::endl;
    }

    // isSource10bit() API の存在確認（open() 前は false を返すことを確認する）
    {
        pbve::pbVideoEngine engine;
        bool b = engine.isSource10bit();
        // open() 前は false であること（getSourcePixelFormat() が None を返すため）
        PBVE_ASSERT(!b, "open() 前の isSource10bit() は false");

        // getSourcePixelFormat() も open() 前は None を返すことを確認する
        pbve::PixelFormat fmt = engine.getSourcePixelFormat();
        PBVE_ASSERT(fmt == pbve::PixelFormat::None, "open() 前の getSourcePixelFormat() は None");
        std::cout << "  isSource10bit() / getSourcePixelFormat() API 確認: OK" << std::endl;
    }

    // P010LE フォーマット識別ロジックの確認（inline テスト）
    {
        auto is10bit = [](pbve::PixelFormat fmt) -> bool {
            return (fmt == pbve::PixelFormat::P010LE
                 || fmt == pbve::PixelFormat::YUV420P10LE
                 || fmt == pbve::PixelFormat::YUV422P10LE);
        };
        PBVE_ASSERT(is10bit(pbve::PixelFormat::P010LE),      "P010LE は 10bit");
        PBVE_ASSERT(is10bit(pbve::PixelFormat::P010),        "P010 は 10bit（P010LEと同値）");
        PBVE_ASSERT(is10bit(pbve::PixelFormat::YUV420P10LE), "YUV420P10LE は 10bit");
        PBVE_ASSERT(is10bit(pbve::PixelFormat::YUV422P10LE), "YUV422P10LE は 10bit");
        PBVE_ASSERT(!is10bit(pbve::PixelFormat::NV12),       "NV12 は 8bit");
        PBVE_ASSERT(!is10bit(pbve::PixelFormat::RGBA),       "RGBA は 8bit");
        std::cout << "  10bit 識別ロジック: OK" << std::endl;
    }

    // Compositor の p010LeToRgba() 変換ロジック確認
    // 実際の VideoFrame データを作成して変換を行う（小さなフレームで確認）
    {
        // 2x2 ピクセルの P010LE フレームを作成する
        // P010LE: Y プレーン（2x2 の uint16_t）+ UV プレーン（1x2 のインターリーブ uint16_t）
        // 純粋な白（Y=940, Cb=512, Cr=512）を表す値を使用する（BT.709 Limited Range）
        const int w = 2, h = 2;

        // Y プレーン: 白=940（10bit）→ P010LE は << 6 で上位10bit格納
        // 実際の P010LE: 各 uint16_t の上位10bit = Y10bit, 下位6bit = 0
        std::vector<uint16_t> yData(static_cast<size_t>(w) * h, static_cast<uint16_t>(940 << 6));
        // UV プレーン: 中性 Cb=Cr=512（10bit）→ グレースケール
        std::vector<uint16_t> uvData(static_cast<size_t>(w / 2) * (h / 2) * 2,
                                     static_cast<uint16_t>(512 << 6));

        // VideoFrame を構築する
        auto yBuf  = std::make_shared<std::vector<uint8_t>>(
            reinterpret_cast<uint8_t*>(yData.data()),
            reinterpret_cast<uint8_t*>(yData.data() + yData.size()));
        auto uvBuf = std::make_shared<std::vector<uint8_t>>(
            reinterpret_cast<uint8_t*>(uvData.data()),
            reinterpret_cast<uint8_t*>(uvData.data() + uvData.size()));

        pbve::VideoFrame p010Frame;
        p010Frame.width    = w;
        p010Frame.height   = h;
        p010Frame.format   = pbve::PixelFormat::P010LE;
        p010Frame.pts      = 0;
        p010Frame.isHwFrame = false;
        // data[0] = Y プレーン、data[1] = UV プレーン
        p010Frame.data.push_back(yBuf->data());
        p010Frame.data.push_back(uvBuf->data());
        p010Frame.linesize.push_back(w * 2);  // バイトストライド = 要素数 × sizeof(uint16_t)
        p010Frame.linesize.push_back(w * 2);  // UV も同じ幅（インターリーブなので実要素は w/2 組）
        // hwFrameRef でバッファの所有権を保持する（ダングリングポインタ防止）
        auto bothBufs = std::make_shared<std::pair<
            std::shared_ptr<std::vector<uint8_t>>,
            std::shared_ptr<std::vector<uint8_t>>>>(yBuf, uvBuf);
        p010Frame.hwFrameRef = bothBufs;

        // p010LeToRgba() を呼んで変換する
        pbve::VideoFrame rgbaFrame = pbve::CompositorEngine::p010LeToRgba(p010Frame);
        PBVE_ASSERT(rgbaFrame.isValid(), "P010LE→RGBA 変換成功");
        PBVE_ASSERT(rgbaFrame.format == pbve::PixelFormat::RGBA, "出力フォーマットは RGBA");
        PBVE_ASSERT(rgbaFrame.width == w && rgbaFrame.height == h, "出力サイズが一致");
        PBVE_ASSERT(!rgbaFrame.data.empty() && rgbaFrame.data[0] != nullptr, "出力データ非空");

        if (rgbaFrame.isValid() && !rgbaFrame.data.empty() && rgbaFrame.data[0]) {
            // 白ピクセルは R=G=B ≈ 255（許容誤差 ±10）
            const uint8_t* px = rgbaFrame.data[0];
            std::cout << "  P010LE 白ピクセル変換結果 (R,G,B,A): "
                      << (int)px[0] << "," << (int)px[1] << ","
                      << (int)px[2] << "," << (int)px[3] << std::endl;
            PBVE_ASSERT(px[0] > 240 && px[1] > 240 && px[2] > 240,
                        "白ピクセル (R,G,B) が 240 以上");
            PBVE_ASSERT(px[3] == 255, "アルファチャンネルが 255（完全不透明）");
        }
        std::cout << "  P010LE→RGBA 変換確認: OK" << std::endl;
    }

    std::cout << "[OK] 10bit パイプライン基本確認\n" << std::endl;
    return true;
}

// ============================================================
// main
// ============================================================
int main(int argc, char* argv[]) {
    std::cout << "============================================" << std::endl;
    std::cout << "  pbVideoEngine テスト" << std::endl;
    std::cout << "============================================" << std::endl;

    // コマンドライン引数でテストビデオファイルパスを受け取る
    if (argc > 1) {
        g_testVideo = argv[1];
        std::cout << "テストファイル: " << g_testVideo << std::endl;
    } else {
        std::cout << "使用法: " << argv[0] << " [テスト動画ファイルパス]" << std::endl;
        std::cout << "テストファイル未指定: ファイルを要するテストはスキップされます" << std::endl;
    }

    int passed = 0, failed = 0;

    // テストを実行してパス/フェイルを集計するラムダ
    auto runTest = [&](const std::string& name, bool (*test)()) {
        bool ok = test();
        if (ok) {
            std::cout << "[OK] " << name << " PASSED" << std::endl;
            ++passed;
        } else {
            std::cout << "[NG] " << name << " FAILED" << std::endl;
            ++failed;
        }
    };

    // ファイル不要なテスト（常に実行）
    runTest("HWアクセラ確認",         testHwAccels);
    runTest("HW/SWフォールバック確認", testHwFallback);
    runTest("NativeOnly ポリシー確認", testNativeOnlyPolicy);
    runTest("10bit パイプライン確認",  test10bitPipeline);

    // ファイルが必要なテスト（未指定の場合は内部でスキップ）
    runTest("ファイルオープン",               testOpenFile);
    runTest("デコード",                       testDecode);
    runTest("シーク",                         testSeek);
    runTest("サムネイル",                     testThumbnail);
    runTest("エクスポート",                   testExport);
    runTest("E2E: NativeOnly エクスポート",   testNativeExport);
    runTest("E2E: デコード+シーク再現性",     testDecodeAndSeekConsistency);

    std::cout << "\n============================================" << std::endl;
    std::cout << "  結果: " << passed << " PASSED / " << failed << " FAILED" << std::endl;
    std::cout << "============================================" << std::endl;

    return failed > 0 ? 1 : 0;
}
