# pbVideoEngine APIリファレンス

> バージョン: 1.0
> 最終更新: 2026-02-19
> ライセンス: LGPL安全構成（商用利用可）

---

## 目次

1. [概要・ライブラリの目的](#1-概要ライブラリの目的)
2. [対応環境](#2-対応環境)
3. [対応コーデック一覧](#3-対応コーデック一覧)
4. [HWアクセラレーション対応表](#4-hwアクセラレーション対応表)
5. [クラスリファレンス](#5-クラスリファレンス)
   - [pbVideoEngine](#51-pbvideoengine（メインクラス）)
   - [Demuxer](#52-demuxer)
   - [VideoDecoder / AudioDecoder](#53-videodecoder--audiodecoder)
   - [VideoEncoder / AudioEncoder / Muxer](#54-videoencoder--audioencoder--muxer)
   - [AudioProcessor](#55-audioprocessor)
   - [FilterGraph](#56-filtergraph)
   - [FrameCache](#57-framecache)
   - [TimelineController](#58-timelinecontroller)
   - [HwAccelManager](#59-hwaccelmanager)
6. [型定義リファレンス](#6-型定義リファレンス)
   - [VideoFrame](#61-videoframe)
   - [AudioFrame](#62-audioframe)
   - [StreamInfo / VideoStreamInfo / AudioStreamInfo](#63-streaminfo--videostreaminfo--audiostreaminfo)
   - [Thumbnail](#64-thumbnail)
   - [ExportProfile / VideoEncodeSettings / AudioEncodeSettings](#65-exportprofile--videoencodesettings--audioencodesettings)
   - [RawPacket / EncodedPacket](#66-rawpacket--encodedpacket)
   - [AudioConvertParams](#67-audioconvertparams)
   - [FilterConfig](#68-filterconfig)
   - [EditRange](#69-editrange)
   - [TimeBase](#610-timebase)
7. [列挙型リファレンス](#7-列挙型リファレンス)
   - [VideoCodec](#71-videocodec)
   - [AudioCodec](#72-audiocodec)
   - [HwAccelType](#73-hwacceltype)
   - [PixelFormat](#74-pixelformat)
   - [SampleFormat](#75-sampleformat)
   - [ProResProfile](#76-proresprofile)
   - [PbveError](#77-pbveerror)
   - [LogLevel](#78-loglevel)
8. [グローバル関数](#8-グローバル関数)
9. [コード例](#9-コード例)
   - [基本使用例（デコード）](#91-基本使用例デコード)
   - [PTSシーク](#92-ptsシーク)
   - [エクスポート](#93-エクスポート)
   - [サムネイル生成](#94-サムネイル生成)
   - [テロップ挿入](#95-テロップ挿入)
   - [スロー再生エクスポート](#96-スロー再生エクスポート)
   - [低レベルAPI使用例（Demuxer + Decoder 直接操作）](#97-低レベルapi使用例demuxer--decoder-直接操作)
10. [LGPL商用利用ガイドライン](#10-lgpl商用利用ガイドライン)
11. [設計思想](#11-設計思想)
12. [エラーハンドリング](#12-エラーハンドリング)
13. [スレッドセーフ注意事項](#13-スレッドセーフ注意事項)

---

## 1. 概要・ライブラリの目的

**pbVideoEngine** は、FFmpegをバックエンドに持つクロスプラットフォーム動画・音声処理ライブラリです。
macOS Apple Silicon および Windows 10以降を対象とし、以下の機能を提供します。

| カテゴリ | 機能 |
|---|---|
| デコード | H.264, HEVC, ProRes, VP8/9, AV1, MPEG-2/4, WMV, Theora, MJPEG |
| エンコード | H.264, HEVC, ProRes, VP8/9, AV1, MPEG-2/4,各種PCM, AAC, MP3, Opus, FLAC, ALAC |
| HWアクセラレーション | VideoToolbox (macOS), D3D11VA / QSV / NVENC / AMF (Windows) |
| フィルタ | スロー再生, CFR変換, スケール, テロップ挿入 (libavfilter) |
| タイムライン | PTSベース選択範囲管理, GOP跨ぎシーク, VFR対応 |
| キャッシュ | PTSベースLRUフレームキャッシュ |
| 音声処理 | サンプルレート変換, ビット深度変換, チャンネルリマップ (swresample) |

すべてのタイミング管理は **PTSとtime_base** の組み合わせで行われ、フレーム番号による管理は一切行いません。

---

## 2. 対応環境

| 項目 | 要件 |
|---|---|
| macOS | Apple Silicon (M1以降), macOS 12 Monterey以降推奨 |
| Windows | Windows 10 バージョン1903以降 (64bit) |
| コンパイラ (macOS) | Apple Clang 14以降 (C++17) |
| コンパイラ (Windows) | MSVC 2022 / Clang-cl (C++17) |
| FFmpeg | 6.x 以降 (libavcodec, libavformat, libavfilter, libswresample, libswscale) |
| ビルドシステム | CMake 3.21以降 |

---

## 3. 対応コーデック一覧

### 動画コーデック

| コーデック | デコード | エンコード | 備考 |
|---|---|---|---|
| H.264 / AVC | ○ | ○ | HWアクセラレーション対応 |
| H.265 / HEVC | ○ | ○ | HWアクセラレーション対応 |
| Apple ProRes | ○ | ○ | Proxy / LT / Standard / HQ / 4444 |
| VP8 | ○ | ○ | WebM向け |
| VP9 | ○ | ○ | WebM向け, HWデコード対応 |
| AV1 | ○ | ○ | 次世代コーデック |
| MPEG-2 Video | ○ | ○ | DVD / MPEG-TS素材 |
| MPEG-4 Part 2 | ○ | ○ | 旧世代素材 |
| WMV3 / WMV9 | ○ | - | Windows Media Video |
| VC-1 | ○ | - | Blu-ray / VC-1素材 |
| Theora | ○ | ○ | OGV向け |
| Motion JPEG | ○ | ○ | 監視カメラ等 |
| ストリームコピー | - | ○ | 再エンコードなしコピー |

### 音声コーデック

| コーデック | デコード | エンコード | 備考 |
|---|---|---|---|
| PCM S16LE | ○ | ○ | 16bit符号付き |
| PCM S24LE | ○ | ○ | 24bit符号付き |
| PCM S32LE | ○ | ○ | 32bit符号付き |
| PCM F32LE | ○ | ○ | 32bit浮動小数点 |
| PCM F64LE | ○ | ○ | 64bit浮動小数点 |
| AAC | ○ | ○ | FFmpeg native encoder |
| MP3 | ○ | ○ | libmp3lame使用 |
| Opus | ○ | ○ | WebM / OGG向け |
| FLAC | ○ | ○ | ロスレス |
| Vorbis | ○ | ○ | OGG向け |
| ALAC | ○ | ○ | Apple Lossless |
| ストリームコピー | - | ○ | 再エンコードなしコピー |

---

## 4. HWアクセラレーション対応表

### デコード

| HWアクセル | プラットフォーム | 対応コーデック |
|---|---|---|
| VideoToolbox | macOS Apple Silicon | H.264, HEVC, ProRes, VP9 |
| D3D11VA | Windows 10+ | H.264, HEVC, VP9, AV1 |
| QSV (Intel) | Windows (Intel CPU/GPU) | H.264, HEVC, VP9, AV1 |
| NVENC/NVDEC | Windows (NVIDIA GPU) | H.264, HEVC, VP9, AV1 |
| AMF | Windows (AMD GPU) | H.264, HEVC |

### エンコード

| HWアクセル | プラットフォーム | 対応コーデック |
|---|---|---|
| VideoToolbox | macOS Apple Silicon | H.264, HEVC, ProRes |
| D3D11VA | Windows 10+ | H.264, HEVC |
| QSV (Intel) | Windows (Intel CPU/GPU) | H.264, HEVC, VP9, AV1 |
| NVENC | Windows (NVIDIA GPU) | H.264, HEVC, AV1 |
| AMF | Windows (AMD GPU) | H.264, HEVC |

HW失敗時は自動的にSWエンコーダ/デコーダへフォールバックします（`allowHwFallback = true` のとき）。

---

## 5. クラスリファレンス

全クラスは `namespace pbve` 内に定義されています。
ヘッダのインクルード:

```cpp
#include <pbVideoEngine/pbVideoEngine.h>  // メインクラス（これだけで全型も使用可）
#include <pbVideoEngine/Types.h>          // 型・列挙型のみ使用する場合
```

---

### 5.1 `pbVideoEngine`（メインクラス）

**ヘッダ:** `include/pbVideoEngine/pbVideoEngine.h`

動画・音声ファイルのデコード・編集・エクスポートを行うメインエントリポイントです。
内部で `Demuxer`, `VideoDecoder`, `AudioDecoder`, `FilterGraph`, `FrameCache`, `TimelineController`, `HwAccelManager` を統合管理します。

コピーは禁止されており、ムーブのみ可能です（`unique_ptr`によるPImplパターン）。

#### コンストラクタ / デストラクタ

```cpp
pbVideoEngine();
~pbVideoEngine();
pbVideoEngine(pbVideoEngine&&) noexcept;
pbVideoEngine& operator=(pbVideoEngine&&) noexcept;
```

#### 初期化・設定

| メソッド | 説明 |
|---|---|
| `void setLogCallback(LogCallback cb)` | ログコールバックを設定する |
| `void setHwAccelPriority(const std::vector<HwAccelType>& types)` | HWアクセラレーションの優先順位を設定する（先頭が最優先） |
| `void setFrameCacheSize(int maxFrames)` | フレームキャッシュ最大数を設定する（デフォルト: 30フレーム） |

#### ファイル操作

| メソッド | 説明 |
|---|---|
| `bool open(const std::string& path)` | ファイルを開く。失敗時は `false`、`getLastError()` で詳細取得 |
| `void close()` | ファイルを閉じてリソースを解放する |
| `bool isOpen() const` | ファイルが開かれているか |
| `PbveError getLastError() const` | 最後に発生したエラーコードを取得する |
| `std::string getLastErrorMessage() const` | 最後に発生したエラーメッセージ文字列を取得する |

#### ストリーム情報

| メソッド | 説明 |
|---|---|
| `StreamInfo getStreamInfo() const` | ストリーム情報（コーデック・フォーマット・解像度等）を取得する |
| `HwAccelType getActiveHwAccel() const` | 現在アクティブなHWアクセル種別を取得する（`None`=SW処理） |

#### 動画デコード

| メソッド | 説明 |
|---|---|
| `VideoFrame decodeNextFrame()` | 次のビデオフレームをデコードする。EOS/エラー時は `isValid()==false` |
| `VideoFrame seekToPts(int64_t pts)` | 指定PTSに最も近いキーフレームにシークしてフレームを返す。GOP跨ぎは自動処理 |
| `VideoFrame seekToSeconds(double seconds)` | 指定秒数にシークしてフレームを返す |

#### 音声デコード

| メソッド | 説明 |
|---|---|
| `AudioFrame decodeNextAudio()` | 次のオーディオフレームをデコードする。EOS/エラー時は `isValid()==false` |
| `AudioFrame seekAudioToPts(int64_t pts)` | 音声を指定PTSにシークする |

#### エクスポート

| メソッド | 説明 |
|---|---|
| `bool exportRange(int64_t startPts, int64_t endPts, const ExportProfile& profile, ProgressCallback progressCb = nullptr)` | 指定PTS範囲をエクスポートする |
| `bool exportRangeSeconds(double startSec, double endSec, const ExportProfile& profile, ProgressCallback progressCb = nullptr)` | 指定秒数範囲をエクスポートする（秒版） |

#### サムネイル生成

| メソッド | 説明 |
|---|---|
| `Thumbnail generateThumbnail(int64_t pts, int width = 0, int height = 0)` | 指定PTSのサムネイル（RGBA 8bit）を生成する。`width/height=0`は動画と同サイズ |
| `Thumbnail generateThumbnailAtSeconds(double seconds, int width = 0, int height = 0)` | 指定秒数のサムネイルを生成する（秒版） |

#### テロップ挿入

| メソッド | 説明 |
|---|---|
| `void addTitleOverlay(const TitleOverlay& overlay)` | テロップオーバーレイを追加する（`exportRange` 実行時に適用） |
| `void clearTitleOverlays()` | 全テロップをクリアする |

#### CFR変換・スロー再生

| メソッド | 説明 |
|---|---|
| `void setCfrConversion(bool enabled, TimeBase targetFps = {30, 1})` | デコード出力をCFR（一定フレームレート）に変換する設定 |
| `void setSlowPlaybackRatio(double ratio)` | スロー再生用PTSスケールを設定する（例: `0.5` = 0.5倍速） |

#### ネスト型: `TitleOverlay`

```cpp
struct TitleOverlay {
    std::string text;            // テキスト内容
    std::string fontFile;        // フォントファイルパス（空=デフォルトフォント）
    int fontSize = 24;           // フォントサイズ [px]
    uint32_t colorRGBA = 0xFFFFFFFF;  // テキスト色（RGBA 32bit）
    int x = 0;                   // 左端X座標 [px]
    int y = 0;                   // 上端Y座標 [px]
    double startSec = 0.0;       // 表示開始時刻 [秒]
    double endSec = 0.0;         // 表示終了時刻 [秒]（0=ファイル末尾まで）
};
```

---

### 5.2 `Demuxer`

**ヘッダ:** `include/pbVideoEngine/Demuxer.h`

コンテナファイルのデマルチプレクサです。FFmpegの `AVFormatContext` を管理し、動画・音声パケットをストリームごとに分離します。

コピー禁止（ムーブ不可）。低レベルAPIとして `pbVideoEngine` から内部的に使用されますが、直接使用することも可能です。

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool open(const std::string& path)` | ファイルを開いてストリーム情報を解析する |
| `void close()` | ファイルを閉じる |
| `StreamInfo getStreamInfo() const` | ストリーム情報を取得する |
| `RawPacket readNextPacket()` | 次のパケットを読み出す。EOS/エラー時は `isValid()==false` |
| `bool seekToPts(int streamIndex, int64_t pts)` | 指定ストリームの指定PTSの最近接キーフレームにシークする |
| `int getDefaultVideoStreamIndex() const` | デフォルト動画ストリームインデックスを取得する |
| `int getDefaultAudioStreamIndex() const` | デフォルト音声ストリームインデックスを取得する |
| `AVFormatContext* getFormatContext() const` | 内部 `AVFormatContext` ポインタを返す（`Decoder` の初期化に使用） |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.3 `VideoDecoder` / `AudioDecoder`

**ヘッダ:** `include/pbVideoEngine/Decoder.h`

動画・音声ストリームのデコーダです。HW優先でデコーダを初期化し、失敗時はSWにフォールバックします。

#### `VideoDecoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(AVStream* stream, HwAccelManager* hwAccelMgr, const std::vector<HwAccelType>& priority = {})` | デコーダを初期化する。`hwAccelMgr=nullptr` でSW強制 |
| `void flush()` | デコーダのバッファをフラッシュする（シーク後に必ず呼ぶ） |
| `VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet)` | パケットを送信してデコード済みフレームを受け取る |
| `VideoFrame drain()` | EOS後に残存するフレームを取り出す（ドレイン処理） |
| `HwAccelType getActiveHwAccel() const` | アクティブなHWアクセル種別を返す |
| `std::string getDecoderName() const` | 使用中のFFmpegデコーダ名を返す（例: `"h264_videotoolbox"`） |
| `void close()` | デコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

#### `AudioDecoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(AVStream* stream)` | デコーダを初期化する（音声はHWアクセラレーション非対応） |
| `void flush()` | バッファをフラッシュする（シーク後に呼ぶ） |
| `AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet)` | パケットを送信してオーディオフレームを受け取る |
| `AudioFrame drain()` | ドレイン処理 |
| `std::string getDecoderName() const` | 使用中のFFmpegデコーダ名を返す |
| `void close()` | デコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.4 `VideoEncoder` / `AudioEncoder` / `Muxer`

**ヘッダ:** `include/pbVideoEngine/Encoder.h`

動画・音声エンコーダと、コンテナへの書き出しを担当するMuxerです。

#### `VideoEncoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const VideoEncodeSettings& settings, HwAccelManager* hwAccelMgr, AVFormatContext* outFormatCtx)` | エンコーダを初期化する。`outFormatCtx` にストリームを追加する |
| `EncodedPacket encode(const VideoFrame& frame)` | ビデオフレームをエンコードする。まだパケットがない場合は `isValid()==false` |
| `EncodedPacket drain()` | 残パケットをフラッシュするドレイン処理 |
| `HwAccelType getActiveHwAccel() const` | アクティブなHWアクセル種別を返す |
| `std::string getEncoderName() const` | 使用中のFFmpegエンコーダ名を返す（例: `"h264_nvenc"`） |
| `void close()` | エンコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

#### `AudioEncoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const AudioEncodeSettings& settings, AVFormatContext* outFormatCtx)` | エンコーダを初期化する |
| `EncodedPacket encode(const AudioFrame& frame)` | オーディオフレームをエンコードする |
| `EncodedPacket drain()` | ドレイン処理 |
| `std::string getEncoderName() const` | 使用中のFFmpegエンコーダ名を返す |
| `void close()` | エンコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

#### `Muxer` メソッド一覧

エンコード済みパケットをコンテナファイルに書き出します。内部で `av_interleaved_write_frame` によるPTS/DTS調整を行います。

| メソッド | 説明 |
|---|---|
| `bool open(const std::string& outputPath, const std::string& formatName = "")` | 出力ファイルを開く。`formatName` が空の場合は拡張子から自動判定 |
| `bool writeHeader()` | コンテナヘッダを書き込む（`VideoEncoder::init` / `AudioEncoder::init` の後に呼ぶ） |
| `bool writePacket(const EncodedPacket& packet)` | エンコード済みパケットを書き込む |
| `bool finalize()` | トレーラを書き込んでファイルを閉じる |
| `AVFormatContext* getFormatContext() const` | 内部 `AVFormatContext` ポインタを返す |
| `void close()` | Muxerを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.5 `AudioProcessor`

**ヘッダ:** `include/pbVideoEngine/AudioProcessor.h`

FFmpegの `swresample` ライブラリを使った音声変換プロセッサです。
サンプルレート変換・ビット深度変換・チャンネルリマップ・フォーマット変換を行います。
また、**Audioマスタークロック**として動画PTSとの同期基準を提供します。

#### 対応変換範囲

| 項目 | 範囲 |
|---|---|
| サンプルレート | 8000Hz 〜 192000Hz（任意） |
| チャンネル数 | 1ch 〜 64ch |
| ビット深度 | U8 / S16 / S32 / FLT / DBL |
| フォーマット形式 | インターリーブ / 平面（相互変換対応） |

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const AudioConvertParams& params)` | 変換コンテキストを初期化する |
| `AudioFrame convert(const AudioFrame& input)` | 音声フレームを変換する |
| `AudioFrame flush()` | 残留サンプルをフラッシュする（EOS時に呼ぶ）。残留なし時は `isValid()==false` |
| `double getMasterClockSeconds() const` | 最後に処理した音声フレームの時刻（秒）を返す（マスタークロック用） |
| `void reset()` | 変換コンテキストをリセットする（シーク後に呼ぶ） |
| `void close()` | プロセッサを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.6 `FilterGraph`

**ヘッダ:** `include/pbVideoEngine/FilterGraph.h`

FFmpegの `libavfilter` を使ったビデオフィルタグラフです。
`buffersrc` → フィルタチェーン → `buffersink` の構成でフレームを処理します。

#### 主な用途

- スロー再生: `setpts=2.0*PTS` 等のPTSスケーリング
- CFR変換: VFR素材を一定フレームレートに変換
- スケール変換: `scale=1920:1080`
- テロップ挿入: `drawtext` フィルタによるテキストオーバーレイ

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const FilterConfig& config)` | フィルタグラフを初期化する |
| `bool pushFrame(const VideoFrame& frame)` | フレームをフィルタグラフに送る |
| `VideoFrame pullFrame()` | フィルタ処理済みフレームを取り出す。まだなければ `isValid()==false` |
| `VideoFrame drain()` | EOS後の残フレームをドレインする |
| `void reset()` | フィルタグラフをリセットする（シーク後に呼ぶ） |
| `void close()` | フィルタグラフを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |
| `void setSlowPlayback(double ratio)` | スロー再生フィルタを設定する（例: `0.5` = 0.5倍速） |
| `void setCfrConversion(TimeBase fps)` | CFR変換フィルタを設定する |
| `static std::string buildDrawtextFilter(...)` | drawtext フィルタ文字列を生成するユーティリティ（内部使用） |

#### `buildDrawtextFilter` シグネチャ

```cpp
static std::string buildDrawtextFilter(
    const std::string& text,      // テキスト内容
    const std::string& fontFile,  // フォントファイルパス
    int fontSize,                 // フォントサイズ
    uint32_t colorRGBA,           // テキスト色（RGBA）
    int x, int y,                 // 表示位置
    double startSec,              // 表示開始時刻 [秒]
    double endSec                 // 表示終了時刻 [秒]
);
```

---

### 5.7 `FrameCache`

**ヘッダ:** `include/pbVideoEngine/FrameCache.h`

PTSをキーとしたLRU（Least Recently Used）ビデオフレームキャッシュです。
スレッドセーフに設計されています。

シーク後の連続再生や同一PTS サムネイル生成の重複デコードを防ぎます。

#### コンストラクタ

```cpp
explicit FrameCache(int maxFrames = 30);  // デフォルト30フレームキャッシュ
```

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `void put(const VideoFrame& frame)` | フレームをキャッシュに追加する。上限超過時はLRUで古いフレームが削除される |
| `std::optional<VideoFrame> get(int64_t pts, int64_t tolerancePts = -1) const` | PTSに最も近いキャッシュフレームを取得する。`tolerancePts=-1`はデフォルト許容誤差（1フレーム分）。キャッシュミス時は `std::nullopt` |
| `void clear()` | キャッシュを全クリアする |
| `void evictBefore(int64_t beforePts)` | 指定PTS未満のフレームを削除する（メモリ節約） |
| `int size() const` | キャッシュ内のフレーム数を返す |
| `void setMaxFrames(int maxFrames)` | 最大キャッシュフレーム数を変更する |
| `double getHitRate() const` | キャッシュヒット率を返す（0.0 〜 1.0） |

---

### 5.8 `TimelineController`

**ヘッダ:** `include/pbVideoEngine/TimelineController.h`

**Audioマスタークロック**ベースのタイムライン制御クラスです。
PTSの連続性管理、GOP跨ぎシーク解決、VFR素材への対応を担います。

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `void init(const StreamInfo& info)` | タイムラインを初期化する |
| `void updateMasterClock(double audioPtsSec)` | 音声PTSでマスタークロックを更新する |
| `double getMasterClockSec() const` | マスタークロックの現在時刻（秒）を返す |
| `bool isVideoFrameOnTime(int64_t videoPts, const TimeBase& videoTimeBase) const` | 指定VideoフレームPTSがマスタークロックと同期しているか判定する（`true`=表示すべき、`false`=スキップ/待機） |
| `int64_t resolveSeekKeyframePts(int64_t targetPts) const` | シーク先PTSに対して前方のキーフレームPTSを返す（GOP跨ぎ解決） |
| `void onSeek(int64_t newPts)` | シーク後の内部状態をリセットする |
| `void setEditRange(const EditRange& range)` | 編集選択範囲（in/out点）を設定する |
| `EditRange getEditRange() const` | 現在の編集選択範囲を取得する |
| `bool isInRange(int64_t pts) const` | 指定PTSが選択範囲内か判定する |
| `int64_t sanitizePts(int64_t rawPts) const` | VFRタイムスタンプを修正する（重複・不正PTSの補正） |
| `int64_t estimateNextPts(int64_t currentPts, int64_t duration) const` | 前フレームのPTSから次フレームのPTSを推定する |

---

### 5.9 `HwAccelManager`

**ヘッダ:** `include/pbVideoEngine/HwAccelManager.h`

プラットフォーム別のHWアクセラレーション管理クラスです。
FFmpegの `AVHWDeviceContext` を管理し、HWデコーダ/エンコーダの初期化を担います。

**デフォルト優先順位:**
- macOS: `VideoToolbox` → `SW`
- Windows: `D3D11VA` → `QSV` → `NVENC` → `AMF` → `SW`

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `std::vector<HwAccelType> getAvailable() const` | 利用可能なHWアクセル一覧を優先順で返す |
| `bool isAvailable(HwAccelType type) const` | 指定HWアクセルが利用可能か確認する |
| `bool initHwDevice(HwAccelType type)` | HWデバイスコンテキストを初期化する |
| `AVBufferRef* getHwDeviceContext() const` | `AVHWDeviceContext` ポインタを返す（FFmpeg内部用） |
| `HwAccelType getActiveType() const` | アクティブなHWアクセル種別を返す |
| `std::string getHwDecoderName(VideoCodec codec, HwAccelType hwType) const` | 指定コーデック・HWアクセル組み合わせのFFmpegデコーダ名を返す（例: `"h264_videotoolbox"`）。対応なしは空文字列 |
| `std::string getHwEncoderName(VideoCodec codec, HwAccelType hwType) const` | 指定コーデック・HWアクセル組み合わせのFFmpegエンコーダ名を返す（例: `"h264_nvenc"`）。対応なしは空文字列 |
| `void release()` | HWコンテキストを解放する |

---

## 6. 型定義リファレンス

全型は `namespace pbve` 内に定義されています。

---

### 6.1 `VideoFrame`

デコード済みビデオフレームを表す構造体です。

```cpp
struct VideoFrame {
    int64_t pts = 0;           // プレゼンテーションタイムスタンプ
    TimeBase timeBase;         // タイムベース（PTSの時間単位）
    int width = 0;             // 幅 [px]
    int height = 0;            // 高さ [px]
    PixelFormat format = PixelFormat::None;
    bool isHwFrame = false;    // HWサーフェスを保持中か

    // データ平面（最大4面: YUV各面, またはRGB等）
    std::vector<uint8_t*> data;
    std::vector<int>      linesize;  // 各平面の1行バイト数

    // HWフレームの場合はネイティブフレームをshared_ptrで保持
    std::shared_ptr<void> hwFrameRef;

    bool isValid() const;               // width>0 かつ formatがNoneでないか
    double presentationTimeSec() const; // ptsを秒に変換して返す
};
```

**注意事項:**
- `isHwFrame == true` の場合、`data` は有効でない可能性があります。HWフレームをCPUで処理したい場合は `av_hwframe_transfer_data` でSWフレームに転送する必要があります（`VideoDecoder` が自動処理）。
- `data[i]` のポインタは `VideoFrame` の生存期間中のみ有効です。

---

### 6.2 `AudioFrame`

デコード済みオーディオフレームを表す構造体です。

```cpp
struct AudioFrame {
    int64_t pts = 0;              // プレゼンテーションタイムスタンプ
    TimeBase timeBase;            // タイムベース
    int sampleRate = 0;           // サンプルレート [Hz]
    int channels = 0;             // チャンネル数（最大64）
    int numSamples = 0;           // このフレームのサンプル数
    SampleFormat format = SampleFormat::None;
    uint64_t channelLayout = 0;   // チャンネルレイアウト（FFmpeg AVChannelLayout互換）

    // データ（平面形式=channels分、インターリーブ=[0]のみ）
    std::vector<std::vector<uint8_t>> data;

    bool isValid() const;               // format!=None かつ sampleRate>0 かつ channels>0
    double presentationTimeSec() const; // PTSを秒に変換
    double durationSec() const;         // numSamples / sampleRate [秒]
};
```

---

### 6.3 `StreamInfo` / `VideoStreamInfo` / `AudioStreamInfo`

ファイルおよびストリームのメタデータを表す構造体です。

```cpp
// ファイル全体の情報
struct StreamInfo {
    std::string filePath;
    std::string formatName;         // コンテナ形式（"mp4", "mov", "mkv"等）
    double durationSec = 0.0;
    int64_t fileSize = 0;           // ファイルサイズ [bytes]

    std::vector<VideoStreamInfo> videoStreams;
    std::vector<AudioStreamInfo> audioStreams;

    int defaultVideoStreamIndex = -1;  // デフォルト動画ストリームインデックス
    int defaultAudioStreamIndex = -1;  // デフォルト音声ストリームインデックス

    bool hasVideo() const;  // videoStreams が空でないか
    bool hasAudio() const;  // audioStreams が空でないか
};

// 動画ストリーム情報
struct VideoStreamInfo {
    int streamIndex = -1;
    VideoCodec codec = VideoCodec::None;
    int width = 0;
    int height = 0;
    TimeBase timeBase;
    TimeBase frameRate;          // フレームレート（FPS = frameRate.num / frameRate.den）
    int64_t durationPts = 0;     // 総Duration [PTS単位]
    double durationSec = 0.0;
    int64_t bitrate = 0;         // ビットレート [bps]
    PixelFormat pixelFormat = PixelFormat::None;
    bool isVFR = false;          // 可変フレームレート素材か
    std::string codecName;       // FFmpeg codec名（例: "h264"）
    std::string profile;         // コーデックプロファイル（例: "High"）
};

// 音声ストリーム情報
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
    int64_t bitrate = 0;         // ビットレート [bps]
    std::string codecName;
};
```

---

### 6.4 `Thumbnail`

サムネイル画像データを表す構造体です。

```cpp
struct Thumbnail {
    int64_t pts = 0;
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgbaData;  // RGBA 8bit ピクセルデータ（行優先）

    bool isValid() const;  // rgbaData が空でなく width > 0 か
};
```

ピクセルデータは `width * height * 4` バイトのRGBA形式です。

---

### 6.5 `ExportProfile` / `VideoEncodeSettings` / `AudioEncodeSettings`

エクスポート設定を表す構造体群です。

```cpp
// 動画エンコード設定
struct VideoEncodeSettings {
    VideoCodec codec = VideoCodec::H264;
    int width = 0;         // 0=入力と同じ解像度
    int height = 0;        // 0=入力と同じ解像度
    TimeBase frameRate;    // 0/0=入力と同じフレームレート
    int bitrate = 0;       // ビットレート [bps]（0=品質ベース）
    int crf = 23;          // CRF値（H.264/H.265用）
    ProResProfile proResProfile = ProResProfile::HQ;
    PixelFormat pixelFormat = PixelFormat::None;           // None=自動選択
    HwAccelType preferredHwAccel = HwAccelType::None;      // None=プラットフォーム自動選択
    bool allowHwFallback = true;  // HW失敗時のSWフォールバックを許可するか
};

// 音声エンコード設定
struct AudioEncodeSettings {
    AudioCodec codec = AudioCodec::AAC;
    int sampleRate = 0;         // 0=入力と同じ
    int channels = 0;           // 0=入力と同じ
    uint64_t channelLayout = 0;
    int bitrate = 128000;       // ビットレート [bps]（デフォルト128kbps）
    SampleFormat sampleFormat = SampleFormat::None;  // None=自動選択
};

// エクスポートプロファイル全体
struct ExportProfile {
    std::string outputPath;
    VideoEncodeSettings video;
    AudioEncodeSettings audio;
    bool copyVideoStream = false;  // 動画をストリームコピー（再エンコードなし）
    bool copyAudioStream = false;  // 音声をストリームコピー
    bool fastStart = true;         // MP4 faststart（moov atomを先頭に配置）
};
```

---

### 6.6 `RawPacket` / `EncodedPacket`

低レベルAPIで使用するパケット構造体です。

```cpp
// デマルチプレクスされた生パケット（Demuxer → Decoder）
struct RawPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    bool isKeyFrame = false;
    std::vector<uint8_t> data;

    bool isValid() const;  // streamIndex >= 0 かつ data が空でないか
};

// エンコード済みパケット（Encoder → Muxer）
struct EncodedPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    bool isKeyFrame = false;
    std::vector<uint8_t> data;

    bool isValid() const;  // streamIndex >= 0 かつ data が空でないか
};
```

---

### 6.7 `AudioConvertParams`

`AudioProcessor` の変換設定を表す構造体です。

```cpp
struct AudioConvertParams {
    int srcSampleRate = 0;
    int dstSampleRate = 0;
    int srcChannels = 0;
    int dstChannels = 0;
    uint64_t srcChannelLayout = 0;
    uint64_t dstChannelLayout = 0;
    SampleFormat srcFormat = SampleFormat::None;
    SampleFormat dstFormat = SampleFormat::None;
};
```

---

### 6.8 `FilterConfig`

`FilterGraph` の設定を表す構造体です。

```cpp
struct FilterConfig {
    int srcWidth = 0;
    int srcHeight = 0;
    PixelFormat srcFormat = PixelFormat::YUV420P;
    TimeBase srcTimeBase;
    TimeBase srcFrameRate;

    int dstWidth = 0;          // 0=srcと同じ
    int dstHeight = 0;         // 0=srcと同じ
    PixelFormat dstFormat = PixelFormat::None;  // None=srcと同じ

    // FFmpeg filter_complex書式のフィルタ文字列
    // 例: "setpts=2.0*PTS,fps=30"
    std::string filterString;

    // drawtext用テロップオーバーレイリスト
    std::vector<pbVideoEngine::TitleOverlay> overlays;
};
```

---

### 6.9 `EditRange`

編集選択範囲（in/out点）を表す構造体です。

```cpp
struct EditRange {
    int64_t inPts = 0;     // 開始PTS
    int64_t outPts = 0;    // 終了PTS（inclusive）
    TimeBase timeBase;

    double durationSec() const;  // (outPts - inPts) をタイムベースで秒変換
};
```

---

### 6.10 `TimeBase`

タイムベース（時間単位）を表す構造体です。FFmpegの `AVRational` に相当します。

```cpp
struct TimeBase {
    int num = 1;  // 分子
    int den = 1;  // 分母
};
```

**ユーティリティ関数:**

```cpp
// PTSを秒に変換: pts * num / den
inline double ptsToSeconds(int64_t pts, const TimeBase& tb);

// 秒をPTSに変換: sec * den / num
inline int64_t secondsToPts(double sec, const TimeBase& tb);
```

---

## 7. 列挙型リファレンス

---

### 7.1 `VideoCodec`

```cpp
enum class VideoCodec {
    None = 0,       // 未指定
    H264,           // H.264 / AVC
    HEVC,           // H.265 / HEVC
    ProRes,         // Apple ProRes（422/4444等）
    VP8,            // VP8
    VP9,            // VP9
    AV1,            // AV1
    MPEG2Video,     // MPEG-2 Video
    MPEG4,          // MPEG-4 Part 2
    WMV3,           // WMV3 / Windows Media Video 9
    VC1,            // VC-1
    Theora,         // Theora
    MJPEG,          // Motion JPEG
    Copy,           // ストリームコピー（再エンコードなし）
};
```

---

### 7.2 `AudioCodec`

```cpp
enum class AudioCodec {
    None = 0,       // 未指定
    PCM_S16LE,      // PCM 16bit 符号付きリトルエンディアン
    PCM_S24LE,      // PCM 24bit 符号付きリトルエンディアン
    PCM_S32LE,      // PCM 32bit 符号付きリトルエンディアン
    PCM_F32LE,      // PCM 32bit 浮動小数点リトルエンディアン
    PCM_F64LE,      // PCM 64bit 浮動小数点リトルエンディアン
    AAC,            // AAC（FFmpeg native encoder）
    MP3,            // MP3（libmp3lame）
    Opus,           // Opus
    FLAC,           // FLAC（ロスレス）
    Vorbis,         // Vorbis
    ALAC,           // ALAC（Apple Lossless）
    Copy,           // ストリームコピー
};
```

---

### 7.3 `HwAccelType`

```cpp
enum class HwAccelType {
    None = 0,       // ソフトウェア処理
    VideoToolbox,   // macOS VideoToolbox（Apple Silicon対応）
    D3D11VA,        // Windows D3D11 Video Acceleration
    QSV,            // Intel Quick Sync Video
    NVENC,          // NVIDIA NVENC（エンコード）/ NVDEC（デコード）
    AMF,            // AMD AMF（Advanced Media Framework）
};
```

---

### 7.4 `PixelFormat`

```cpp
enum class PixelFormat {
    None = 0,
    YUV420P,       // 8bit YUV 4:2:0 平面（最も一般的）
    YUV422P,       // 8bit YUV 4:2:2 平面
    YUV444P,       // 8bit YUV 4:4:4 平面
    YUV420P10LE,   // 10bit YUV 4:2:0 平面（HDR対応）
    YUV422P10LE,   // 10bit YUV 4:2:2 平面
    NV12,          // 8bit YUV 4:2:0 Semi-planar（HW用）
    NV21,          // 8bit YUV 4:2:0 Semi-planar（UVが逆順）
    P010LE,        // 10bit YUV 4:2:0 Semi-planar（HW用）
    BGRA,          // 8bit BGRA
    RGBA,          // 8bit RGBA
    // HWサーフェスフォーマット（CPU側のdataは無効）
    VIDEOTOOLBOX,  // macOS VideoToolbox HWフレーム
    D3D11,         // Windows D3D11 HWフレーム
    CUDA,          // CUDA HWフレーム（NVENC/NVDEC用）
    VAAPI,         // VAAPI HWフレーム（Linux用、参考）
};
```

---

### 7.5 `SampleFormat`

```cpp
enum class SampleFormat {
    None = 0,
    U8,     // 8bit unsigned int（インターリーブ）
    S16,    // 16bit signed int（インターリーブ）
    S32,    // 32bit signed int（インターリーブ）
    FLT,    // 32bit float（インターリーブ）
    DBL,    // 64bit double（インターリーブ）
    U8P,    // 8bit unsigned int（平面）
    S16P,   // 16bit signed int（平面）
    S32P,   // 32bit signed int（平面）
    FLTP,   // 32bit float（平面）
    DBLP,   // 64bit double（平面）
    S64,    // 64bit signed int（インターリーブ）
    S64P,   // 64bit signed int（平面）
};
```

インターリーブ形式は `data[0]` のみにすべてのチャンネルデータが格納されます。
平面形式は `data[0]`, `data[1]`, ... にチャンネルごとのデータが格納されます。

---

### 7.6 `ProResProfile`

Apple ProResエンコード時のプロファイルを指定します。

```cpp
enum class ProResProfile {
    Proxy    = 0,   // ProRes 422 Proxy（最低ビットレート）
    LT       = 1,   // ProRes 422 LT
    Standard = 2,   // ProRes 422（標準）
    HQ       = 3,   // ProRes 422 HQ（高品質）
    XQ       = 4,   // ProRes 4444 XQ（最高品質）
    _4444    = 4,   // ProRes 4444（XQと同値）
};
```

---

### 7.7 `PbveError`

エラーコードの列挙型です。

```cpp
enum class PbveError {
    None = 0,        // エラーなし
    FileNotFound,    // ファイルが見つからない
    InvalidFormat,   // 不正なフォーマット
    CodecNotFound,   // コーデックが見つからない
    HwAccelFailed,   // HWアクセラレーション失敗
    DecodeFailed,    // デコード失敗
    EncodeFailed,    // エンコード失敗
    SeekFailed,      // シーク失敗
    FilterFailed,    // フィルタ処理失敗
    InvalidArgument, // 不正な引数
    NotInitialized,  // 未初期化状態での呼び出し
    EndOfStream,     // ストリームの終端に到達
    IoError,         // I/Oエラー
    Unknown,         // 不明なエラー
};

// エラーコードを文字列に変換するグローバル関数
const char* errorToString(PbveError err);
```

---

### 7.8 `LogLevel`

ログレベルの列挙型です。

```cpp
enum class LogLevel {
    Debug,    // デバッグ情報（通常使用では非表示推奨）
    Info,     // 情報
    Warning,  // 警告
    Error,    // エラー
};
```

---

## 8. グローバル関数

`namespace pbve` 内に定義されています。

| 関数 | 説明 |
|---|---|
| `const char* getVersion()` | pbVideoEngine ライブラリのバージョン文字列を返す |
| `const char* getFfmpegVersion()` | FFmpegのバージョン文字列を返す |
| `std::vector<HwAccelType> getAvailableHwAccels()` | 現在のプラットフォームで利用可能なHWアクセル一覧を返す |
| `std::vector<VideoCodec> getSupportedVideoCodecs(const std::string& containerFormat = "")` | 指定コンテナ形式で利用可能な動画コーデック一覧を返す（空文字=全コーデック） |
| `std::vector<AudioCodec> getSupportedAudioCodecs(const std::string& containerFormat = "")` | 指定コンテナ形式で利用可能な音声コーデック一覧を返す（空文字=全コーデック） |

---

## 9. コード例

### 9.1 基本使用例（デコード）

```cpp
#include <pbVideoEngine/pbVideoEngine.h>
#include <iostream>

int main() {
    pbve::pbVideoEngine engine;

    // ログコールバックを設定する
    engine.setLogCallback([](pbve::LogLevel level, const std::string& msg) {
        if (level == pbve::LogLevel::Error) {
            std::cerr << "[ERROR] " << msg << std::endl;
        } else {
            std::cout << "[INFO] " << msg << std::endl;
        }
    });

    // ファイルを開く
    if (!engine.open("/path/to/video.mp4")) {
        std::cerr << "オープン失敗: "
                  << engine.getLastErrorMessage() << std::endl;
        return 1;
    }

    // ストリーム情報を取得する
    auto info = engine.getStreamInfo();
    std::cout << "フォーマット: " << info.formatName << std::endl;
    std::cout << "長さ: " << info.durationSec << " 秒" << std::endl;

    if (info.hasVideo()) {
        auto& vs = info.videoStreams[0];
        std::cout << "解像度: " << vs.width << "x" << vs.height << std::endl;
        std::cout << "FPS: "
                  << vs.frameRate.num << "/" << vs.frameRate.den
                  << std::endl;
    }

    // 使用中のHWアクセルを確認する
    auto hwAccel = engine.getActiveHwAccel();
    if (hwAccel != pbve::HwAccelType::None) {
        std::cout << "HWアクセラレーション: 有効" << std::endl;
    }

    // ビデオフレームを連続デコードする
    int frameCount = 0;
    while (true) {
        auto frame = engine.decodeNextFrame();
        if (!frame.isValid()) break;  // EOS またはエラー

        // PTSを秒に変換して表示する
        double timeSec = frame.presentationTimeSec();
        std::cout << "フレーム " << frameCount
                  << " PTS=" << frame.pts
                  << " (" << timeSec << "秒)"
                  << " " << frame.width << "x" << frame.height
                  << std::endl;

        frameCount++;
    }

    engine.close();
    return 0;
}
```

---

### 9.2 PTSシーク

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

void seekExample() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/video.mp4");

    auto info = engine.getStreamInfo();

    // 秒数を指定してシークする（内部でPTSに変換される）
    auto frame = engine.seekToSeconds(10.0);
    if (frame.isValid()) {
        std::cout << "シーク後のPTS: " << frame.pts
                  << " (" << frame.presentationTimeSec() << "秒)"
                  << std::endl;
    }

    // PTS直接指定でシークする
    // VideoStreamInfo の timeBase を使ってPTSを計算する
    auto& vs = info.videoStreams[0];
    int64_t targetPts = pbve::secondsToPts(30.0, vs.timeBase);
    auto frame2 = engine.seekToPts(targetPts);

    // シーク後にオーディオも同期させる
    if (info.hasAudio()) {
        auto& as = info.audioStreams[0];
        int64_t audioPts = pbve::secondsToPts(30.0, as.timeBase);
        engine.seekAudioToPts(audioPts);
    }

    engine.close();
}
```

---

### 9.3 エクスポート

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

void exportExample() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/input.mp4");

    auto info = engine.getStreamInfo();
    auto& vs = info.videoStreams[0];

    // エクスポートプロファイルを設定する
    pbve::ExportProfile profile;
    profile.outputPath = "/path/to/output.mp4";

    // 動画: H.264, CRF=20, HWアクセラレーション自動選択
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.crf = 20;
    profile.video.allowHwFallback = true;

    // 音声: AAC 192kbps
    profile.audio.codec = pbve::AudioCodec::AAC;
    profile.audio.bitrate = 192000;

    // MP4 faststart（ウェブ配信向け）
    profile.fastStart = true;

    // 開始・終了PTSを計算する（10秒〜40秒の範囲をエクスポート）
    int64_t startPts = pbve::secondsToPts(10.0, vs.timeBase);
    int64_t endPts   = pbve::secondsToPts(40.0, vs.timeBase);

    // 進捗コールバック付きでエクスポートする
    bool success = engine.exportRange(
        startPts,
        endPts,
        profile,
        [](double progress) {
            // 0.0〜1.0の進捗を受け取る
            std::cout << "エクスポート進捗: "
                      << static_cast<int>(progress * 100) << "%" << std::endl;
        }
    );

    if (!success) {
        std::cerr << "エクスポート失敗: "
                  << engine.getLastErrorMessage() << std::endl;
    }

    engine.close();
}
```

---

### 9.4 サムネイル生成

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

void thumbnailExample() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/video.mp4");

    // 5秒地点のサムネイルを320x180で生成する
    auto thumb = engine.generateThumbnailAtSeconds(5.0, 320, 180);

    if (thumb.isValid()) {
        std::cout << "サムネイル生成成功: "
                  << thumb.width << "x" << thumb.height << std::endl;

        // thumb.rgbaData に RGBA 8bit ピクセルデータが格納されている
        // ファイルへの書き出し例（PNG等のライブラリと組み合わせて使用する）
        // savePng(thumb.rgbaData, thumb.width, thumb.height, "/path/to/thumb.png");
    }

    // 複数箇所のサムネイルを連続生成する例
    for (double sec : {0.0, 10.0, 20.0, 30.0}) {
        auto t = engine.generateThumbnailAtSeconds(sec, 160, 90);
        if (t.isValid()) {
            std::cout << sec << "秒のサムネイル取得: OK" << std::endl;
        }
    }

    engine.close();
}
```

---

### 9.5 テロップ挿入

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

void overlayExample() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/input.mp4");

    // テロップを追加する（複数追加可能）
    pbve::pbVideoEngine::TitleOverlay overlay1;
    overlay1.text      = "サンプルテロップ";
    overlay1.fontFile  = "/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc";
    overlay1.fontSize  = 48;
    overlay1.colorRGBA = 0xFFFFFFFF;  // 白色
    overlay1.x         = 100;
    overlay1.y         = 50;
    overlay1.startSec  = 5.0;         // 5秒から表示開始
    overlay1.endSec    = 15.0;        // 15秒で表示終了
    engine.addTitleOverlay(overlay1);

    // 2つ目のテロップ（字幕風、下部に表示）
    pbve::pbVideoEngine::TitleOverlay overlay2;
    overlay2.text      = "Copyright 2026 pbVideoEngine";
    overlay2.fontSize  = 24;
    overlay2.colorRGBA = 0xFFFF00FF;  // 黄色
    overlay2.x         = 50;
    overlay2.y         = 1020;         // 1080p動画の場合、下部に配置
    overlay2.startSec  = 0.0;
    overlay2.endSec    = 0.0;          // 0=ファイル末尾まで表示
    engine.addTitleOverlay(overlay2);

    // テロップ付きでエクスポートする
    pbve::ExportProfile profile;
    profile.outputPath = "/path/to/output_with_overlay.mp4";
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.crf   = 18;
    profile.audio.codec = pbve::AudioCodec::AAC;
    profile.fastStart   = true;

    auto info = engine.getStreamInfo();
    engine.exportRangeSeconds(0.0, info.durationSec, profile);

    // テロップを全クリアする（再利用する場合）
    engine.clearTitleOverlays();

    engine.close();
}
```

---

### 9.6 スロー再生エクスポート

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

void slowMotionExample() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/input.mp4");

    // 0.5倍速（2倍スロー）に設定する
    engine.setSlowPlaybackRatio(0.5);

    // CFR変換も有効にする（VFR素材の場合は特に重要）
    engine.setCfrConversion(true, {30, 1});  // 30fps に固定

    pbve::ExportProfile profile;
    profile.outputPath = "/path/to/output_slow.mp4";
    profile.video.codec     = pbve::VideoCodec::H264;
    profile.video.crf       = 18;
    profile.video.frameRate = {30, 1};
    profile.audio.codec     = pbve::AudioCodec::AAC;
    profile.audio.bitrate   = 192000;

    // エクスポート（PTSスケーリングとフィルタグラフが自動で適用される）
    engine.exportRangeSeconds(
        0.0,
        10.0,  // 元素材の0〜10秒 → 出力は0〜20秒になる
        profile,
        [](double p) {
            std::cout << "スロー変換中: " << int(p * 100) << "%" << std::endl;
        }
    );

    engine.close();
}
```

---

### 9.7 低レベルAPI使用例（Demuxer + Decoder 直接操作）

通常は `pbVideoEngine` クラスの使用を推奨しますが、細かい制御が必要な場合に低レベルAPIを直接操作できます。

```cpp
#include <pbVideoEngine/Demuxer.h>
#include <pbVideoEngine/Decoder.h>
#include <pbVideoEngine/HwAccelManager.h>

void lowLevelExample() {
    // HWアクセルマネージャを初期化する
    pbve::HwAccelManager hwMgr;
    auto available = hwMgr.getAvailable();
    if (!available.empty()) {
        hwMgr.initHwDevice(available[0]);
    }

    // デマルチプレクサを開く
    pbve::Demuxer demuxer;
    if (!demuxer.open("/path/to/video.mp4")) {
        return;
    }

    auto streamInfo = demuxer.getStreamInfo();
    int videoIdx = demuxer.getDefaultVideoStreamIndex();
    int audioIdx = demuxer.getDefaultAudioStreamIndex();

    // ビデオデコーダを初期化する
    pbve::VideoDecoder videoDecoder;
    videoDecoder.init(
        demuxer.getFormatContext()->streams[videoIdx],
        &hwMgr
    );
    std::cout << "デコーダ名: " << videoDecoder.getDecoderName() << std::endl;

    // パケットを読んでデコードするループ
    while (true) {
        auto packet = demuxer.readNextPacket();
        if (!packet.isValid()) break;  // EOS

        if (packet.streamIndex == videoIdx) {
            // ビデオパケットをデコードする
            auto frame = videoDecoder.sendPacketAndReceiveFrame(packet);
            if (frame.isValid()) {
                std::cout << "ビデオフレーム PTS="
                          << frame.pts
                          << " " << frame.width << "x" << frame.height
                          << std::endl;
            }
        }
    }

    // ドレイン処理（残存フレームを取り出す）
    while (true) {
        auto frame = videoDecoder.drain();
        if (!frame.isValid()) break;
        std::cout << "ドレインフレーム PTS=" << frame.pts << std::endl;
    }

    videoDecoder.close();
    demuxer.close();
}
```

---

## 10. LGPL商用利用ガイドライン

pbVideoEngineはFFmpegをバックエンドとして使用しており、**LGPL安全構成**で構築されています。商用アプリケーションに組み込む場合は以下の点に注意してください。

### 動的リンク（推奨）

FFmpegのライブラリ（libavcodec, libavformat等）を**動的リンク**する場合は、LGPLの要件を満たした最も安全な構成です。

**配布義務:**
- アプリケーションに同梱するFFmpegのライセンス表記ファイル（COPYING.LGPLv2.1）を含めること
- FFmpegのバージョンおよびソースコードの入手先（例: https://ffmpeg.org）をドキュメントに記載すること
- エンドユーザーがFFmpegライブラリを差し替えられる手段を提供すること（動的リンクで達成）

### 静的リンク（非推奨・要注意）

静的リンクする場合は、LGPLではなくGPLの条件が適用される可能性があり、アプリケーション全体のソースコード公開義務が生じる場合があります。商用製品には原則として静的リンクを避けてください。

### GPLコンポーネントの使用禁止

`--enable-gpl` オプション（libx264, libx265等）を使用したFFmpegビルドは商用利用に制限があります。pbVideoEngineは原則として非GPLコンポーネントのみを使用する構成を前提としています。

### 推奨する配布構成

```
MyApp.app/
├── Contents/
│   ├── MacOS/
│   │   └── MyApp
│   └── Frameworks/
│       ├── libavcodec.X.dylib
│       ├── libavformat.X.dylib
│       ├── libavfilter.X.dylib
│       ├── libswresample.X.dylib
│       └── libswscale.X.dylib
└── Resources/
    └── THIRD_PARTY_LICENSES.txt  ← FFmpeg/LGPLライセンス表記を含める
```

**免責事項:** 上記はガイドラインであり、法的助言ではありません。商用利用前に必ず法務担当者またはオープンソースライセンスの専門家に確認してください。

---

## 11. 設計思想

### PTSベースのタイムライン管理

pbVideoEngineは一切のフレーム番号管理を行いません。すべてのタイミングは `PTS (Presentation Time Stamp)` と `TimeBase` の組み合わせで管理されます。

```
時刻 [秒] = PTS × TimeBase.num / TimeBase.den
```

これにより、VFR（可変フレームレート）素材、GOP構造が複雑な素材、またはストリーム間でタイムベースが異なる素材を正確に扱えます。

**アンチパターン（禁止）:**
```cpp
// フレーム番号でシークする（禁止）
int frameNumber = 300;
double sec = frameNumber / 30.0;  // 固定FPSを仮定している（危険）
```

**正しいパターン:**
```cpp
// PTSとTimeBaseで時刻を計算する
int64_t pts = pbve::secondsToPts(10.0, streamInfo.videoStreams[0].timeBase);
auto frame = engine.seekToPts(pts);
```

### Audioマスタークロック

動画と音声の同期は **音声PTSをマスタークロックとして使用** します。

- 音声はほぼ連続したサンプルストリームであり、時刻精度が高い
- 映像フレームの表示タイミングは `TimelineController::isVideoFrameOnTime()` でマスタークロックと比較して判断する
- シーク後は `AudioProcessor::reset()` でマスタークロックをリセットする

```
[AudioDecoder] → [AudioProcessor] → getMasterClockSeconds()
                                          ↓
                              [TimelineController]
                                          ↓
                    isVideoFrameOnTime(videoPts) → 表示 or スキップ
```

### HW優先・SWフォールバック

HWアクセラレーションを常に最優先で試みます。HW初期化に失敗した場合、または特定のコーデックがHWで非対応の場合は、自動的にSWデコーダ/エンコーダにフォールバックします（`allowHwFallback = true` のとき）。

```
// デコード優先順位（macOS）
VideoToolbox → SW（libavcodec native）

// デコード優先順位（Windows）
D3D11VA → QSV → NVENC/NVDEC → AMF → SW
```

`HwAccelManager::getHwDecoderName()` で実際に使用されるFFmpegデコーダ名を確認できます。

### PImplパターン

すべての主要クラスはPImpl（Pointer to Implementation）パターンで実装されています。
これにより、FFmpegのヘッダをパブリックAPIから隔離しており、ABI安定性とコンパイル速度の向上を実現しています。
各クラスのコピーは禁止（`= delete`）されています。

---

## 12. エラーハンドリング

### エラー取得の基本

```cpp
pbve::pbVideoEngine engine;

if (!engine.open("/path/to/video.mp4")) {
    // エラーコードを取得する
    pbve::PbveError err = engine.getLastError();

    // エラーコードを文字列に変換する
    std::string errMsg = engine.getLastErrorMessage();
    // または
    const char* errStr = pbve::errorToString(err);

    switch (err) {
        case pbve::PbveError::FileNotFound:
            std::cerr << "ファイルが見つかりません" << std::endl;
            break;
        case pbve::PbveError::CodecNotFound:
            std::cerr << "対応コーデックがありません" << std::endl;
            break;
        case pbve::PbveError::HwAccelFailed:
            // HWアクセラレーション失敗（allowHwFallback=trueの場合は
            // 自動でSWフォールバックするため通常は発生しない）
            std::cerr << "HWアクセラレーション失敗" << std::endl;
            break;
        default:
            std::cerr << "エラー: " << errMsg << std::endl;
    }
}
```

### EndOfStream の扱い

`decodeNextFrame()` が `isValid()==false` を返す理由は2種類あります。

```cpp
while (true) {
    auto frame = engine.decodeNextFrame();

    if (!frame.isValid()) {
        auto err = engine.getLastError();

        if (err == pbve::PbveError::EndOfStream || err == pbve::PbveError::None) {
            // 正常なEOS（ストリームの終端に到達）
            std::cout << "デコード完了（EOS）" << std::endl;
        } else {
            // デコードエラー
            std::cerr << "デコードエラー: "
                      << engine.getLastErrorMessage() << std::endl;
        }
        break;
    }

    // フレーム処理
}
```

### ログコールバックを使ったデバッグ

```cpp
engine.setLogCallback([](pbve::LogLevel level, const std::string& msg) {
    // LogLevel::Debug のログはFFmpeg内部の詳細情報も含む
    if (level == pbve::LogLevel::Debug) return;  // デバッグログは通常フィルタする

    const char* levelStr = "";
    switch (level) {
        case pbve::LogLevel::Info:    levelStr = "INFO";    break;
        case pbve::LogLevel::Warning: levelStr = "WARNING"; break;
        case pbve::LogLevel::Error:   levelStr = "ERROR";   break;
        default: break;
    }
    std::cout << "[" << levelStr << "] " << msg << std::endl;
});
```

---

## 13. スレッドセーフ注意事項

### 基本方針

pbVideoEngineの各クラスは、原則として**単一スレッドからの使用を想定**しています。複数スレッドから同一インスタンスへの同時アクセスは行わないでください。

### スレッドセーフなクラス

| クラス | スレッドセーフ | 注記 |
|---|---|---|
| `FrameCache` | **はい** | 内部でMutexを使用。`put` / `get` / `clear` は安全 |
| その他すべてのクラス | **いいえ** | 単一スレッドからの使用を前提とする |

### マルチスレッド使用パターン

デコードと描画を別スレッドで行う場合は、以下のパターンを推奨します。

```cpp
// デコードスレッドと描画スレッドの分離例
//
// デコードスレッド: engine.decodeNextFrame() → FrameCache::put()
// 描画スレッド:    FrameCache::get(currentPts) → 描画
//
// FrameCache はスレッドセーフなのでスレッド間共有が可能

std::shared_ptr<pbve::FrameCache> frameCache =
    std::make_shared<pbve::FrameCache>(60);  // 60フレームキャッシュ

// デコードスレッド
std::thread decodeThread([&]() {
    pbve::pbVideoEngine engine;
    engine.open("/path/to/video.mp4");

    while (true) {
        auto frame = engine.decodeNextFrame();
        if (!frame.isValid()) break;
        frameCache->put(frame);  // スレッドセーフなput
    }
});

// 描画スレッド（メインスレッド等）
double currentTimeSec = 0.0;
while (true) {
    auto& vs = /* streamInfo.videoStreams[0] */ ...;
    int64_t pts = pbve::secondsToPts(currentTimeSec, vs.timeBase);

    auto frame = frameCache->get(pts);  // スレッドセーフなget
    if (frame.has_value()) {
        // frame->data で描画する
    }
}
```

### エクスポートの非同期実行

エクスポート処理（`exportRange`）はブロッキング呼び出しです。UIをブロックしないためにバックグラウンドスレッドで実行してください。

```cpp
// エクスポートをバックグラウンドスレッドで実行する
std::thread exportThread([&]() {
    // エクスポート用の独立したengineインスタンスを作成する
    pbve::pbVideoEngine exportEngine;
    exportEngine.open("/path/to/input.mp4");

    pbve::ExportProfile profile;
    profile.outputPath = "/path/to/output.mp4";
    // ... プロファイル設定 ...

    exportEngine.exportRangeSeconds(
        0.0, 30.0, profile,
        [](double progress) {
            // UIスレッドへの通知はスレッドセーフな手段を使う
            // （例: std::atomic, メッセージキュー等）
        }
    );
});
exportThread.detach();
```

### `HwAccelManager` の共有

`HwAccelManager` は複数の `VideoDecoder` / `VideoEncoder` から共有して使用できますが、`initHwDevice()` は同一インスタンスに対して複数スレッドから同時に呼ばないでください。初期化は使用前に単一スレッドで完了させてください。
