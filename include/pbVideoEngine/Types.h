/**
 * @file Types.h
 * @brief pbVideoEngine 共通型定義
 *
 * PTSベースのタイムライン管理、フレーム・音声データ構造、
 * エクスポートプロファイル等の基本型を定義する。
 */

#pragma once

#include <cstdint>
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
    YUV420P10LE, ///< 10bit YUV 4:2:0 平面
    YUV422P10LE, ///< 10bit YUV 4:2:2 平面
    NV12,        ///< 8bit YUV 4:2:0 Semi-planar (HW用)
    NV21,        ///< 8bit YUV 4:2:0 Semi-planar
    P010LE,      ///< 10bit YUV 4:2:0 Semi-planar (HW用)
    BGRA,        ///< 8bit BGRA
    RGBA,        ///< 8bit RGBA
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
    Auto = 0,     ///< OSネイティブを優先（プラットフォーム自動選択）
    NativeOnly,   ///< OSネイティブ実装のみを使用（FFmpegフォールバック禁止）
    FfmpegOnly,   ///< 予約（現バージョンでは使用不可）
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
    std::string codecName;       ///< コーデック識別名
    std::string profile;         ///< コーデックプロファイル（例: "High"）
    std::vector<uint8_t> codecConfig;   ///< avcC/hvcC等のコーデック設定データ（コンテナ由来）
    int nalLengthSize = 4;              ///< length-prefixed NAL長フィールドバイト数（通常4）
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

/// エクスポートプロファイル全体
struct ExportProfile {
    std::string outputPath;
    VideoEncodeSettings video;
    AudioEncodeSettings audio;
    bool copyVideoStream = false;   ///< 動画ストリームをコピー（再エンコードなし）
    bool copyAudioStream = false;   ///< 音声ストリームをコピー
    bool fastStart = true;          ///< MP4 faststart（moov atomを先頭に）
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
};

/// エラーを文字列に変換
const char* errorToString(PbveError err);

// ============================================================
// コールバック型
// ============================================================

/// エクスポート進捗コールバック (0.0〜1.0)
using ProgressCallback = std::function<void(double progress)>;

/// ログコールバック
enum class LogLevel { Debug, Info, Warning, Error };
using LogCallback = std::function<void(LogLevel level, const std::string& message)>;

} // namespace pbve
