/**
 * @file Types.h
 * @brief pbVideoEngine 共通型定義
 *
 * PTSベースのタイムライン管理、フレーム・音声データ構造、
 * エクスポートプロファイル等の基本型を定義する。
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <optional>

namespace pbve {

// ============================================================
// タイムベース・PTS型
// ============================================================

/// タイムベース（AVRational相当）
struct TimeBase {
    int num = 1;   ///< 分子
    int den = 1;   ///< 分母
};

/// PTSをsecondに変換
inline double ptsToSeconds(int64_t pts, const TimeBase& tb) {
    return static_cast<double>(pts) * tb.num / tb.den;
}

/// secondをPTSに変換
inline int64_t secondsToPts(double sec, const TimeBase& tb) {
    return static_cast<int64_t>(sec * tb.den / tb.num);
}

// ============================================================
// ピクセルフォーマット
// ============================================================

enum class PixelFormat {
    None = 0,
    YUV420P,     ///< 8bit YUV 4:2:0 平面
    YUV422P,     ///< 8bit YUV 4:2:2 平面
    YUV444P,     ///< 8bit YUV 4:4:4 平面
    YUV420P10LE, ///< 10bit YUV 4:2:0 平面 Little Endian (SW処理用)
    YUV422P10LE, ///< 10bit YUV 4:2:2 平面 Little Endian
    NV12,        ///< 8bit YUV 4:2:0 Semi-planar (HW用)
    NV21,        ///< 8bit YUV 4:2:0 Semi-planar
    P010LE,      ///< 10bit YUV 4:2:0 Semi-planar Little Endian (macOS/Windows HW出力)
    // P010 は P010LE の別名（macOS VideoToolboxは kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange）
    P010 = P010LE,
    BGRA,        ///< 8bit BGRA
    RGBA,        ///< 8bit RGBA
    BGRA64,      ///< 16bit BGRA（各チャンネル16bit、Compositor内部高精度処理用）
    // HWサーフェス
    VIDEOTOOLBOX,  ///< macOS VideoToolbox HWフレーム
    D3D11,         ///< Windows D3D11 HWフレーム
    CUDA,          ///< CUDA HWフレーム
    VAAPI,         ///< VAAPI HWフレーム
};

// ============================================================
// サンプルフォーマット
// ============================================================

enum class SampleFormat {
    None = 0,
    U8,          ///< 8bit unsigned int インターリーブ
    S16,         ///< 16bit signed int インターリーブ
    S32,         ///< 32bit signed int インターリーブ
    FLT,         ///< 32bit float インターリーブ
    DBL,         ///< 64bit double インターリーブ
    U8P,         ///< 8bit unsigned int 平面
    S16P,        ///< 16bit signed int 平面
    S32P,        ///< 32bit signed int 平面
    FLTP,        ///< 32bit float 平面
    DBLP,        ///< 64bit double 平面
    S64,         ///< 64bit signed int インターリーブ
    S64P,        ///< 64bit signed int 平面
};

// ============================================================
// 動画コーデック
// ============================================================

enum class VideoCodec {
    None = 0,
    H264,         ///< H.264 / AVC
    HEVC,         ///< H.265 / HEVC
    ProRes,       ///< Apple ProRes (422/4444等)
    VP8,          ///< VP8
    VP9,          ///< VP9
    AV1,          ///< AV1
    MPEG2Video,   ///< MPEG-2 Video
    MPEG4,        ///< MPEG-4 Part 2
    WMV3,         ///< WMV3 / Windows Media Video 9
    VC1,          ///< VC-1
    Theora,       ///< Theora
    MJPEG,        ///< Motion JPEG
    Copy,         ///< ストリームコピー（再エンコードなし）
};

// ============================================================
// 音声コーデック
// ============================================================

enum class AudioCodec {
    None = 0,
    PCM_S16LE,   ///< PCM 16bit signed little-endian
    PCM_S24LE,   ///< PCM 24bit signed little-endian
    PCM_S32LE,   ///< PCM 32bit signed little-endian
    PCM_F32LE,   ///< PCM 32bit float little-endian
    PCM_F64LE,   ///< PCM 64bit float little-endian
    AAC,         ///< AAC
    MP3,         ///< MP3
    Opus,        ///< Opus
    FLAC,        ///< FLAC
    Vorbis,      ///< Vorbis
    ALAC,        ///< ALAC (Apple Lossless)
    Copy,        ///< ストリームコピー
};

// ============================================================
// HWアクセラレーション種別
// ============================================================

enum class HwAccelType {
    None = 0,      ///< ソフトウェア処理
    VideoToolbox,  ///< macOS VideoToolbox
    D3D11VA,       ///< Windows D3D11 Video Acceleration
    QSV,           ///< Intel Quick Sync Video
    NVENC,         ///< NVIDIA NVENC/NVDEC
    AMF,           ///< AMD AMF
};

// ============================================================
// バックエンド制御
// ============================================================

/// 各OS実装を共通APIで切り替えるためのバックエンド選択ポリシー
enum class BackendPolicy {
    Auto = 0,    ///< OS ネイティブ API を自動選択（推奨）
    NativeOnly,  ///< macOS = VideoToolbox + AVFoundation、Windows = Media Foundation のみ使用
    // FfmpegOnly は現バージョンでは使用不可。将来バージョンで削除予定。
    // 使用した場合の動作は未定義。
    FfmpegOnly [[deprecated("FfmpegOnly は現バージョンでサポートされていません。Auto または NativeOnly を使用してください。")]],
};

// ============================================================
// VideoFrame
// ============================================================

/// デコード済みビデオフレーム
struct VideoFrame {
    int64_t pts = 0;           ///< プレゼンテーションタイムスタンプ
    TimeBase timeBase;         ///< タイムベース
    int width = 0;             ///< 幅[px]
    int height = 0;            ///< 高さ[px]
    PixelFormat format = PixelFormat::None;
    bool isHwFrame = false;    ///< HWサーフェス保持中か

    /// データ平面（最大4面）
    std::vector<uint8_t*> data;
    std::vector<int>      linesize;

    /// HWフレームの場合はshared_ptrでネイティブフレームを保持
    std::shared_ptr<void> hwFrameRef;

    bool isValid() const { return format != PixelFormat::None && width > 0 && height > 0; }
    double presentationTimeSec() const { return ptsToSeconds(pts, timeBase); }
};

// ============================================================
// AudioFrame
// ============================================================

/// デコード済みオーディオフレーム
struct AudioFrame {
    int64_t pts = 0;               ///< プレゼンテーションタイムスタンプ
    TimeBase timeBase;             ///< タイムベース
    int sampleRate = 0;            ///< サンプルレート[Hz]
    int channels = 0;              ///< チャンネル数（最大64）
    int numSamples = 0;            ///< このフレームのサンプル数
    SampleFormat format = SampleFormat::None;

    /// チャンネルレイアウト
    uint64_t channelLayout = 0;

    /// データ（平面形式の場合はchannels分、インターリーブは[0]のみ）
    std::vector<std::vector<uint8_t>> data;

    bool isValid() const { return format != SampleFormat::None && sampleRate > 0 && channels > 0; }
    double presentationTimeSec() const { return ptsToSeconds(pts, timeBase); }
    double durationSec() const {
        return sampleRate > 0 ? static_cast<double>(numSamples) / sampleRate : 0.0;
    }
};

// ============================================================
// カラースペース・HDR
// ============================================================

/// 色空間の原色（ITU-T H.273準拠）
enum class ColorPrimaries {
    Unspecified = 0,
    BT709       = 1,   ///< HDTV (Rec.709)
    BT470M      = 4,   ///< アナログNTSC
    BT470BG     = 5,   ///< アナログPAL/SECAM
    SMPTE170M   = 6,   ///< NTSC/SD
    SMPTE240M   = 7,   ///< 旧SMPTE HD
    Film        = 8,   ///< フィルム
    BT2020      = 9,   ///< Ultra HD (Rec.2020)
    SMPTE428    = 10,  ///< DCDM XYZ
    SMPTE431    = 11,  ///< DCI P3 (D61)
    SMPTE432    = 12,  ///< P3 D65 (Display P3)
};

/// 伝達特性（ガンマ / HLG / PQ）
enum class TransferCharacteristics {
    Unspecified  = 0,
    BT709        = 1,   ///< Rec.709 gamma
    Gamma22      = 4,   ///< gamma 2.2
    Gamma28      = 5,   ///< gamma 2.8
    SMPTE170M    = 6,   ///< SMPTE 170M
    SMPTE240M    = 7,   ///< SMPTE 240M
    Linear       = 8,   ///< リニア
    Log100       = 9,   ///< log 100:1
    Log316       = 10,  ///< log 316.23:1
    IEC61966     = 11,  ///< IEC 61966-2-4
    BT1361E      = 12,  ///< BT.1361 extended
    sRGB         = 13,  ///< sRGB / IEC 61966-2-1
    BT2020_10    = 14,  ///< BT.2020 10bit
    BT2020_12    = 15,  ///< BT.2020 12bit
    SMPTE2084    = 16,  ///< PQ (HDR10 / Dolby Vision)
    SMPTE428     = 17,  ///< DCDM
    ARIB_STD_B67 = 18,  ///< HLG (Hybrid Log-Gamma)
};

// ============================================================
// 色空間変換
// ============================================================

/// 出力色空間変換モード
enum class ColorSpaceConversion {
    None,            ///< 変換なし（ソースのまま出力）
    Auto,            ///< 自動（エンジンが最適な変換を選択）
    HDRtoSDR_Rec709, ///< HDR(PQ/HLG) → SDR BT.709 トーンマッピング
    BT2020_to_BT709, ///< BT.2020 → BT.709 ガンマ変換（SDR→SDR）
    HLG_to_SDR,      ///< HLG → SDR 線形変換
    PQ_to_SDR,       ///< PQ(ST2084) → SDR トーンマッピング
};

// ============================================================
// プレビュー品質モード
// ============================================================

/// プレビュー品質モード（高負荷時の解像度スケール）
/// decodeNextFrame() / seekToPts() 等で返す VideoFrame の解像度に影響する。
/// exportRange() / exportTimeline() には影響しない（常にフル解像度でエンコード）。
enum class PreviewQuality {
    Full,       ///< フル解像度（デフォルト）
    Half,       ///< 1/2 解像度（幅・高さ各 1/2、面積 1/4）
    Quarter,    ///< 1/4 解像度（幅・高さ各 1/4、面積 1/16）
    Thumbnail,  ///< サムネイルサイズ（幅・高さ各 1/8）
};

// ============================================================
// コンポジタ Tier（GPU / CPU 選択）
// ============================================================

/// コンポジタ実装 Tier
enum class CompositorTier {
    CpuFallback,  ///< CPU コンポジタ（現行、全環境対応）
    GpuMetal,     ///< Metal GPU コンポジタ（macOS 10.14+ / Apple Silicon）
    GpuD3D11,     ///< D3D11 GPU コンポジタ（Windows 10+、将来対応予定）
};

/// HDR → SDR トーンマッピング設定
struct ToneMappingParams {
    float maxDisplayLuminance  = 100.0f;   ///< 出力ディスプレイ輝度 (nits)
    float hdrMaxContentLight   = 1000.0f;  ///< HDRコンテンツ最大輝度 (nits)
    float hdrMaxFrameAvgLight  = 400.0f;   ///< HDRコンテンツ平均輝度 (nits)
    bool  useSdrBoost          = false;    ///< SDR側のブースト（0〜1で出力輝度を上げる）
};

// ============================================================
// StreamInfo
// ============================================================

/// 動画ストリーム情報
struct VideoStreamInfo {
    int streamIndex = -1;
    VideoCodec codec = VideoCodec::None;
    int width = 0;
    int height = 0;
    TimeBase timeBase;
    TimeBase frameRate;          ///< フレームレート（FPS = frameRate.num/frameRate.den）
    int64_t durationPts = 0;     ///< 総Duration[PTS単位]
    double durationSec = 0.0;
    int64_t bitrate = 0;         ///< [bps]
    PixelFormat pixelFormat = PixelFormat::None;
    bool isVFR = false;          ///< 可変フレームレートか
    ColorPrimaries        colorPrimaries        = ColorPrimaries::Unspecified;   ///< 色空間原色
    TransferCharacteristics transferCharacteristics = TransferCharacteristics::Unspecified; ///< 伝達特性
    bool                  isHDR                 = false;         ///< HDRコンテンツか（PQ/HLG検出時にtrue）
    std::string codecName;       ///< コーデック識別名
    std::string profile;         ///< コーデックプロファイル（例: "High"）
    std::vector<uint8_t> codecConfig;   ///< avcC/hvcC等のコーデック設定データ（コンテナ由来）
    int nalLengthSize = 4;              ///< length-prefixed NAL長フィールドバイト数（通常4）
    /// Optional OS-native compressed type (Windows: IMFMediaType). Retains codec
    /// attributes needed by WMV/VC-1 decoders that cannot be reconstructed from SPS/PPS.
    std::shared_ptr<void> nativeMediaType;
};

/// 音声ストリーム情報
struct AudioStreamInfo {
    int streamIndex = -1;
    AudioCodec codec = AudioCodec::None;
    int sampleRate = 0;
    int channels = 0;
    uint64_t channelLayout = 0;
    SampleFormat sampleFormat = SampleFormat::None;
    TimeBase timeBase;
    int64_t durationPts = 0;
    double durationSec = 0.0;
    int64_t bitrate = 0;
    std::string codecName;
    std::vector<uint8_t> codecConfig;   ///< AudioSpecificConfig 等のコーデック設定（AACデコーダのMF_MT_USER_DATA用）
};

/// ファイル全体の情報
struct StreamInfo {
    std::string filePath;
    std::string formatName;       ///< コンテナ形式（"mp4", "mov"等）
    double durationSec = 0.0;
    int64_t fileSize = 0;         ///< [bytes]

    std::vector<VideoStreamInfo> videoStreams;
    std::vector<AudioStreamInfo> audioStreams;

    /// デフォルト動画ストリームインデックス（-1=なし）
    int defaultVideoStreamIndex = -1;
    /// デフォルト音声ストリームインデックス（-1=なし）
    int defaultAudioStreamIndex = -1;

    bool hasVideo() const { return !videoStreams.empty(); }
    bool hasAudio() const { return !audioStreams.empty(); }
};

// ============================================================
// タイムコード (SMPTE)
// ============================================================

/// SMPTEタイムコード
struct Timecode {
    int hours   = 0;
    int minutes = 0;
    int seconds = 0;
    int frames  = 0;
    bool dropFrame = false;  ///< ドロップフレーム (29.97fps 用)

    bool isValid() const {
        return hours >= 0 && hours < 24
            && minutes >= 0 && minutes < 60
            && seconds >= 0 && seconds < 60
            && frames >= 0;
    }
};

/**
 * @brief seekToPtsAccurate() の精度・性能制御オプション
 *
 * デフォルト値で通常用途（サムネイル生成・カット点確定）に最適化されている。
 * エクスポートや高精度フレーム取得など特殊要件がある場合に調整する。
 */
struct SeekOptions {
    /// GOP内を最大何フレームまでデコードするか（-1 = 制限なし）
    /// 制限を超えた場合は最近傍フレームを返す（requireExactMatch=true なら無効フレーム）
    int maxDecodeFrames = -1;

    /// GOP内デコードの最大時間制限 [秒]（デフォルト: 2.0）
    /// この時間を超えた場合は最近傍フレームを返す
    double maxDecodeSeconds = 2.0;

    /// true の場合: 目的PTS に完全一致（tolerance以内）したフレームのみ返す
    /// 見つからなければ isValid() == false のフレームを返す
    /// false の場合: 最近傍フレームを返す（デフォルト、後方互換）
    bool requireExactMatch = false;
};

/// PTSをSMPTEタイムコードに変換
inline Timecode ptsToTimecode(int64_t pts, const TimeBase& tb, const TimeBase& fps) {
    if (fps.num <= 0 || fps.den <= 0) return {};
    double sec   = ptsToSeconds(pts, tb);
    if (sec < 0.0) sec = 0.0;
    double fpsVal = static_cast<double>(fps.num) / fps.den;

    // ドロップフレーム判定 (29.97 or 59.94)
    bool df = false;
    int nominalFps = static_cast<int>(fpsVal + 0.5);
    if ((nominalFps == 30 && fps.num == 30000 && fps.den == 1001) ||
        (nominalFps == 60 && fps.num == 60000 && fps.den == 1001)) {
        df = true;
    }

    int totalFrames;
    if (df && nominalFps == 30) {
        // SMPTE 29.97 ドロップフレーム計算
        int d = static_cast<int>(sec * 30000.0 / 1001.0);
        int dropFrames = 2;
        int framesPerMin = 30 * 60 - dropFrames;
        int framesPer10Min = 30 * 60 * 10 - dropFrames * 9;
        int D = d / framesPer10Min;
        int M = (d % framesPer10Min);
        int adj = dropFrames * 9 * D + dropFrames * ((M - dropFrames) / framesPerMin);
        totalFrames = d + adj;
    } else {
        totalFrames = static_cast<int>(sec * fpsVal + 0.5);
    }

    Timecode tc;
    tc.dropFrame = df;
    int fps_i = nominalFps > 0 ? nominalFps : 30;
    tc.frames  = totalFrames % fps_i;
    int totSec = totalFrames / fps_i;
    tc.seconds = totSec % 60;
    int totMin = totSec / 60;
    tc.minutes = totMin % 60;
    tc.hours   = totMin / 60;
    return tc;
}

/// SMPTEタイムコードをPTSに変換
inline int64_t timecodeToPts(const Timecode& tc, const TimeBase& tb, const TimeBase& fps) {
    if (fps.num <= 0 || fps.den <= 0) return 0;
    double fpsVal = static_cast<double>(fps.num) / fps.den;
    int nominalFps = static_cast<int>(fpsVal + 0.5);
    if (nominalFps <= 0) nominalFps = 30;

    int totalFrames = tc.frames
        + tc.seconds * nominalFps
        + tc.minutes * 60 * nominalFps
        + tc.hours   * 3600 * nominalFps;

    if (tc.dropFrame && nominalFps == 30) {
        int dropFrames = 2;
        int d = tc.minutes + tc.hours * 60;
        int dropped = dropFrames * (d - d / 10);
        totalFrames -= dropped;
    }

    double sec = static_cast<double>(totalFrames) / fpsVal;
    return secondsToPts(sec, tb);
}

/// タイムコードを "HH:MM:SS:FF" 文字列に変換
inline std::string timecodeToString(const Timecode& tc) {
    char buf[20];
    char sep = tc.dropFrame ? ';' : ':';
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d%c%02d",
        tc.hours, tc.minutes, tc.seconds, sep, tc.frames);
    return std::string(buf);
}

// ============================================================
// フレーム番号ユーティリティ
// ============================================================

/// フレーム番号をPTSに変換（CFR専用）
inline int64_t frameNumberToPts(int64_t frameNumber, const TimeBase& tb, const TimeBase& fps) {
    if (fps.num <= 0 || fps.den <= 0) return 0;
    // 1フレームのPTS長 = tb.den * fps.den / (tb.num * fps.num)
    double frameDurationSec = static_cast<double>(fps.den) / fps.num;
    return secondsToPts(frameNumber * frameDurationSec, tb);
}

/// PTSをフレーム番号に変換（CFR専用）
inline int64_t ptsToFrameNumber(int64_t pts, const TimeBase& tb, const TimeBase& fps) {
    if (fps.num <= 0 || fps.den <= 0) return 0;
    double sec = ptsToSeconds(pts, tb);
    double fpsVal = static_cast<double>(fps.num) / fps.den;
    return static_cast<int64_t>(sec * fpsVal + 0.5);
}

// ============================================================
// 音声ピーク（波形表示用）
// ============================================================

/// 音声ピークデータ（DAW波形表示用）
struct AudioPeakData {
    int channels = 0;            ///< チャンネル数
    int numBands = 0;            ///< バンド数（時間軸分割数）
    double startSec = 0.0;       ///< 解析開始時刻[秒]
    double endSec   = 0.0;       ///< 解析終了時刻[秒]

    /// ピーク値 [channels][numBands] — 正規化済み 0.0〜1.0
    std::vector<std::vector<float>> peak;
    /// RMS値 [channels][numBands] — 正規化済み 0.0〜1.0
    std::vector<std::vector<float>> rms;

    bool isValid() const { return channels > 0 && numBands > 0 && !peak.empty(); }
};

// ============================================================
// サムネイル
// ============================================================

/// サムネイル画像データ
struct Thumbnail {
    int64_t pts = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgbaData;  ///< RGBA 8bit ピクセルデータ

    bool isValid() const { return !rgbaData.empty() && width > 0; }
};

// ============================================================
// エクスポートプロファイル
// ============================================================

/// ProResプロファイル
enum class ProResProfile {
    Proxy    = 0,
    LT       = 1,
    Standard = 2,
    HQ       = 3,
    XQ       = 4,  ///< 4444 XQ
    _4444    = 4,  ///< ProRes 4444
};

/// 動画エンコード設定
struct VideoEncodeSettings {
    VideoCodec codec = VideoCodec::H264;
    int width = 0;       ///< 0=入力と同じ
    int height = 0;      ///< 0=入力と同じ
    TimeBase frameRate;  ///< 0/0=入力と同じ
    int bitrate = 0;     ///< [bps] 0=品質ベース
    int crf = 23;        ///< CRF値（H.264/H.265用）
    ProResProfile proResProfile = ProResProfile::HQ;
    PixelFormat pixelFormat = PixelFormat::None;  ///< None=自動
    HwAccelType preferredHwAccel = HwAccelType::None;  ///< None=自動選択
    bool allowHwFallback = true;  ///< HW失敗時のSWフォールバック許可
    bool lowLatency = false;     ///< Disable encoder reorder delay for timeline-constrained renders.
};

/// 音声エンコード設定
struct AudioEncodeSettings {
    AudioCodec codec = AudioCodec::AAC;
    int sampleRate = 0;       ///< 0=入力と同じ
    int channels = 0;         ///< 0=入力と同じ
    uint64_t channelLayout = 0;
    int bitrate = 128000;     ///< [bps]
    SampleFormat sampleFormat = SampleFormat::None;  ///< None=自動
};

/// エクスポート時に出力フレームへ重ねる画像（テロップ・ロゴなど）
struct OverlayImage {
    int x = 0;                 ///< 出力フレーム内の左上 X [px]
    int y = 0;                 ///< 出力フレーム内の左上 Y [px]
    int width = 0;             ///< 画像の幅 [px]
    int height = 0;            ///< 画像の高さ [px]
    std::vector<uint8_t> rgba; ///< width*height*4。RGBA 8bit・非乗算（ストレート）アルファ
};

/// 出力フレームごとに呼ばれ、そのフレームへ重ねる画像を返すコールバック。
/// timeSec はタイムライン上の時刻 [秒]、frameWidth/frameHeight は出力解像度。
/// 重ねる画像があれば out を埋めて true、無ければ false を返す。
/// exportTimelineRange() / exportTimeline() のエクスポートスレッドから呼ばれる。
using OverlayProvider =
    std::function<bool(double timeSec, int frameWidth, int frameHeight, OverlayImage& out)>;

/// エクスポートプロファイル全体
struct ExportProfile {
    std::string outputPath;
    VideoEncodeSettings video;
    AudioEncodeSettings audio;
    bool copyVideoStream = false;   ///< 動画ストリームをコピー（再エンコードなし）
    bool copyAudioStream = false;   ///< 音声ストリームをコピー
    bool fastStart = true;          ///< MP4 faststart（moov atomを先頭に）

    /// 外部音声PCMバッファ（設定時は元ビデオの音声の代わりに使用）
    /// FLTP形式: externalAudioData[ch][sample] = Float32
    std::vector<std::vector<float>> externalAudioData;
    int externalAudioChannels = 0;
    int externalAudioSampleRate = 0;

    /// キャンセル要求フラグ（呼び出し側所有・省略可／後方互換のため既定は nullptr）。
    /// 非 null を設定すると exportRange()/exportTimeline() 実行中にフレーム単位で
    /// 読み取られ、true になった時点で安全に中断する。中断時は出力を finalize せず
    /// false を返し、getLastError() が PbveError::ExportCancelled になる（呼び出し側は
    /// これでキャンセルと失敗を判別できる）。部分出力ファイルの削除は呼び出し側の責務。
    /// フラグの寿命はエクスポート完了まで呼び出し側が保証すること。
    std::atomic<bool>* cancelRequested = nullptr;

    /// 出力フレームへ重ねる画像の提供元（省略可）。exportTimelineRange()/exportTimeline()
    /// で、クリップの合成・暗転の後に各フレームへアルファブレンドする。
    OverlayProvider overlayProvider;
};

// ============================================================
// テロップオーバーレイ
// ============================================================

/// テロップ（drawtext）設定
struct TitleOverlay {
    std::string text;                    ///< テキスト内容
    std::string fontFile;                ///< フォントファイルパス（空=デフォルト）
    int fontSize = 24;                   ///< フォントサイズ[px]
    uint32_t colorRGBA = 0xFFFFFFFF;     ///< テキスト色（RGBA）
    int x = 0;                           ///< 左端X座標
    int y = 0;                           ///< 上端Y座標
    double startSec = 0.0;               ///< 表示開始時刻[秒]
    double endSec = 0.0;                 ///< 表示終了時刻[秒]（0=ファイル末まで）
};

// ============================================================
// エラー型
// ============================================================

// ============================================================
// リアルタイム再生状態
// ============================================================

/**
 * @brief リアルタイム再生状態
 *
 * getPlaybackState() が返す現在の再生エンジン状態。
 * UIのボタン状態管理・リアルタイム統合に使用する。
 */
enum class PlaybackState {
    Idle,        ///< 未開始 / stop() 後
    Playing,     ///< 再生中（startRealtimePlayback() 後）
    Paused,      ///< 一時停止中（pausePlayback() 後）
    Buffering,   ///< バッファリング中（パケットキューが不足している）
    EndOfStream, ///< ストリーム終端に達した
    Error,       ///< エラー状態
};

// ============================================================
// リアルタイム再生統計
// ============================================================

/**
 * @brief リアルタイム再生の統計情報
 *
 * getRealtimeStatistics() が返すパフォーマンス統計。
 * プロファイリング・デバッグ・QoS 監視に使用する。
 */
struct RealtimeStatistics {
    uint64_t droppedFrames   = 0;    ///< 遅延・バックプレッシャで破棄されたフレーム数
    uint64_t renderedFrames  = 0;    ///< 正常に表示されたフレーム数
    uint64_t totalFrames     = 0;    ///< コールバックに渡したフレーム総数（renderedFrames の別名）
    double   avgDecodeTimeMs = 0.0;  ///< 映像デコードの平均処理時間 [ms]
    double   avgLatencyMs    = 0.0;  ///< 平均 A/V レイテンシ [ms]（映像-音声間のズレ）
    double   currentFps      = 0.0;  ///< 現在の実効フレームレート [fps]
    int      videoQueueSize  = 0;    ///< 映像パケットキューの現在サイズ
    int      audioQueueSize  = 0;    ///< 音声パケットキューの現在サイズ
    int      videoQueueLimit = 60;   ///< 映像パケットキュー上限（バックプレッシャ設定値）
    int      audioQueueLimit = 60;   ///< 音声パケットキュー上限（バックプレッシャ設定値）
};

// ============================================================
// エラー型
// ============================================================

enum class PbveError {
    None = 0,
    FileNotFound,
    InvalidFormat,
    CodecNotFound,
    HwAccelFailed,
    DecodeFailed,
    EncodeFailed,
    SeekFailed,
    FilterFailed,
    InvalidArgument,
    NotInitialized,
    EndOfStream,
    IoError,
    Unknown,
    HwDecoderUnavailable,  ///< HWデコーダー非対応（SWフォールバック済み）
    SwFallbackUsed,        ///< SWフォールバックで動作中
    ExportCancelled,       ///< エクスポートがキャンセルされた
    NotSupported,          ///< この操作は現バージョンでサポートされていません
};

/// エラーを文字列に変換
const char* errorToString(PbveError err);

// ============================================================
// マルチトラック音声ミキサー関連型
// ============================================================

/// 音声トラックのミックス設定（1トラック分）
struct AudioTrackMixSettings {
    int   trackIndex = 0;     ///< 音声トラックインデックス（0始まり）
    float volume     = 1.0f;  ///< ボリューム倍率 (0.0=無音, 1.0=原音, 2.0=約+6dB)
    float pan        = 0.0f;  ///< パン (-1.0=左端, 0.0=中央, 1.0=右端)
    bool  muted      = false; ///< ミュート（trueの場合このトラックの出力を0にする）
    bool  solo       = false; ///< ソロ（trueのトラックが1つでもあれば、そのトラックのみ出力）
};

/// ミキシング後の AudioFrame を受け取るコールバック型
using MixedAudioCallback = std::function<void(const AudioFrame& mixedFrame)>;

// ============================================================
// コールバック型
// ============================================================

/// エクスポート進捗コールバック (0.0〜1.0)
using ProgressCallback = std::function<void(double progress)>;

/// ログコールバック
enum class LogLevel { Debug, Info, Warning, Error };
using LogCallback = std::function<void(LogLevel level, const std::string& message)>;

} // namespace pbve
