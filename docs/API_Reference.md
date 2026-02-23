# pbVideoEngine APIリファレンス

> バージョン: 2.0
> 最終更新: 2026-02-23
> ライセンス: LGPL安全構成（商用利用可）

---

## 目次

1. [概要・ライブラリの目的](#1-概要ライブラリの目的)
2. [対応環境](#2-対応環境)
3. [対応コーデック一覧](#3-対応コーデック一覧)
4. [HWアクセラレーション対応表](#4-hwアクセラレーション対応表)
5. [クラスリファレンス](#5-クラスリファレンス)
   - [pbVideoEngine](#51-pbvideoengineメインクラス)
     - [動画デコード（seekToPtsAccurate / seekToSecondsAccurate を含む）](#動画デコード)
     - [色空間変換 API](#色空間変換-api-setcolorspaceconversion--issourcehdr--getsourcecolorinfo)
     - [10bit パイプライン（getSourcePixelFormat / isSource10bit）](#getsourcepixelformat--issource10bit)
     - [マルチトラック音声ミキサー](#マルチトラック音声ミキサー)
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
   - [Timecode (SMPTE)](#611-timecode-smpte)
   - [AudioPeakData](#612-audiopeakdata)
7. [列挙型リファレンス](#7-列挙型リファレンス)
   - [VideoCodec](#71-videocodec)
   - [AudioCodec](#72-audiocodec)
   - [HwAccelType](#73-hwacceltype)
   - [PixelFormat](#74-pixelformat)
   - [SampleFormat](#75-sampleformat)
   - [ProResProfile](#76-proresprofile)
   - [ColorPrimaries](#77-colorprimaries)
   - [TransferCharacteristics](#78-transfercharacteristics)
   - [BackendPolicy](#79-backendpolicy)
   - [PbveError](#710-pbveerror)
   - [LogLevel](#711-loglevel)
   - [PlaybackState](#712-playbackstate)
   - [RealtimeStatistics](#713-realtimestatistics)
8. [グローバル関数](#8-グローバル関数)
9. [コード例](#9-コード例)
   - [基本使用例（デコード）](#91-基本使用例デコード)
   - [PTSシーク](#92-ptsシーク)
   - [フレーム番号アクセス (CFR)](#93-フレーム番号アクセス-cfr)
   - [SMPTEタイムコード](#94-smpteタイムコード)
   - [エクスポート](#95-エクスポート)
   - [ProRes HQエクスポート (macOS)](#96-prores-hqエクスポート-macos)
   - [音声波形ピーク取得 (DAW用)](#97-音声波形ピーク取得-daw用)
   - [マルチストリーム音声選択](#98-マルチストリーム音声選択)
   - [サムネイル生成](#99-サムネイル生成)
   - [テロップ挿入](#910-テロップ挿入)
   - [スロー再生エクスポート](#911-スロー再生エクスポート)
   - [低レベルAPI使用例（Demuxer + Decoder 直接操作）](#912-低レベルapi使用例demuxer--decoder-直接操作)
   - [WMV3 / VC-1 デコード (Windows)](#913-wmv3--vc-1-デコード-windows)
   - [HW/SW フォールバック制御](#914-hwsw-フォールバック制御)
10. [LGPL商用利用ガイドライン](#10-lgpl商用利用ガイドライン)
11. [設計思想](#11-設計思想)
12. [エラーハンドリング](#12-エラーハンドリング)
13. [スレッドセーフ仕様](#13-スレッドセーフ仕様)
14. [フェーズ1: DAW特化型API](#14-フェーズ1-daw特化型api)
15. [フェーズ2: Premiereクラス編集エンジンAPI](#15-フェーズ2-premiereクラス編集エンジンapi)
16. [新型データ構造](#16-新型データ構造)
17. [音声レイテンシ補正 API（Round2）](#17-音声レイテンシ補正-apiround2)
18. [リアルタイム再生 API（Round2）](#18-リアルタイム再生-apiround2)
19. [非同期音声ピーク解析 API（Round2）](#19-非同期音声ピーク解析-apiround2)
20. [バックグラウンドエクスポート API（Round2）](#20-バックグラウンドエクスポート-apiround2)
21. [プリフェッチスレッド制御 API（Round2）](#21-プリフェッチスレッド制御-apiround2)
22. [色空間変換 API](#22-色空間変換-api)
   - [メソッド一覧](#221-メソッド一覧)
   - [ColorSpaceConversion 列挙値](#222-colorspaceconversion-列挙値)
   - [ToneMappingParams フィールド](#223-tonemappingparams-フィールド)
   - [動作仕様](#224-動作仕様)
   - [コード例](#225-コード例)
23. [マルチトラック音声ミキサー API](#23-マルチトラック音声ミキサー-api)
   - [型定義](#231-型定義)
   - [メソッド一覧](#232-メソッド-一覧)
   - [コード例](#236-コード例)
24. [10bit パイプライン API](#24-10bit-パイプライン-api)
25. [GPUコンポジタ API](#25-gpuコンポジタ-api)
   - [CompositorTier 列挙型](#251-compositortier-列挙型)
   - [API 一覧](#252-api-一覧)
   - [パフォーマンス実績](#253-パフォーマンス実績macos-metal)
26. [プレビュー品質・高負荷対策 API](#26-プレビュー品質高負荷対策-api)
   - [PreviewQuality 列挙型](#261-previewquality-列挙型)
   - [API 一覧](#262-api-一覧)
   - [使用例](#263-使用例)

---

## 1. 概要・ライブラリの目的

**pbVideoEngine** は、OS ネイティブ API のみを使用するクロスプラットフォーム動画・音声処理ライブラリです。
**FFmpeg への依存が一切なく**、macOS Apple Silicon および Windows 10 以降を対象とし、以下の機能を提供します。

| カテゴリ | 機能 |
|---|---|
| デコード | H.264, HEVC, ProRes (macOS), WMV3/VC-1 (Windows), PCM/WAV |
| エンコード | H.264, HEVC, ProRes (macOS), WMV3 (Windows), PCM/WAV |
| HWアクセラレーション | VideoToolbox (macOS), Media Foundation MFT (Windows), HW/SW 自動フォールバック |
| タイムライン | PTSベース選択範囲管理, GOP跨ぎシーク, VFR対応 |
| フレーム番号API | CFR素材向けフレーム番号←→PTS変換, 総フレーム数取得 |
| タイムコード | SMPTE TC (HH:MM:SS:FF, ドロップフレーム対応) |
| 音声波形 | DAW向けピーク/RMSデータ取得 (getAudioPeaks) |
| キャッシュ | PTSベースLRUフレームキャッシュ |
| サムネイル | RGBA 8bit サムネイル生成（バイリニア補間リサイズ対応） |
| メタデータ | コーデック情報・ストリームメタデータ取得 |

すべてのタイミング管理は **PTS と time_base** の組み合わせで行われ、フレーム番号による内部管理は行いません。
フレーム番号APIは CFR 素材向けユーティリティとして提供されます。

---

## 2. 対応環境

| 項目 | 要件 |
|---|---|
| macOS | Apple Silicon (M1以降), macOS 13 Ventura以降 |
| Windows | Windows 10 バージョン1903以降 (64bit) |
| コンパイラ (macOS) | Apple Clang 14以降 (C++17) |
| コンパイラ (Windows) | MSVC 2022 (C++17, /utf-8) |
| ビルドシステム | CMake 3.21以降 |
| 外部依存ライブラリ | **なし** (OS ネイティブ API のみ使用) |

---

## 3. 対応コーデック一覧

### 動画コーデック

| コーデック | macOS デコード | macOS エンコード | Windows デコード | Windows エンコード |
|---|---|---|---|---|
| H.264 / AVC | ○ VideoToolbox HW | ○ VideoToolbox HW | ○ Media Foundation HW | ○ Media Foundation HW |
| H.265 / HEVC | ○ VideoToolbox HW | ○ VideoToolbox HW | ○ Media Foundation HW | ○ Media Foundation HW |
| Apple ProRes | ○ VideoToolbox HW | ○ VideoToolbox HW | - | - |
| WMV3 (WMV9) | - | - | ○ Media Foundation HW/SW | ○ Media Foundation HW/SW |
| VC-1 | - | - | ○ Media Foundation HW/SW | - |
| ストリームコピー | - | ○ 再エンコードなし | - | ○ 再エンコードなし |

> Windows の ProRes は Media Foundation 非対応のため未実装。
> WMV3 / VC-1 は `MFTEnumEx` ベースの汎用 MFT 検索で対応。HW デコーダーが利用可能な場合は HW を優先し、`allowHwFallback = true`（デフォルト）であれば HW 失敗時に SW へ自動移行します。

### 音声コーデック

| コーデック | macOS デコード | macOS エンコード | Windows デコード | Windows エンコード |
|---|---|---|---|---|
| AAC | ○ AudioToolbox | ○ AudioToolbox | ○ Media Foundation | ○ Media Foundation |
| PCM S16LE (WAV) | ○ パススルー | ○ パススルー | ○ パススルー | ○ パススルー |
| MP3 | ○ AudioToolbox | - | ○ Media Foundation | - |
| ALAC | ○ AudioToolbox | - | ○ Media Foundation | - |
| ストリームコピー | - | ○ | - | ○ |

---

## 4. HWアクセラレーション対応表

### デコード

| HWアクセル | プラットフォーム | 対応コーデック |
|---|---|---|
| VideoToolbox | macOS Apple Silicon | H.264, HEVC, ProRes |
| Media Foundation | Windows 10+ | H.264, HEVC, WMV3, VC-1 |

### エンコード

| HWアクセル | プラットフォーム | 対応コーデック |
|---|---|---|
| VideoToolbox | macOS Apple Silicon | H.264, HEVC, ProRes (Proxy/LT/422/HQ/4444) |
| Media Foundation | Windows 10+ | H.264, HEVC, WMV3 |

### HW/SW フォールバック動作

HW 失敗時は `VideoEncodeSettings::allowHwFallback = true`（デフォルト）の場合、SW 処理へ自動フォールバックします。

| 設定 | 動作 |
|---|---|
| `allowHwFallback = true`（デフォルト） | HW 初期化失敗時に SW デコーダー/エンコーダーへ自動移行 |
| `allowHwFallback = false` | HW 初期化失敗時にエラーを返す（SW への移行なし） |
| `preferredHwAccel = HwAccelType::None` | SW を最初から選択（HW 試行なし） |
| `preferredHwAccel = HwAccelType::D3D11VA` | Windows: D3D11 HW を最優先で選択 |

**macOS (VideoToolboxProvider):**
デコード初期化時に `kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder` を指定して HW デコーダーを要求します。
HW デコーダーが利用できない（旧チップ・非対応コーデック等）場合、`allowHwFallback = true` であれば SW デコーダーで再試行します。
エンコードも同様のフォールバック動作を行います。

**Windows (MediaFoundationProvider):**
`MFTEnumEx` でコーデック/コンテナに対応する MFT（Media Foundation Transform）を列挙し、`priority` リストの先頭から順に初期化を試みます。
HW MFT（D3D11 対応）が見つからない場合、`allowHwFallback = true` であれば SW MFT にフォールバックします。
WMV3 / VC-1 についても同様に HW/SW の自動選択が機能します。

**`VideoDecoder::init()` の `priority` パラメータ:**
```cpp
// HW を優先し、失敗時は SW へフォールバック
std::vector<pbve::HwAccelType> priority = {
    pbve::HwAccelType::VideoToolbox,  // macOS HW
    pbve::HwAccelType::None           // SW フォールバック
};
decoder.init(streamInfo, &hwAccelMgr, priority);

// SW のみ使用（HW を試みない）
decoder.init(streamInfo, nullptr);  // hwAccelMgr=nullptr で SW 強制
```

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
全公開メソッドは `std::recursive_mutex` で保護されており、マルチスレッドから安全に呼び出せます。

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
| `void setBackendPolicy(BackendPolicy policy)` | バックエンド選択ポリシーを設定する |
| `BackendPolicy getBackendPolicy() const` | 現在のバックエンドポリシーを取得する |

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
| `std::map<std::string, std::string> getMetadata() const` | コンテナメタデータ（コーデック情報等）をキー・値マップで取得する |

#### 動画デコード

| メソッド | 説明 |
|---|---|
| `VideoFrame decodeNextFrame()` | 次のビデオフレームをデコードする。EOS/エラー時は `isValid()==false` |
| `VideoFrame seekToPts(int64_t pts)` | 指定PTSに最も近いキーフレームにシークしてフレームを返す。GOP跨ぎは自動処理 |
| `VideoFrame seekToSeconds(double seconds)` | 指定秒数にシークしてフレームを返す |
| `VideoFrame seekToPtsAccurate(int64_t pts)` | 指定PTSに**正確**にシークしてフレームを返す（編集用途向け）。`seekToPts()` より遅いが任意フレームが確実に取れる |
| `VideoFrame seekToSecondsAccurate(double seconds)` | 指定秒数に正確にシークしてフレームを返す（`seekToPtsAccurate()` の秒数版） |

#### Seek API の使い分け

| メソッド | 速度 | 精度 | ユースケース |
|---------|------|------|------------|
| `seekToPts(pts)` | 高速 | キーフレーム精度 | リアルタイムスクラブ、プレビュー |
| `seekToSeconds(sec)` | 高速 | キーフレーム精度 | リアルタイムスクラブ |
| `seekToPtsAccurate(pts)` | 低速 | フレーム正確 | サムネイル生成、フレームキャプチャ、エクスポート精度確認 |
| `seekToSecondsAccurate(sec)` | 低速 | フレーム正確 | サムネイル生成、フレームキャプチャ |

**`seekToPts()` の動作:**
- 最近傍のキーフレーム（Iフレーム）にジャンプ
- 目標 PTS より**前のフレーム**が返る可能性がある
- GOP 先頭へのシーク + 1フレームデコード（高速）

**`seekToPtsAccurate()` の動作:**
- キーフレームにシーク後、目標 PTS まで GOP 内を順次デコード
- 目標フレームを**正確に**返す（目標PTS + 2秒以内で打ち切り）
- フレーム数分のデコードが必要（低速）

```cpp
// スクラブバー操作（高速で十分）
void onScrubBarMoved(double seconds) {
    frame = engine.seekToSeconds(seconds); // seekToPts 相当
    updatePreview(frame);
}

// サムネイル生成（正確さが必要）
VideoFrame thumb = engine.seekToPtsAccurate(exactPts);
```

#### 正確シーク API（`seekToPtsAccurate` / `seekToSecondsAccurate`）

編集ソフトのフレーム精度カット・サムネイル確定生成など、**任意 PTS のフレームを確実に取得**したい用途向けの API です。

**動作原理:**

1. `seekToPts()` と同様に最寄りキーフレームにデマルチプレクサをシークする
2. キーフレームから目的 PTS まで順次デコードして進める（フレームをスキップせず逐次デコード）
3. 目的 PTS 以降の最初のフレーム（誤差 ±1 フレーム以内）を返す

**`seekToPts()` との違い:**

| 項目 | `seekToPts()` | `seekToPtsAccurate()` |
|---|---|---|
| 速度 | 高速（キーフレームまで飛ぶ） | 低速（GOP 長分の追加デコードあり） |
| 精度 | キーフレーム単位 | フレーム単位（±1 フレーム以内） |
| 用途 | 通常再生・プレビュー | 編集カット・サムネイル確定生成 |

**性能目安:** GOP 長（通常 30〜60 フレーム）分の追加デコードコストがかかります。リアルタイム再生には `seekToPts()` を使用してください。

```cpp
// 10.5秒の正確なフレームを取得（編集ソフトのカット点確定など）
auto frame = engine.seekToSecondsAccurate(10.5);
if (frame.isValid()) {
    // frame.pts は 10.5秒に最も近いフレームの PTS
}

// PTS 直接指定
int64_t targetPts = pbve::secondsToPts(30.0, vs.timeBase);
auto frame2 = engine.seekToPtsAccurate(targetPts);
```

#### SeekOptions による精度・性能制御

`seekToPtsAccurate()` / `seekToSecondsAccurate()` には `SeekOptions` を渡すことで動作を細かく制御できます:

```cpp
struct SeekOptions {
    int    maxDecodeFrames = -1;    // 最大デコードフレーム数（-1 = 制限なし）
    double maxDecodeSeconds = 2.0;  // タイムアウト秒数
    bool   requireExactMatch = false; // 一致しなければ無効フレームを返す
};
```

**用途別設定例:**

```cpp
// 通常のサムネイル生成（デフォルト設定）
VideoFrame thumb = engine.seekToPtsAccurate(pts);  // SeekOptions{} = デフォルト

// CPU 負荷制限あり（最大 60 フレームデコード）
SeekOptions opts;
opts.maxDecodeFrames = 60;
VideoFrame frame = engine.seekToPtsAccurate(pts, opts);

// エクスポート精度確認（完全一致のみ許容）
SeekOptions exactOpts;
exactOpts.requireExactMatch = true;
exactOpts.maxDecodeSeconds = 5.0;  // より長くスキャン
VideoFrame exactFrame = engine.seekToPtsAccurate(pts, exactOpts);
if (!exactFrame.isValid()) {
    // 目的フレームが見つからなかった（カット点がキーフレーム間にある可能性）
    fallbackToApproximateSeek(pts);
}
```

**`requireExactMatch` の用途:**
- `false`（デフォルト）: 最近傍フレームを返す。スクラブ・プレビューに適する
- `true`: tolerance（±1フレーム）を超える誤差がある場合は `isValid()==false` を返す。
  フレーム単位の精度が必要なエクスポート検証などに使用する

#### フレーム番号API（CFR素材向け）

| メソッド | 説明 |
|---|---|
| `int64_t getTotalFrameCount() const` | 総フレーム数を返す（CFR前提、VFR素材では不正確な場合がある） |
| `VideoFrame decodeFrameAt(int64_t frameNumber)` | フレーム番号指定でシーク・デコードする（CFR専用、0始まり） |

#### タイムコードAPI（SMPTE）

| メソッド | 説明 |
|---|---|
| `Timecode ptsToTimecode(int64_t pts) const` | PTSをSMPTEタイムコードに変換する |
| `VideoFrame seekToTimecode(const Timecode& tc)` | タイムコード指定でシーク・デコードする |

#### 音声デコード

| メソッド | 説明 |
|---|---|
| `AudioFrame decodeNextAudio()` | 次のオーディオフレームをデコードする。EOS/エラー時は `isValid()==false` |
| `AudioFrame seekAudioToPts(int64_t pts)` | 音声を指定PTSにシークする |

#### マルチストリーム音声選択

| メソッド | 説明 |
|---|---|
| `void setActiveAudioStreamIndex(int streamIdx)` | デコードに使う音声ストリームインデックスを設定する（-1=デフォルト） |
| `int getActiveAudioStreamIndex() const` | 現在アクティブな音声ストリームインデックスを取得する |

#### 音声ピーク取得（DAW波形表示用）

| メソッド | 説明 |
|---|---|
| `AudioPeakData getAudioPeaks(double startSec, double endSec, int numBands = 512)` | 指定範囲の音声ピーク/RMSデータを取得する（ブロッキング処理） |

> ⚠️ **ブロッキング処理**: `getAudioPeaks()` は UI スレッドから呼ぶとフリーズします。波形表示には `getAudioPeaksAsync()` の使用を推奨します（セクション 19 参照）。

> **注意:** `getAudioPeaks()` は内部でシーク・デコードを行い、デコーダの位置が変わります。呼び出し後に必要に応じて `seekToPts()` や `seekAudioToPts()` で元位置に戻してください。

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

#### 色空間変換 API（setColorSpaceConversion / isSourceHDR / getSourceColorInfo）

詳細は [セクション22](#22-色空間変換-api) を参照。

| メソッド | 説明 |
|---|---|
| `void setColorSpaceConversion(ColorSpaceConversion mode, const ToneMappingParams& params = {})` | 色空間変換モードとトーンマッピングパラメータを設定する |
| `ColorSpaceConversion getColorSpaceConversion() const` | 現在の色空間変換モードを返す |
| `bool isSourceHDR() const` | ソース映像が HDR か否かを返す（`open()` 後に呼ぶこと） |
| `std::pair<ColorPrimaries, TransferCharacteristics> getSourceColorInfo() const` | ソース映像の色空間情報（原色・伝達特性）を返す |

#### getSourcePixelFormat / isSource10bit

10bit 素材（P010LE / YUV420P10LE 等）を扱うための API。

| メソッド | 説明 |
|---|---|
| `PixelFormat getSourcePixelFormat() const` | ソース映像のピクセルフォーマットを返す（`open()` 前は `PixelFormat::None`） |
| `bool isSource10bit() const` | ソース映像が 10bit かどうかを返す（`P010LE` / `YUV420P10LE` 等が対象） |

**P010LE / P010 について**

- macOS VideoToolbox および Windows Media Foundation の 10bit HW デコード出力は `PixelFormat::P010LE`（`P010` はエイリアス）
- `Compositor::composite()` は P010LE フレームを自動的に RGBA に変換してから合成する
- `generateThumbnail()` も P010LE に対応済み
- 10bit 素材の詳細な設計は [セクション24](#24-10bit-パイプライン-api) を参照

#### マルチトラック音声ミキサー

詳細は [セクション23](#23-マルチトラック音声ミキサー-api) を参照。

| メソッド | 説明 |
|---|---|
| `void setAudioTrackMixSettings(const AudioTrackMixSettings& settings)` | 指定トラックのミックス設定を行う |
| `AudioTrackMixSettings getAudioTrackMixSettings(int trackIndex) const` | 指定トラックのミックス設定を取得する |
| `void resetAllAudioTrackMixSettings()` | 全トラックの設定をリセットし、マスターボリュームを 1.0 に戻す |
| `AudioFrame mixAudioTracksAtPts(int64_t pts)` | 全音声トラックをミックスした AudioFrame を返す（出力は常に `SampleFormat::FLTP`） |
| `void setMasterVolume(float vol)` | マスターボリュームを設定する（0.0〜4.0、全トラック合算後に適用） |
| `float getMasterVolume() const` | 現在のマスターボリュームを取得する |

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

コンテナファイルのデマルチプレクサです。
macOS では `AVAsset` (AVFoundation)、Windows では `IMFSourceReader` (Media Foundation) を使用して動画・音声パケットをストリームごとに分離します。

コピー禁止。低レベルAPIとして `pbVideoEngine` から内部的に使用されますが、直接使用することも可能です。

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
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.3 `VideoDecoder` / `AudioDecoder`

**ヘッダ:** `include/pbVideoEngine/Decoder.h`

動画・音声ストリームのデコーダです。
macOS では VideoToolbox / AudioToolbox、Windows では Media Foundation MFT を使用します。
HW 優先で初期化し、失敗時は SW にフォールバックします。

#### `VideoDecoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const VideoStreamInfo& streamInfo, HwAccelManager* hwAccelMgr, const std::vector<HwAccelType>& priority = {})` | デコーダを初期化する。`hwAccelMgr=nullptr` でSW強制 |
| `void flush()` | デコーダのバッファをフラッシュする（シーク後に必ず呼ぶ） |
| `VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet)` | パケットを送信してデコード済みフレームを受け取る |
| `VideoFrame drain()` | EOS後に残存するフレームを取り出す（ドレイン処理） |
| `HwAccelType getActiveHwAccel() const` | アクティブなHWアクセル種別を返す |
| `std::string getDecoderName() const` | 使用中のデコーダ名を返す（例: `"VideoToolbox"`, `"MediaFoundation"`） |
| `void close()` | デコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

**`init()` の `priority` パラメータについて:**

`priority` は `HwAccelType` の優先順リストです。先頭から順に初期化を試み、成功した最初のデコーダーを使用します。

```cpp
// HW 優先 → SW フォールバック（デフォルト動作と同等）
std::vector<pbve::HwAccelType> priority = {
    pbve::HwAccelType::VideoToolbox,  // macOS: VideoToolbox HW を最優先
    pbve::HwAccelType::None           // 失敗時は SW にフォールバック
};

// Windows: Media Foundation HW → SW
std::vector<pbve::HwAccelType> priority = {
    pbve::HwAccelType::D3D11VA,  // D3D11 HW
    pbve::HwAccelType::None      // SW フォールバック
};

// SW 固定（`hwAccelMgr=nullptr` も同等）
decoder.init(streamInfo, nullptr);
```

macOS では `kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder` キーで HW デコーダーを要求し、失敗した場合（`priority` に `None` が含まれる場合）は SW で再初期化します。
Windows では `MFTEnumEx` で対応 MFT を列挙し、D3D11 対応 MFT → SW MFT の順で試行します。WMV3 / VC-1 も同じメカニズムで HW/SW が選択されます。

#### `AudioDecoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const AudioStreamInfo& streamInfo)` | デコーダを初期化する |
| `void flush()` | バッファをフラッシュする（シーク後に呼ぶ） |
| `AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet)` | パケットを送信してオーディオフレームを受け取る |
| `AudioFrame drain()` | ドレイン処理 |
| `std::string getDecoderName() const` | 使用中のデコーダ名を返す |
| `void close()` | デコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.4 `VideoEncoder` / `AudioEncoder` / `Muxer`

**ヘッダ:** `include/pbVideoEngine/Encoder.h`

動画・音声エンコーダと、コンテナへの書き出しを担当するMuxerです。
macOS では VideoToolbox / AudioToolbox / AVAssetWriter、Windows では Media Foundation MFT / IMFSinkWriter を使用します。

#### `VideoEncoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const VideoEncodeSettings& settings, HwAccelManager* hwAccelMgr)` | エンコーダを初期化する |
| `EncodedPacket encode(const VideoFrame& frame)` | ビデオフレームをエンコードする。まだパケットがない場合は `isValid()==false` |
| `EncodedPacket drain()` | 残パケットをフラッシュするドレイン処理 |
| `HwAccelType getActiveHwAccel() const` | アクティブなHWアクセル種別を返す |
| `std::string getEncoderName() const` | 使用中のエンコーダ名を返す（例: `"VideoToolbox"`, `"MediaFoundationH264"`） |
| `void close()` | エンコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

#### `AudioEncoder` メソッド一覧

| メソッド | 説明 |
|---|---|
| `bool init(const AudioEncodeSettings& settings)` | エンコーダを初期化する |
| `EncodedPacket encode(const AudioFrame& frame)` | オーディオフレームをエンコードする |
| `EncodedPacket drain()` | ドレイン処理 |
| `std::string getEncoderName() const` | 使用中のエンコーダ名を返す |
| `void close()` | エンコーダを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

#### `Muxer` メソッド一覧

エンコード済みパケットをコンテナファイルに書き出します。
macOS では `AVAssetWriter`、Windows では `IMFSinkWriter` を使用します。

| メソッド | 説明 |
|---|---|
| `bool open(const std::string& outputPath, const std::string& formatName = "")` | 出力ファイルを開く。`formatName` が空の場合は拡張子から自動判定 |
| `bool writeHeader()` | コンテナヘッダを書き込む |
| `bool writePacket(const EncodedPacket& packet)` | エンコード済みパケットを書き込む |
| `bool finalize()` | トレーラを書き込んでファイルを閉じる |
| `void close()` | Muxerを閉じる |
| `PbveError getLastError() const` | 最後のエラーを取得する |

---

### 5.5 `AudioProcessor`

**ヘッダ:** `include/pbVideoEngine/AudioProcessor.h`

OS ネイティブ API を使った音声変換プロセッサです。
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

OS ネイティブ API を使ったビデオフィルタグラフです。

#### 主な用途

- スロー再生: PTSスケーリング
- CFR変換: VFR素材を一定フレームレートに変換
- テロップ挿入: テキストオーバーレイ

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
| `std::optional<VideoFrame> get(int64_t pts, int64_t tolerancePts = -1) const` | PTSに最も近いキャッシュフレームを取得する。キャッシュミス時は `std::nullopt` |
| `void clear()` | キャッシュを全クリアする |
| `void evictBefore(int64_t beforePts)` | 指定PTS未満のフレームを削除する（メモリ節約） |
| `int size() const` | キャッシュ内のフレーム数を返す |
| `void setMaxFrames(int maxFrames)` | 最大キャッシュフレーム数を変更する |
| `double getHitRate() const` | キャッシュヒット率を返す（0.0 〜 1.0） |

#### pbVideoEngine 経由のフレームキャッシュ制御

`pbVideoEngine` メインクラスからは以下のメソッドでキャッシュを操作できます:

### フレームキャッシュ制御

| メソッド | 説明 |
|---------|------|
| `setFrameCacheSize(int maxFrames)` | キャッシュ最大フレーム数を設定（デフォルト: 30） |
| `invalidateFrameCache()` | キャッシュを全クリア（シーク後・編集操作後に使用） |
| `getFrameCacheHitRate()` | キャッシュヒット率を返す（0.0〜1.0、パフォーマンス測定用） |
| `enablePrefetch(bool)` | プリフェッチスレッドの有効/無効を切り替え |
| `requestPrefetch(int64_t pts)` | 指定 PTS を中心にプリフェッチをリクエスト |

**典型的な使い方（編集ソフト）:**
```cpp
// 大きなタイムラインでは多めに設定
engine.setFrameCacheSize(120);
engine.enablePrefetch(true);

// シーク後はキャッシュをクリア（古いフレームが返らないよう）
engine.seekToPts(targetPts);
engine.invalidateFrameCache();

// パフォーマンス監視
double hitRate = engine.getFrameCacheHitRate();
if (hitRate < 0.5) {
    // キャッシュ増量を検討
    engine.setFrameCacheSize(engine.getFrameCacheSize() * 2);
}
```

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
| `bool isVideoFrameOnTime(int64_t videoPts, const TimeBase& videoTimeBase) const` | 指定VideoフレームPTSがマスタークロックと同期しているか判定する（`true`=表示すべき） |
| `int64_t resolveSeekKeyframePts(int64_t targetPts) const` | シーク先PTSに対してキーフレームPTSを返す |
| `void onSeek(int64_t newPts)` | シーク後の内部状態をリセットする |
| `void setEditRange(const EditRange& range)` | 編集選択範囲（in/out点）を設定する |
| `EditRange getEditRange() const` | 現在の編集選択範囲を取得する |
| `bool isInRange(int64_t pts) const` | 指定PTSが選択範囲内か判定する |
| `int64_t sanitizePts(int64_t rawPts) const` | 不正PTS（INT64_MIN等）を0に変換する |
| `int64_t estimateNextPts(int64_t currentPts, int64_t duration) const` | 前フレームのPTSから次フレームのPTSを推定する |

---

### 5.9 `HwAccelManager`

**ヘッダ:** `include/pbVideoEngine/HwAccelManager.h`

プラットフォーム別のHWアクセラレーション管理クラスです。

**デフォルト優先順位:**
- macOS: `VideoToolbox` → `SW`
- Windows: `MediaFoundation` → `SW`

#### メソッド一覧

| メソッド | 説明 |
|---|---|
| `std::vector<HwAccelType> getAvailable() const` | 利用可能なHWアクセル一覧を優先順で返す |
| `bool isAvailable(HwAccelType type) const` | 指定HWアクセルが利用可能か確認する |
| `bool initHwDevice(HwAccelType type)` | HWデバイスコンテキストを初期化する |
| `HwAccelType getActiveType() const` | アクティブなHWアクセル種別を返す |
| `std::string getHwDecoderName(VideoCodec codec, HwAccelType hwType) const` | 指定コーデック・HWアクセル組み合わせのデコーダ名を返す |
| `std::string getHwEncoderName(VideoCodec codec, HwAccelType hwType) const` | 指定コーデック・HWアクセル組み合わせのエンコーダ名を返す |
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

    // チャンネルレイアウト（ビットマスク）
    uint64_t channelLayout = 0;

    // データ（平面形式の場合はchannels分、インターリーブは[0]のみ）
    std::vector<std::vector<uint8_t>> data;

    bool isValid() const;               // format != None && sampleRate > 0
    double presentationTimeSec() const; // ptsを秒に変換して返す
    double durationSec() const;         // numSamples / sampleRate
};
```

---

### 6.3 `StreamInfo` / `VideoStreamInfo` / `AudioStreamInfo`

ファイルのストリーム情報を表す構造体です。

```cpp
/// 動画ストリーム情報
struct VideoStreamInfo {
    int streamIndex = -1;
    VideoCodec codec = VideoCodec::None;
    int width = 0;
    int height = 0;
    TimeBase timeBase;
    TimeBase frameRate;          // フレームレート (fps = frameRate.num/frameRate.den)
    int64_t durationPts = 0;     // 総Duration [PTS単位]
    double durationSec = 0.0;
    int64_t bitrate = 0;         // [bps]
    PixelFormat pixelFormat = PixelFormat::None;
    bool isVFR = false;          // 可変フレームレートか
    bool isHDR = false;          // HDRコンテンツか (PQ/HLG検出時 true)
    ColorPrimaries colorPrimaries = ColorPrimaries::Unspecified;
    TransferCharacteristics transferCharacteristics = TransferCharacteristics::Unspecified;
    std::string codecName;       // コーデック識別名
    std::string profile;         // コーデックプロファイル（例: "High"）
    std::vector<uint8_t> codecConfig;  // avcC/hvcC等のコーデック設定データ
    int nalLengthSize = 4;             // NAL長フィールドバイト数（通常4）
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
    std::string formatName;      // コンテナ形式（"mp4", "mov"等）
    double durationSec = 0.0;
    int64_t fileSize = 0;        // [bytes]

    std::vector<VideoStreamInfo> videoStreams;
    std::vector<AudioStreamInfo> audioStreams;

    int defaultVideoStreamIndex = -1;
    int defaultAudioStreamIndex = -1;

    bool hasVideo() const { return !videoStreams.empty(); }
    bool hasAudio() const { return !audioStreams.empty(); }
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
    std::vector<uint8_t> rgbaData;  // RGBA 8bit ピクセルデータ（width*height*4バイト）

    bool isValid() const { return !rgbaData.empty() && width > 0; }
};
```

---

### 6.5 `ExportProfile` / `VideoEncodeSettings` / `AudioEncodeSettings`

エクスポート設定を表す構造体です。

```cpp
/// 動画エンコード設定
struct VideoEncodeSettings {
    VideoCodec codec = VideoCodec::H264;
    int width = 0;                // 0=入力と同じ
    int height = 0;               // 0=入力と同じ
    TimeBase frameRate;           // 0/0=入力と同じ
    int bitrate = 0;              // [bps] 0=品質ベース
    int crf = 23;                 // CRF値（H.264/H.265用）
    ProResProfile proResProfile = ProResProfile::HQ;  // ProRes用（macOS専用）

    PixelFormat pixelFormat = PixelFormat::None;  // None=自動

    // HW アクセラレーション設定
    // None = プラットフォーム標準HWを自動選択（macOS: VideoToolbox, Windows: Media Foundation）
    // D3D11VA = Windows D3D11 HW を明示指定
    HwAccelType preferredHwAccel = HwAccelType::None;

    // HW初期化失敗時に SW エンコーダーへ自動フォールバックするか（デフォルト: true）
    // false に設定すると HW 失敗時にエラーを返す
    bool allowHwFallback = true;
};

/// 音声エンコード設定
struct AudioEncodeSettings {
    AudioCodec codec = AudioCodec::AAC;
    int sampleRate = 0;           // 0=入力と同じ
    int channels = 0;             // 0=入力と同じ
    uint64_t channelLayout = 0;
    int bitrate = 128000;         // [bps]
    SampleFormat sampleFormat = SampleFormat::None;  // None=自動
};

/// エクスポートプロファイル全体
struct ExportProfile {
    std::string outputPath;
    VideoEncodeSettings video;
    AudioEncodeSettings audio;
    bool copyVideoStream = false;  // 動画ストリームをコピー（再エンコードなし）
    bool copyAudioStream = false;  // 音声ストリームをコピー
    bool fastStart = true;         // MP4 faststart（moov atomを先頭に）
};
```

---

### 6.6 `RawPacket` / `EncodedPacket`

デマルチプレクス済みパケットとエンコード済みパケットを表す構造体です。

```cpp
struct RawPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    std::vector<uint8_t> data;
    bool isKeyFrame = false;

    bool isValid() const { return streamIndex >= 0 && !data.empty(); }
};

struct EncodedPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    std::vector<uint8_t> data;
    bool isKeyFrame = false;
    bool isVideo = true;

    bool isValid() const { return !data.empty(); }
};
```

---

### 6.7 `AudioConvertParams`

音声変換パラメータを表す構造体です（`AudioProcessor::init()` に渡す）。

```cpp
struct AudioConvertParams {
    int srcSampleRate = 44100;
    int dstSampleRate = 44100;
    int srcChannels = 2;
    int dstChannels = 2;
    uint64_t srcChannelLayout = 0;
    uint64_t dstChannelLayout = 0;
    SampleFormat srcFormat = SampleFormat::FLTP;
    SampleFormat dstFormat = SampleFormat::S16;
};
```

---

### 6.8 `FilterConfig`

フィルタグラフ設定を表す構造体です（`FilterGraph::init()` に渡す）。

```cpp
struct FilterConfig {
    int srcWidth = 0;
    int srcHeight = 0;
    PixelFormat srcFormat = PixelFormat::None;
    TimeBase srcTimeBase;
    TimeBase srcFrameRate;
    std::string filterSpec;  // フィルタ記述文字列（例: "scale=1920:1080"）
};
```

---

### 6.9 `EditRange`

タイムライン上の選択範囲（in/out点）を表す構造体です。

```cpp
struct EditRange {
    int64_t inPts  = 0;    // 範囲開始PTS
    int64_t outPts = 0;    // 範囲終了PTS
    TimeBase timeBase;
};
```

---

### 6.10 `TimeBase`

PTS の時間単位を表す有理数構造体です。

```cpp
struct TimeBase {
    int num = 1;  // 分子
    int den = 1;  // 分母
};

// 変換ユーティリティ（inline関数）
double ptsToSeconds(int64_t pts, const TimeBase& tb);
int64_t secondsToPts(double sec, const TimeBase& tb);
```

`TimeBase{1, 90000}` の場合、PTS=90000 = 1秒を意味します。

---

### 6.11 `Timecode` (SMPTE)

SMPTEタイムコードを表す構造体です。ドロップフレーム（29.97fps等）に対応しています。

```cpp
struct Timecode {
    int hours   = 0;
    int minutes = 0;
    int seconds = 0;
    int frames  = 0;
    bool dropFrame = false;  // ドロップフレーム (29.97fps 用)

    bool isValid() const;
};
```

#### タイムコード変換ユーティリティ（inline関数）

```cpp
/// PTSをSMPTEタイムコードに変換
Timecode ptsToTimecode(int64_t pts, const TimeBase& tb, const TimeBase& fps);

/// SMPTEタイムコードをPTSに変換
int64_t timecodeToPts(const Timecode& tc, const TimeBase& tb, const TimeBase& fps);

/// タイムコードを文字列に変換（"HH:MM:SS:FF" または "HH:MM:SS;FF" (ドロップ)）
std::string timecodeToString(const Timecode& tc);
```

#### フレーム番号変換ユーティリティ（inline関数、CFR専用）

```cpp
/// フレーム番号をPTSに変換
int64_t frameNumberToPts(int64_t frameNumber, const TimeBase& tb, const TimeBase& fps);

/// PTSをフレーム番号に変換
int64_t ptsToFrameNumber(int64_t pts, const TimeBase& tb, const TimeBase& fps);
```

---

### 6.12 `AudioPeakData`

DAW の波形表示に必要な音声ピーク/RMS データを表す構造体です。
`pbVideoEngine::getAudioPeaks()` が返します。

```cpp
struct AudioPeakData {
    int channels = 0;            // チャンネル数
    int numBands = 0;            // バンド数（時間軸分割数）
    double startSec = 0.0;       // 解析開始時刻 [秒]
    double endSec   = 0.0;       // 解析終了時刻 [秒]

    // ピーク値 [channels][numBands] — 正規化済み 0.0〜1.0
    std::vector<std::vector<float>> peak;
    // RMS値 [channels][numBands] — 正規化済み 0.0〜1.0
    std::vector<std::vector<float>> rms;

    bool isValid() const { return channels > 0 && numBands > 0 && !peak.empty(); }
};
```

---

## 7. 列挙型リファレンス

---

### 7.1 `VideoCodec`

```cpp
enum class VideoCodec {
    None = 0,
    H264,       // H.264 / AVC
    HEVC,       // H.265 / HEVC
    ProRes,     // Apple ProRes (422/4444等, macOS専用)
    VP8,        // VP8 (NativeOnly構成では非対応)
    VP9,        // VP9 (NativeOnly構成では非対応)
    AV1,        // AV1 (NativeOnly構成では非対応)
    MPEG2Video, // MPEG-2 Video
    MPEG4,      // MPEG-4 Part 2
    WMV3,       // WMV3
    VC1,        // VC-1
    Theora,     // Theora
    MJPEG,      // Motion JPEG
    Copy,       // ストリームコピー（再エンコードなし）
};
```

---

### 7.2 `AudioCodec`

```cpp
enum class AudioCodec {
    None = 0,
    PCM_S16LE,  // PCM 16bit signed little-endian
    PCM_S24LE,  // PCM 24bit signed little-endian
    PCM_S32LE,  // PCM 32bit signed little-endian
    PCM_F32LE,  // PCM 32bit float little-endian
    PCM_F64LE,  // PCM 64bit float little-endian
    AAC,        // AAC
    MP3,        // MP3
    Opus,       // Opus
    FLAC,       // FLAC
    Vorbis,     // Vorbis
    ALAC,       // ALAC (Apple Lossless)
    Copy,       // ストリームコピー
};
```

---

### 7.3 `HwAccelType`

```cpp
enum class HwAccelType {
    None = 0,      // ソフトウェア処理
    VideoToolbox,  // macOS VideoToolbox
    D3D11VA,       // Windows D3D11 Video Acceleration
    QSV,           // Intel Quick Sync Video
    NVENC,         // NVIDIA NVENC/NVDEC
    AMF,           // AMD AMF
};
```

---

### 7.4 `PixelFormat`

```cpp
enum class PixelFormat {
    None = 0,
    YUV420P,      // 8bit YUV 4:2:0 平面
    YUV422P,      // 8bit YUV 4:2:2 平面
    YUV444P,      // 8bit YUV 4:4:4 平面
    YUV420P10LE,  // 10bit YUV 4:2:0 平面
    YUV422P10LE,  // 10bit YUV 4:2:2 平面
    NV12,         // 8bit YUV 4:2:0 Semi-planar (HW用)
    NV21,         // 8bit YUV 4:2:0 Semi-planar
    P010LE,       // 10bit YUV 4:2:0 Semi-planar (HW用)
    BGRA,         // 8bit BGRA
    RGBA,         // 8bit RGBA
    BGRA64,       // 16bit BGRA (各チャンネル16bit, little-endian)
    VIDEOTOOLBOX, // macOS VideoToolbox HWフレーム
    D3D11,        // Windows D3D11 HWフレーム
    CUDA,         // CUDA HWフレーム
    VAAPI,        // VAAPI HWフレーム
};
```

---

### 7.5 `SampleFormat`

```cpp
enum class SampleFormat {
    None = 0,
    U8,    // 8bit unsigned int インターリーブ
    S16,   // 16bit signed int インターリーブ
    S32,   // 32bit signed int インターリーブ
    FLT,   // 32bit float インターリーブ
    DBL,   // 64bit double インターリーブ
    U8P,   // 8bit unsigned int 平面
    S16P,  // 16bit signed int 平面
    S32P,  // 32bit signed int 平面
    FLTP,  // 32bit float 平面
    DBLP,  // 64bit double 平面
    S64,   // 64bit signed int インターリーブ
    S64P,  // 64bit signed int 平面
};
```

---

### 7.6 `ProResProfile`

```cpp
enum class ProResProfile {
    Proxy    = 0,  // ProRes 422 Proxy（最低ビットレート）
    LT       = 1,  // ProRes 422 LT
    Standard = 2,  // ProRes 422
    HQ       = 3,  // ProRes 422 HQ（推奨）
    XQ       = 4,  // ProRes 4444 XQ
    _4444    = 4,  // ProRes 4444（XQと同値）
};
```

---

### 7.7 `ColorPrimaries`

HDR/色空間情報。`VideoStreamInfo::colorPrimaries` として取得できます（ITU-T H.273準拠）。

```cpp
enum class ColorPrimaries {
    Unspecified = 0,
    BT709       = 1,   // HDTV (Rec.709) — 一般的なSDR
    BT470M      = 4,   // アナログNTSC
    BT470BG     = 5,   // アナログPAL/SECAM
    SMPTE170M   = 6,   // NTSC/SD
    SMPTE240M   = 7,   // 旧SMPTE HD
    Film        = 8,   // フィルム
    BT2020      = 9,   // Ultra HD (Rec.2020) — HDR/UHD
    SMPTE428    = 10,  // DCDM XYZ
    SMPTE431    = 11,  // DCI P3
    SMPTE432    = 12,  // P3 D65 (Display P3)
};
```

---

### 7.8 `TransferCharacteristics`

伝達特性（ガンマ / HLG / PQ）。`VideoStreamInfo::transferCharacteristics` として取得できます。

```cpp
enum class TransferCharacteristics {
    Unspecified  = 0,
    BT709        = 1,   // Rec.709 gamma — 一般的なSDR
    Gamma22      = 4,   // gamma 2.2
    Gamma28      = 5,   // gamma 2.8
    SMPTE170M    = 6,   // SMPTE 170M
    SMPTE240M    = 7,   // SMPTE 240M
    Linear       = 8,   // リニア
    Log100       = 9,   // log 100:1
    Log316       = 10,  // log 316.23:1
    IEC61966     = 11,  // IEC 61966-2-4
    BT1361E      = 12,  // BT.1361 extended
    sRGB         = 13,  // sRGB / IEC 61966-2-1
    BT2020_10    = 14,  // BT.2020 10bit
    BT2020_12    = 15,  // BT.2020 12bit
    SMPTE2084    = 16,  // PQ (HDR10 / Dolby Vision) — isHDR=true
    SMPTE428     = 17,  // DCDM
    ARIB_STD_B67 = 18,  // HLG (Hybrid Log-Gamma) — isHDR=true
};
```

---

### 7.9 `BackendPolicy`

```cpp
enum class BackendPolicy {
    Auto = 0,     // OSネイティブを優先（プラットフォーム自動選択）
    NativeOnly,   // OSネイティブ実装のみを使用（推奨）
    FfmpegOnly,   // ⚠️ 現バージョンでは使用不可。指定した場合 PbveError::NotSupported が設定される
};
```

### BackendPolicy

| 値 | 説明 |
|----|------|
| `Auto` | OS ネイティブ API を自動選択（**推奨**） |
| `NativeOnly` | VideoToolbox (macOS) / Media Foundation (Windows) を強制使用 |
| `FfmpegOnly` | **⚠️ 現バージョンでは使用不可**。指定した場合 `PbveError::NotSupported` が設定され、ポリシーは変更されない（変更前の設定を維持）。 |

> **Note**: pbVideoEngine は FFmpeg に依存しない設計です。`FfmpegOnly` は将来の互換性のために定義されていますが、現バージョンでは機能しません。

**FfmpegOnly の誤使用を検出する方法:**
```cpp
engine.setBackendPolicy(BackendPolicy::FfmpegOnly);
if (engine.getLastError() == PbveError::NotSupported) {
    // FfmpegOnly は使用不可 - Auto を使う
    engine.setBackendPolicy(BackendPolicy::Auto);
}
```

---

### 7.10 `PbveError`

```cpp
enum class PbveError {
    None = 0,
    FileNotFound,     // ファイルが見つからない
    InvalidFormat,    // サポートされていない形式
    CodecNotFound,    // 対応コーデックなし
    HwAccelFailed,    // HWアクセラレーション初期化失敗
    DecodeFailed,     // デコードエラー
    EncodeFailed,     // エンコードエラー
    SeekFailed,       // シーク失敗
    FilterFailed,     // フィルタグラフエラー
    InvalidArgument,  // 不正な引数
    NotInitialized,   // 未初期化
    EndOfStream,      // ストリーム終端
    IoError,          // I/Oエラー
    NotSupported,     // この操作は現バージョンでサポートされていない
    Unknown,          // 未知のエラー
};

const char* errorToString(PbveError err);  // エラーコードを文字列に変換
```

---

### 7.11 `LogLevel`

```cpp
enum class LogLevel { Debug, Info, Warning, Error };
using LogCallback = std::function<void(LogLevel level, const std::string& message)>;
```

---

### 7.12 `PlaybackState`

リアルタイム再生コントローラーの現在状態を表す列挙型。`getPlaybackState()` で取得する。

```cpp
enum class PlaybackState {
    Idle,        // 未開始 / 停止済み（startRealtimePlayback() 呼び出し前）
    Playing,     // 再生中（音声マスタークロック進行中）
    Paused,      // pausePlayback() による一時停止中
    Buffering,   // パケットキューが空で映像デコードを待機中（ネットワーク遅延等）
    EndOfStream, // ストリーム終端（再生完了）。stopRealtimePlayback() を呼ぶまで維持
    Error,       // エラー状態
};
```

| 状態 | 意味 |
|------|------|
| `Idle` | 未開始 / 停止済み（`startRealtimePlayback()` 呼び出し前） |
| `Playing` | 再生中（音声マスタークロック進行中） |
| `Paused` | `pausePlayback()` による一時停止中 |
| `Buffering` | パケットキューが空で映像デコードを待機中（ネットワーク遅延等） |
| `EndOfStream` | ストリーム終端（再生完了）。`stopRealtimePlayback()` を呼ぶまで維持 |
| `Error` | エラー状態 |

---

### 7.13 `RealtimeStatistics`

リアルタイム再生中のパフォーマンス統計情報を保持する構造体。`getRealtimeStatistics()` で取得する。

```cpp
struct RealtimeStatistics {
    uint64_t droppedFrames    = 0;    // 遅延スキップフレーム数
    uint64_t totalFrames      = 0;    // 表示フレーム数（VideoFrameCallback に渡した総数）
    double   decodeTimeAvgMs  = 0.0;  // 平均デコード時間 [ms]（指数移動平均 α=0.1）
    double   avgLatencyMs     = 0.0;  // 平均提示遅延 [ms]（指数移動平均 α=0.1）
    double   currentFps       = 0.0;  // 現在の FPS（直近1秒のフレームレート）
    int      videoQueueSize   = 0;    // 映像パケットキュー現在サイズ
    int      audioQueueSize   = 0;    // 音声パケットキュー現在サイズ
    int      videoQueueLimit  = 60;   // 映像パケットキュー上限（バックプレッシャ設定値）
    int      audioQueueLimit  = 60;   // 音声パケットキュー上限
};
```

| フィールド | 説明 |
|-----------|------|
| `droppedFrames` | A/V 同期維持のためスキップしたフレーム数（映像が音声より遅れた場合） |
| `totalFrames` | `VideoFrameCallback` に渡したフレーム総数 |
| `decodeTimeAvgMs` | 映像デコード処理時間の指数移動平均 [ms]（α=0.1） |
| `avgLatencyMs` | 映像提示タイミングと音声クロックの差の移動平均 [ms] |
| `currentFps` | 直近1秒のフレームレート [fps] |
| `videoQueueSize` / `audioQueueSize` | 現在のパケットキュー蓄積数 |
| `videoQueueLimit` / `audioQueueLimit` | バックプレッシャ設定値（`setVideoQueueLimit()` で変更可） |

---

## 8. グローバル関数

```cpp
namespace pbve {

/// ライブラリバージョン文字列を返す（例: "pbVideoEngine 1.0.0"）
const char* getVersion();

/// バックエンド情報を返す（例: "NativeOnly (VideoToolbox/MediaFoundation)"）
const char* getBackendInfo();

/// 利用可能なHWアクセル一覧を返す
std::vector<HwAccelType> getAvailableHwAccels();

/// サポートされている動画コーデック一覧を返す
std::vector<VideoCodec> getSupportedVideoCodecs(const std::string& containerFormat = "");

/// サポートされている音声コーデック一覧を返す
std::vector<AudioCodec> getSupportedAudioCodecs(const std::string& containerFormat = "");

} // namespace pbve
```

---

## 9. コード例

### 9.1 基本使用例（デコード）

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;

// ログコールバック設定
engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
    std::cout << msg << std::endl;
});

if (engine.open("/path/to/video.mp4")) {
    auto info = engine.getStreamInfo();
    std::cout << "Duration: " << info.durationSec << "s\n";
    std::cout << "HW Accel: " << (int)engine.getActiveHwAccel() << "\n";

    while (true) {
        auto frame = engine.decodeNextFrame();
        if (!frame.isValid()) break;
        // frame.pts, frame.data, frame.width, frame.height を使って描画等
    }
    engine.close();
}
```

---

### 9.2 PTSシーク

```cpp
auto info = engine.getStreamInfo();
const auto& vs = info.videoStreams[0];

// 10秒地点にシーク
auto frame = engine.seekToSeconds(10.0);
if (frame.isValid()) {
    std::cout << "Seeked to PTS=" << frame.pts << " ("
              << frame.presentationTimeSec() << "s)\n";
}

// PTS直接指定
int64_t pts = pbve::secondsToPts(30.0, vs.timeBase);
auto frame2 = engine.seekToPts(pts);
```

---

### 9.3 フレーム番号アクセス (CFR)

```cpp
// CFR素材向けフレーム番号API
int64_t total = engine.getTotalFrameCount();
std::cout << "Total frames: " << total << "\n";

// 100フレーム目に移動
auto frame = engine.decodeFrameAt(100);
if (frame.isValid()) {
    auto info = engine.getStreamInfo();
    const auto& vs = info.videoStreams[0];
    int64_t fn = pbve::ptsToFrameNumber(frame.pts, vs.timeBase, vs.frameRate);
    std::cout << "Frame #" << fn << " at " << frame.presentationTimeSec() << "s\n";
}
```

---

### 9.4 SMPTEタイムコード

```cpp
// PTSをタイムコードに変換
auto info = engine.getStreamInfo();
const auto& vs = info.videoStreams[0];

// 現在のフレームのタイムコードを表示
auto frame = engine.decodeNextFrame();
if (frame.isValid()) {
    pbve::Timecode tc = engine.ptsToTimecode(frame.pts);
    std::cout << "Timecode: " << pbve::timecodeToString(tc) << "\n";
    // 例: "00:01:23:15"
}

// タイムコード指定でシーク
pbve::Timecode seekTc;
seekTc.hours = 0; seekTc.minutes = 1; seekTc.seconds = 30; seekTc.frames = 0;
auto seekedFrame = engine.seekToTimecode(seekTc);

// ドロップフレーム (29.97fps) のタイムコード変換
pbve::TimeBase fps30drop{30000, 1001};
pbve::Timecode dfTc = pbve::ptsToTimecode(frame.pts, vs.timeBase, fps30drop);
std::cout << pbve::timecodeToString(dfTc) << "\n";
// 例: "00:01:23;15" (セミコロン区切りがドロップフレームの慣習)
```

---

### 9.5 エクスポート

```cpp
// H.264 + AAC で 0〜10 秒を切り出し
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
profile.audio.bitrate = 192000;

const auto& vs = engine.getStreamInfo().videoStreams[0];
engine.exportRange(
    0,
    pbve::secondsToPts(10.0, vs.timeBase),
    profile,
    [](double p) { std::cout << "Progress: " << p * 100 << "%\n"; });
```

---

### 9.6 ProRes HQエクスポート (macOS)

```cpp
// macOS専用: ProRes HQ でエクスポート
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mov";
profile.video.codec = pbve::VideoCodec::ProRes;
profile.video.proResProfile = pbve::ProResProfile::HQ;
profile.audio.codec = pbve::AudioCodec::PCM_S16LE;  // WAV形式の音声

engine.exportRangeSeconds(0.0, 30.0, profile);
```

---

### 9.7 音声波形ピーク取得 (DAW用)

```cpp
// DAW波形表示向け: 全体を512バンドに分割してピーク/RMSを取得
pbve::AudioPeakData peaks = engine.getAudioPeaks(0.0, 0.0, 512);
// endSec=0.0 はファイル末尾まで

if (peaks.isValid()) {
    std::cout << "Channels: " << peaks.channels << "\n";
    std::cout << "Bands: " << peaks.numBands << "\n";

    // チャンネル0の最大ピーク値を表示
    float maxPeak = 0.0f;
    for (float v : peaks.peak[0]) maxPeak = std::max(maxPeak, v);
    std::cout << "Max peak (ch0): " << maxPeak << "\n";

    // UIへの反映例（バンドごとにバーの高さを設定）
    for (int band = 0; band < peaks.numBands; ++band) {
        float height = peaks.peak[0][band];  // 0.0〜1.0
        // drawWaveformBar(band, height);
    }
}

// getAudioPeaks() はデコーダ位置を変更するため、必要に応じてシークして戻す
engine.seekToSeconds(0.0);
```

---

### 9.8 マルチストリーム音声選択

```cpp
auto info = engine.getStreamInfo();
std::cout << "Audio streams: " << info.audioStreams.size() << "\n";

// 音声ストリーム2を選択（複数音声トラックを持つファイルの場合）
if (info.audioStreams.size() >= 2) {
    engine.setActiveAudioStreamIndex(info.audioStreams[1].streamIndex);
}

int activeIdx = engine.getActiveAudioStreamIndex();
std::cout << "Active audio stream: " << activeIdx << "\n";

// デフォルトに戻す
engine.setActiveAudioStreamIndex(-1);
```

---

### 9.9 サムネイル生成

> **VFR 素材での動作**: `pts` に完全一致するフレームが存在しない場合、指定 PTS 以降で最初にデコード可能なフレームを返す。完全に同一フレームの取得が必要な場合は、`decodeNextFrame()` で順次デコードして `frame.pts` を照合すること。

```cpp
// 5秒地点のサムネイルを 320x180 で取得
auto thumb = engine.generateThumbnailAtSeconds(5.0, 320, 180);
if (thumb.isValid()) {
    // thumb.rgbaData: RGBA 8bit ピクセルデータ（320 x 180）
    // thumb.width = 320, thumb.height = 180
    std::cout << "Thumbnail: " << thumb.width << "x" << thumb.height << "\n";
}
```

---

### 9.10 テロップ挿入

```cpp
pbve::pbVideoEngine::TitleOverlay overlay;
overlay.text      = "Hello World";
overlay.fontSize  = 36;
overlay.colorRGBA = 0xFFFFFFFF;  // 白
overlay.x         = 50;
overlay.y         = 50;
overlay.startSec  = 2.0;
overlay.endSec    = 8.0;

engine.addTitleOverlay(overlay);

pbve::ExportProfile profile;
profile.outputPath = "/tmp/output_with_title.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
engine.exportRangeSeconds(0.0, 10.0, profile);

engine.clearTitleOverlays();
```

---

### 9.11 スロー再生エクスポート

```cpp
// 0.5倍速スロー再生として 0〜30 秒を書き出し
engine.setSlowPlaybackRatio(0.5);

pbve::ExportProfile profile;
profile.outputPath = "/tmp/slow.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
engine.exportRangeSeconds(0.0, 30.0, profile);
```

---

### 9.12 低レベルAPI使用例（Demuxer + Decoder 直接操作）

```cpp
#include <pbVideoEngine/Demuxer.h>
#include <pbVideoEngine/Decoder.h>

pbve::Demuxer demuxer;
if (!demuxer.open("/path/to/video.mp4")) return;

auto info = demuxer.getStreamInfo();
const int videoIdx = info.defaultVideoStreamIndex;

pbve::VideoDecoder decoder;
decoder.init(info.videoStreams[0], nullptr);  // SW強制 (hwAccelMgr=nullptr)

while (true) {
    auto pkt = demuxer.readNextPacket();
    if (!pkt.isValid()) {
        // EOS: ドレイン
        auto frame = decoder.drain();
        if (frame.isValid()) {
            // 最後のフレームを処理
        }
        break;
    }
    if (pkt.streamIndex == videoIdx) {
        auto frame = decoder.sendPacketAndReceiveFrame(pkt);
        if (frame.isValid()) {
            // フレームを処理
        }
    }
}

decoder.close();
demuxer.close();
```

---

### 9.13 WMV3 / VC-1 デコード (Windows)

Windows では WMV3（Windows Media Video 9）および VC-1 の入力ファイルを Media Foundation MFT で処理できます。
`engine.open()` 時にコンテナ内のコーデックを自動検出し、`MFTEnumEx` で適切な MFT を選択します。

```cpp
// Windows: WMV3 ファイルをデコードして H.264 + AAC にトランスコード
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;
engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
    std::cout << msg << std::endl;
});

if (engine.open("C:/videos/legacy_wmv.wmv")) {
    auto info = engine.getStreamInfo();
    // codecName に "wmv3" または "vc1" が入る
    std::cout << "Video codec: " << info.videoStreams[0].codecName << "\n";
    std::cout << "HW Accel: " << (int)engine.getActiveHwAccel() << "\n";

    pbve::ExportProfile profile;
    profile.outputPath = "C:/output/converted.mp4";
    profile.video.codec = pbve::VideoCodec::H264;
    profile.video.bitrate = 4000000;  // 4 Mbps
    profile.audio.codec = pbve::AudioCodec::AAC;
    profile.audio.bitrate = 192000;

    engine.exportRangeSeconds(0.0, info.durationSec, profile,
        [](double p) { std::cout << "Progress: " << p * 100 << "%\n"; });

    engine.close();
}
```

### 9.14 HW/SW フォールバック制御

```cpp
// --- パターン1: HW を強制使用（失敗時はエラー）---
pbve::ExportProfile profile;
profile.video.codec = pbve::VideoCodec::H264;
profile.video.preferredHwAccel = pbve::HwAccelType::D3D11VA;  // Windows D3D11 HW を明示
profile.video.allowHwFallback  = false;  // HW 失敗時に SW へ移行しない
profile.outputPath = "output_hw_only.mp4";
bool ok = engine.exportRangeSeconds(0.0, 10.0, profile);
if (!ok) {
    // HW エンコーダーが利用できない場合はここに来る
    std::cerr << engine.getLastErrorMessage() << "\n";
}

// --- パターン2: SW を明示指定（HW を試みない）---
pbve::ExportProfile profile_sw;
profile_sw.video.codec = pbve::VideoCodec::H264;
profile_sw.video.preferredHwAccel = pbve::HwAccelType::None;  // SW 固定
profile_sw.video.allowHwFallback  = false;
profile_sw.outputPath = "output_sw.mp4";
engine.exportRangeSeconds(0.0, 10.0, profile_sw);

// --- パターン3: HW 優先・SW フォールバック（デフォルト動作）---
pbve::ExportProfile profile_default;
profile_default.video.codec = pbve::VideoCodec::H264;
// preferredHwAccel = None（デフォルト）: プラットフォーム標準HWを自動選択
// allowHwFallback = true（デフォルト）: HW 失敗時は SW へ自動移行
profile_default.outputPath = "output_default.mp4";
engine.exportRangeSeconds(0.0, 10.0, profile_default);

// --- 低レベルAPI: デコーダーの priority リストで制御 ---
pbve::HwAccelManager hwAccelMgr;
pbve::VideoDecoder decoder;

// macOS: VideoToolbox HW → SW フォールバック
std::vector<pbve::HwAccelType> macPriority = {
    pbve::HwAccelType::VideoToolbox,
    pbve::HwAccelType::None
};
// Windows: D3D11 HW → SW フォールバック
std::vector<pbve::HwAccelType> winPriority = {
    pbve::HwAccelType::D3D11VA,
    pbve::HwAccelType::None
};
#ifdef __APPLE__
decoder.init(streamInfo, &hwAccelMgr, macPriority);
#else
decoder.init(streamInfo, &hwAccelMgr, winPriority);
#endif
std::cout << "Decoder: " << decoder.getDecoderName() << "\n";
```

---

## 10. LGPL商用利用ガイドライン

pbVideoEngine は **OS ネイティブ API のみ**を使用し、FFmpeg や他のサードパーティライブラリを一切同梱しません。

| 条件 | 内容 |
|---|---|
| **追加ライセンス義務** | なし（LGPL/GPLライブラリ不使用） |
| **バイナリ配布** | 可（追加手続き不要） |
| **プロプライエタリ製品への組み込み** | 可 |
| **ソースコード公開義務** | なし |
| **OS API利用料** | なし（VideoToolbox/Media Foundation はOS標準機能） |

---

## 11. 設計思想

| 原則 | 内容 |
|---|---|
| **フレーム番号管理禁止** | 全タイムライン操作は PTS + time_base。フレーム番号APIはCFR向けユーティリティ |
| **Audio マスタークロック** | 動画は音声 PTS に追従して表示タイミングを決定 |
| **HW 優先・SW 自動フォールバック** | `allowHwFallback = true` がデフォルト |
| **PImpl パターン** | 公開ヘッダに実装依存を露出しない（ABI 安定） |
| **FFmpeg ゼロ** | OS API のみ使用。追加バイナリ配布義務なし |
| **スレッドセーフ** | 全公開メソッドは `std::recursive_mutex` で保護 |

---

## 12. エラーハンドリング

```cpp
pbve::pbVideoEngine engine;
if (!engine.open("/path/to/video.mp4")) {
    pbve::PbveError err = engine.getLastError();
    std::string msg     = engine.getLastErrorMessage();

    switch (err) {
        case pbve::PbveError::FileNotFound:
            std::cerr << "ファイルが見つかりません: " << msg << "\n";
            break;
        case pbve::PbveError::CodecNotFound:
            std::cerr << "コーデック未対応: " << msg << "\n";
            break;
        default:
            std::cerr << "エラー [" << pbve::errorToString(err) << "]: " << msg << "\n";
            break;
    }
}
```

---

## 13. スレッドセーフ仕様

pbVideoEngine の全公開メソッドは `std::recursive_mutex` で保護されており、複数スレッドから安全に呼び出せます。

| 操作 | スレッドセーフ |
|---|---|
| `open()` / `close()` | ○ |
| `decodeNextFrame()` | ○ |
| `seekToPts()` / `seekToSeconds()` | ○ |
| `decodeNextAudio()` / `seekAudioToPts()` | ○ |
| `getStreamInfo()` | ○ |
| `generateThumbnail()` | ○ |
| `getAudioPeaks()` | ○ |
| `exportRange()` / `exportRangeSeconds()` | ○ |
| `getTotalFrameCount()` / `decodeFrameAt()` | ○ |
| `ptsToTimecode()` / `seekToTimecode()` | ○ |

> **注意:** `recursive_mutex` を使用しているため、同一スレッドから再帰的な呼び出し（例: `seekToPts()` → `decodeNextFrame()`）も安全です。
>
> ただし、`getAudioPeaks()` はシーク・デコードを内部で行うため、呼び出し後にデコーダの位置が変わります。再生位置を保持したい場合は呼び出し後に `seekToPts()` で戻してください。

---

## 13.5 コールバック設計と安全性

### 基本原則

pbVideoEngine のコールバックは以下の安全性保証を提供します:

| コールバック種別 | 呼び出し元スレッド | mutex 状態 |
|----------------|-------------------|------------|
| `VideoFrameCallback` (再生) | PlaybackController 内部スレッド | **mutex 非保持** ✅ |
| `AudioFrameCallback` (再生) | PlaybackController 内部スレッド | **mutex 非保持** ✅ |
| `ProgressCallback` (exportRange/exportRangeSeconds) | 呼び出し元スレッド | **mutex 非保持** ✅ |
| `ProgressCallback` (exportTimeline) | 呼び出し元スレッド | **mutex 非保持** ✅ |
| `BgExportProgressCallback` | BackgroundExporter 内部スレッド | **mutex 非保持** ✅ |
| `BgExportCompleteCallback` | BackgroundExporter 内部スレッド | **mutex 非保持** ✅ |
| `LogCallback` | ログ専用スレッド（`logMutex` のみ保持、`pbve::mutex` 非保持） ✅ |

### LogCallback の安全性（v1.1 改善済み）

`LogCallback` は **`pbve::mutex` とは独立した `logMutex` のみ保持した状態**で呼ばれます。
`pbve::mutex` は保持されません。

内部ではログキューを使用しており、`pbve::mutex` が保持されている間はキューに積み、
ロック解放後に `flushLogs()` でコールバックを呼び出します。

**安全なパターン（全て OK）:**
```cpp
engine.setLogCallback([&](LogLevel level, const std::string& msg) {
    // ✅ 同インスタンスの API 呼び出しが可能
    // auto info = engine.getStreamInfo(); // pbve::mutex 非保持なので安全

    // ✅ ファイル/console 書き込み
    fprintf(stderr, "[pbve] %s\n", msg.c_str());

    // ✅ 別スレッドへのディスパッチ
    logThread.post({level, msg});
});
```

> **Note**: ログメッセージは `pbve::mutex` を保持するメソッドが完了してからバッチで
> 配信されることがあります（数ms 程度の遅延）。リアルタイム性が必要な場合は
> デバッグビルドのみ有効化することを推奨します。

### コールバック内での API 呼び出し

`VideoFrameCallback` / `AudioFrameCallback` の中から同じ `pbVideoEngine` インスタンスの API を呼ぶことは **許可されています**:

```cpp
engine.setVideoCallback([&](const VideoFrame& frame) {
    // ✅ OK: mutex 非保持で呼ばれるため安全
    auto info = engine.getStreamInfo();
    ui->updateFrame(frame);
});
```

---

## 14. フェーズ1: DAW特化型API

### 14.1 サンプルレベルタイムライン（タスク1）

音声サンプル精度でのタイムライン操作を提供する。

```cpp
pbve::pbVideoEngine engine;
engine.open("/path/to/audio.mp4");

// 音声サンプル総数を取得する
int64_t totalSamples = engine.getTotalSamples();
// 例: 44100Hz × 60秒 = 2,646,000 サンプル

// PTSをサンプルインデックスに変換する
int64_t pts = 90000 * 5;  // 5秒のPTS (timebase 1/90000)
int64_t sampleIdx = engine.ptsToSample(pts);

// サンプルインデックスをPTSに変換する
int64_t backToPts = engine.sampleToPts(sampleIdx);

// 指定サンプルの音声フレームをデコードする
pbve::AudioFrame frame = engine.decodeAudioAtSample(44100 * 30); // 30秒目

// 指定サンプルにシークする
engine.seekToSample(44100 * 10); // 10秒目にシーク
```

### 14.2 同期精度制御（タスク2）

映像・音声の同期許容誤差を設定する。

```cpp
// 同期許容誤差を設定する（デフォルト: 5ms）
engine.setSyncTolerance(0.020); // 20ms に拡大（CPU節約）
engine.setSyncTolerance(0.005); // 5ms に戻す（デフォルト高精度）

// 現在の設定を取得する
double tol = engine.getSyncTolerance();

// 遅延フレーム破棄閾値を設定する（デフォルト: 200ms）
engine.setLateFrameDropThreshold(0.150); // 150ms に変更
double dropThresh = engine.getLateFrameDropThreshold();
```

#### setSyncTolerance() と setLateFrameDropThreshold() の使い分け

| API | 役割 | デフォルト | DAW推奨 |
|-----|------|-----------|---------|
| `setSyncTolerance(sec)` | 映像フレームが「表示してよい」AV誤差の許容範囲 | 5ms | 5ms |
| `setLateFrameDropThreshold(sec)` | 映像が「遅れすぎて破棄すべき」閾値（音声に追いつくためスキップ） | 200ms | 100〜200ms |

```
映像 PTS == 音声 PTS ±5ms   → 表示（syncTolerance 範囲内）
映像 PTS  < 音声 PTS -200ms → 破棄してスキップ（dropThreshold 超過）
映像 PTS  > 音声 PTS +5ms   → 待機（映像が先行）
```

> リアルタイム再生と組み合わせた設定例は「[18. リアルタイム再生 API（Round2）](#18-リアルタイム再生-apiround2)」の「同期精度制御」サブセクションも参照してください。

### 14.3 スクラブ最適化（タスク3）

非線形編集ソフトのスクラブ操作に最適化したフレームキャッシュ設定。

```cpp
// 先読みフレーム数を設定する（順方向スクラブ向け）
engine.setPreloadAheadFrames(10);  // デフォルト: 5

// 後読みフレーム数を設定する（逆方向スクラブ向け）
engine.setPreloadBehindFrames(5);  // デフォルト: 2

// ノンブロッキングでキャッシュからフレームを取得する
int64_t pts = engine.getStreamInfo().videoStreams[0].timeBase.num; // 1フレーム分
pbve::VideoFrame frame = engine.peekFrame(pts);
if (frame.isValid()) {
    // キャッシュヒット: ゼロレイテンシで取得できた
} else {
    // キャッシュミス: decodeNextFrame() で取得する
    frame = engine.decodeNextFrame();
}
```

### 14.4 音声タイムストレッチ - WSOLA（タスク4）

ピッチを保ったまま再生速度を変更する（WSOLA アルゴリズム）。

```cpp
// 0.5倍速（ピッチ保持: WSOLA）
engine.setAudioTimeStretch(0.5, true);

// 2.0倍速（ピッチ保持なし: 単純リサンプル）
engine.setAudioTimeStretch(2.0, false);

// 通常速度に戻す
engine.setAudioTimeStretch(1.0, true);
```

| パラメータ | 説明 |
|---|---|
| ratio = 0.5 | 0.5倍速（2倍の長さに伸張） |
| ratio = 1.0 | 等速（変換なし） |
| ratio = 2.0 | 2倍速（半分の長さに圧縮） |
| preservePitch = true | WSOLA で音程を保持する |
| preservePitch = false | 単純リサンプル（計算コスト低） |

### 14.5 映像オフセット補正（タスク5）

音声基準で映像のタイミングをサンプル単位で調整する。

```cpp
// 映像を 1000 サンプル遅らせる（音声が先行）
engine.setVideoOffsetSamples(1000);

// 映像を 500 サンプル早める
engine.setVideoOffsetSamples(-500);

// 現在のオフセットを取得する
int64_t offset = engine.getVideoOffsetSamples();
```

---

## 15. フェーズ2: Premiereクラス編集エンジンAPI

### 15.1 クリップ・マルチトラック（タスク6-7）

`EditTimeline` を使ったマルチトラック非線形編集。

```cpp
// タイムラインへの参照を取得する
pbve::EditTimeline& tl = engine.getEditTimeline();

// トラックを追加する
pbve::TrackId videoTrack = tl.addTrack("Video Track 1");
pbve::TrackId audioTrack = tl.addTrack("Audio Track 1");

// クリップを作成してタイムラインに配置する
pbve::Clip clip;
clip.source.filePath        = "/path/to/clip.mp4";
clip.timelineStartPts       = 0;      // タイムライン上の開始PTS
clip.sourceInPts            = 0;      // 素材の開始PTS
clip.sourceOutPts           = 90000 * 10;  // 素材の終了PTS（10秒）
clip.opacity                = 1.0f;
clip.blendMode              = pbve::BlendMode::Normal;

pbve::ClipId clipId = tl.addClip(videoTrack, clip);

// クリップをトリムする（イン点を1秒後ろに移動）
tl.trimClipIn(clipId, 90000);  // 1秒 = 90000 PTS (1/90000タイムベース)

// クリップを分割する
tl.splitClip(clipId, 90000 * 5);  // 5秒位置で分割

// トラックをミュートにする
tl.setTrackMute(audioTrack, true);
```

### 15.2 コンポジター（タスク8）

CPUベースの映像合成エンジン。複数フレームのブレンドとトランジション処理。

```cpp
pbve::CompositorEngine& comp = engine.getCompositor();

// 出力サイズを設定する
comp.setOutputSize(1920, 1080);

// 変形パラメータを設定する
pbve::TransformParams transform;
transform.x       = 0.0f;    // X位置（ピクセル）
transform.y       = 0.0f;    // Y位置（ピクセル）
transform.scaleX  = 0.5f;    // X方向スケール（0.5 = 50%）
transform.scaleY  = 0.5f;    // Y方向スケール
transform.rotation = 45.0f;  // 回転角度（度）

// フレームを合成する（ブレンドモード: Normal）
pbve::VideoFrame baseFrame = engine.decodeNextFrame();
pbve::VideoFrame overlayFrame = engine.decodeNextFrame();
comp.composite(overlayFrame, transform, 0.8f, pbve::BlendMode::Overlay);

// 結果フレームを取得する
pbve::VideoFrame result = comp.getResult();
comp.clear();

// トランジション（クロスフェード）を適用する
comp.applyTransition(baseFrame, overlayFrame, 0.5f, pbve::TransitionType::Crossfade);
pbve::VideoFrame transResult = comp.getResult();
```

**対応ブレンドモード:**

| モード | 説明 |
|---|---|
| `Normal` | 通常合成（アルファブレンド） |
| `Add` | 加算合成（明るくなる） |
| `Multiply` | 乗算合成（暗くなる） |
| `Screen` | スクリーン合成（明るくなる） |
| `Overlay` | オーバーレイ合成 |
| `Darken` | 暗い方を選択 |
| `Lighten` | 明るい方を選択 |
| `Difference` | 差分合成 |

### 15.3 キーフレームアニメーション（タスク9）

プロパティのキーフレームアニメーションを設定する。

```cpp
pbve::KeyframeEngine& kf = engine.getKeyframeEngine();

// クリップのOpacityにキーフレームを追加する
kf.addKeyframe(clipId, pbve::ClipProperty::Opacity,
    {0,          1.0f, pbve::InterpolationType::Linear});      // 0秒: 不透明
kf.addKeyframe(clipId, pbve::ClipProperty::Opacity,
    {90000 * 2,  0.0f, pbve::InterpolationType::EaseOut});     // 2秒: 透明
kf.addKeyframe(clipId, pbve::ClipProperty::Opacity,
    {90000 * 5,  1.0f, pbve::InterpolationType::EaseIn});      // 5秒: 不透明

// 指定PTSでのプロパティ値を補間して取得する
float opacity = kf.evaluate(clipId, pbve::ClipProperty::Opacity, 90000 * 1); // 1秒時点
```

**補間タイプ:**

| タイプ | 説明 |
|---|---|
| `Linear` | 線形補間 |
| `Bezier` | ベジェ曲線補間 |
| `Hold` | ホールド（ステップ変化） |
| `EaseIn` | イーズイン（加速） |
| `EaseOut` | イーズアウト（減速） |

### 15.4 Undo/Redo（タスク14）

EditCommand パターンによるアンドゥ/リドゥ。

```cpp
pbve::EditHistory& history = engine.getEditHistory();

// コマンドを実行してアンドゥ履歴に記録する
pbve::EditTimeline& tl = engine.getEditTimeline();
auto addCmd = std::make_unique<pbve::AddClipCommand>(tl, videoTrack, clip);
engine.executeCommand(std::move(addCmd));

// アンドゥ（直前の操作を元に戻す）
if (history.canUndo()) {
    history.undo();
}

// リドゥ（元に戻した操作をやり直す）
if (history.canRedo()) {
    history.redo();
}

// アンドゥ履歴を取得する
auto undoHistory = history.getUndoHistory();
for (const auto& desc : undoHistory) {
    std::cout << "  [アンドゥ可能] " << desc << "\n";
}
```

### 15.5 XML/EDLエクスポート（タスク15）

タイムラインをFCPXML（Final Cut Pro X）またはCMX3600 EDL形式でエクスポートする。

```cpp
pbve::EditTimeline& tl = engine.getEditTimeline();

// FCPXML形式でエクスポートする（Final Cut Pro X 互換）
engine.exportFcpXml(tl, "/output/project.fcpxml", "My Project");

// CMX3600 EDL形式でエクスポートする（汎用NLE互換）
engine.exportEdl(tl, "/output/project.edl", "MY_PROJECT");

// 文字列として生成する（プレビュー用）
pbve::XmlEdlExporter exporter;
std::string fcpxmlStr = exporter.generateFcpXmlString(tl, "My Project");
std::string edlStr    = exporter.generateEdlString(tl, "MY_PROJECT");
```

#### FCPXML / EDL エクスポートのサポート範囲

| 機能 | FCPXML v1.10 | CMX3600 EDL | 備考 |
|------|-------------|------------|------|
| 基本カット編集 | 対応 | 対応 | |
| トリム（in/out点） | 対応 | 対応 | |
| トランジション | 対応（一部） | 非対応 | EDL はハードカットのみ |
| マルチトラック | 対応 | 制限あり | EDL は2トラックまで推奨 |
| キーフレームアニメーション | 対応 | 非対応 | EDL 非対応 |
| 速度変更（スローモーション） | 対応 | 非対応 | EDL 非対応 |
| テロップ / タイトル | 非対応 | 非対応 | 両形式とも非対応（将来予定） |
| 音声ミックス設定 | 非対応 | 非対応 | 将来予定 |

**非対応要素の扱い**: エクスポート時に非対応要素が含まれる場合は、その要素をスキップして
ログ（`LogLevel::Warning`）を出力する。エクスポート自体は続行する。

### 15.6 タイムラインエクスポート

編集タイムラインをエンコードしてファイルに書き出す。

```cpp
pbve::ExportProfile profile;
profile.outputPath     = "/output/final.mp4";
profile.videoCodec     = pbve::VideoCodec::H264;
profile.audioCodec     = pbve::AudioCodec::AAC;
profile.videoBitrate   = 10'000'000;  // 10Mbps
profile.audioBitrate   = 192'000;     // 192kbps
profile.width          = 1920;
profile.height         = 1080;

engine.exportTimeline(tl, profile, [](double progress) {
    std::cout << "エクスポート進捗: " << (progress * 100) << "%\n";
});
```

### 15.7 プロキシメディア（タスク12）

低解像度プロキシを使って編集の応答性を向上させる。

```cpp
// プロキシメディアを登録する
engine.registerProxyMedia(
    "/storage/4K_original.mp4",   // 元ファイル（4K）
    "/proxy/4K_proxy_720p.mp4"    // プロキシ（720p）
);

// プロキシモードを有効にする（編集時）
engine.setUseProxyMedia(true);

// エクスポート時は元ファイルを参照するためオフに切り替える
engine.setUseProxyMedia(false);

bool usingProxy = engine.isUsingProxyMedia();
```

---

## 16. 新型データ構造

### 16.1 Timeline.h の主要型

```cpp
// ブレンドモード
enum class BlendMode { Normal, Add, Multiply, Screen, Overlay,
                       Darken, Lighten, Difference };

// 変形パラメータ
struct TransformParams {
    float x = 0, y = 0;           // 位置（ピクセル）
    float scaleX = 1, scaleY = 1; // スケール（1.0 = 100%）
    float rotation = 0;            // 回転角度（度）
    float anchorX = 0, anchorY = 0; // アンカーポイント
    int cropLeft = 0, cropRight = 0, cropTop = 0, cropBottom = 0; // クロップ
};

// 補間タイプ
enum class InterpolationType { Linear, Bezier, Hold, EaseIn, EaseOut };

// キーフレームポイント
struct KeyframePoint {
    int64_t timePts;
    float value;
    InterpolationType interp = InterpolationType::Linear;
    float bezierIn = 0, bezierOut = 0; // ベジェ制御点（0〜1）
};

// クリッププロパティ
enum class ClipProperty {
    Opacity, PosX, PosY, ScaleX, ScaleY, Rotation, Volume,
    CropLeft, CropRight, CropTop, CropBottom
};

// トランジション
enum class TransitionType { None, Crossfade, Dissolve,
                             WipeLeft, WipeRight, WipeUp, WipeDown };
```


このドキュメントは `/docs/API_Reference.md` に配置されています。

---

## 17. 音声レイテンシ補正 API（Round2）

ASIOやAudioUnit等の外部デバイス使用時に発生する音声出力レイテンシを補正してA/V同期を維持する。

| メソッド | 説明 |
|---------|------|
| `void setAudioLatencyCompensation(int64_t samples)` | 音声レイテンシをサンプル数で設定（正=映像遅延、負=映像先行） |
| `int64_t getAudioLatencyCompensation() const` | 現在の音声レイテンシ（サンプル数）を取得 |
| `double getAudioLatencySeconds() const` | レイテンシを秒単位で取得 |

```cpp
// ASIOバッファ512サンプル(48kHz)のレイテンシ補正
engine.setAudioLatencyCompensation(512);  // 約10.7ms

double latencySec = engine.getAudioLatencySeconds();
std::cout << "補正量: " << latencySec * 1000 << "ms\n";
```

---

## 18. リアルタイム再生 API（Round2）

3スレッド（Demux/Video/Audio）構成のリアルタイム再生コントローラー。Audioマスタークロックに基づいてA/V同期を保ちながら映像・音声コールバックを発火する。

### コールバック登録

| メソッド | 説明 |
|---------|------|
| `void setVideoCallback(VideoFrameCallback cb)` | 映像フレーム準備完了コールバック登録（VideoThreadから呼ばれる） |
| `void setAudioCallback(AudioFrameCallback cb)` | 音声フレーム準備完了コールバック登録（AudioThreadから呼ばれる） |

#### コールバックのスレッド契約

| 項目 | 仕様 |
|------|------|
| 呼び出しスレッド | `VideoThread`（映像）/ `AudioThread`（音声）— メインスレッドではない |
| mutex 状態 | **mutex 非保持**（v1.1 以降）— コールバック内から同インスタンスの API 呼び出しが可能 ✅ |
| 呼び出しタイミング | 再生中のみ。`stopRealtimePlayback()` 呼び出し後は呼ばれない |
| `pausePlayback()` 中 | 映像コールバックは最後のフレームで停止（再呼び出しなし）。音声コールバックは停止 |
| UI スレッドへの転送（推奨） | macOS: `dispatch_async(dispatch_get_main_queue(), ^{ ... })` / Windows: `PostMessage()` |
| コールバック内の処理時間 | 映像: 1フレーム時間（例: 33ms@30fps）以内を推奨。超過するとフレームドロップが発生する |
| コールバック解除方法 | `setVideoCallback(nullptr)` / `setAudioCallback(nullptr)` |

**コールバック内での API 呼び出し（v1.1 以降）**

`VideoFrameCallback` / `AudioFrameCallback` は mutex 非保持で呼ばれるため、同インスタンスの API を安全に呼び出せます:

```cpp
// ✅ 安全（v1.1 以降）
engine.setVideoCallback([&](const pbve::VideoFrame& frame) {
    auto info = engine.getStreamInfo();  // OK: mutex 非保持
    ui->renderFrame(frame);
});

// ⚠️ ただし別スレッドから同時に seekToPts 等を呼ぶ場合は通常の排他制御が適用される
engine.setVideoCallback([&](const pbve::VideoFrame& frame) {
    dispatch_async(dispatch_get_main_queue(), ^{
        // UI 更新はメインスレッドで行うのがベストプラクティス
        updateUI(frame);
    });
});
```

**pausePlayback() 中の状態**

```
pausePlayback() 呼び出し後:
  - 映像: 最後のフレームが表示されたまま。VideoCallback は再呼び出しされない
  - 音声: 再生停止。AudioCallback は呼び出されない
  - getPlaybackPositionSeconds(): 一時停止時点の PTS を返す（更新されない）

resumePlayback() 呼び出し後:
  - 一時停止時点から再開
  - VideoCallback / AudioCallback が再び呼び出されるようになる
```

### 再生制御

| メソッド | 説明 |
|---------|------|
| `bool startRealtimePlayback()` | 3スレッド再生開始（open()後に呼ぶこと） |
| `void stopRealtimePlayback()` | 再生停止・スレッド終了 |
| `void pausePlayback()` | 一時停止 |
| `void resumePlayback()` | 一時停止から再開 |
| `bool isPlaying() const` | 再生中か否か |
| `bool isPaused() const` | 一時停止中か否か |
| `void setPlaybackSpeed(double speed)` | 再生速度設定（1.0=等速、0.5=半速、2.0=2倍速） |
| `double getPlaybackPositionSeconds() const` | 現在再生位置（秒）をAudioマスタークロックで返す |
| `PlaybackState getPlaybackState() const` | 現在の再生状態を `PlaybackState` 列挙値で返す |
| `RealtimeStatistics getRealtimeStatistics() const` | リアルタイム再生中のパフォーマンス統計を返す |
| `void resetRealtimeStatistics()` | 統計情報（droppedFrames / totalFrames 等）をリセットする |
| `void setVideoQueueLimit(int maxPackets)` | 映像パケットキュー上限を設定する（デフォルト: 60） |
| `void setAudioQueueLimit(int maxPackets)` | 音声パケットキュー上限を設定する（デフォルト: 60） |

```cpp
engine.open("/path/to/video.mp4");

// コールバック登録（UIスレッドへのpost等が必要）
engine.setVideoCallback([](const pbve::VideoFrame& frame) {
    renderFrame(frame);
});
engine.setAudioCallback([](const pbve::AudioFrame& audio) {
    playAudio(audio);
});

engine.startRealtimePlayback();

// UIからの操作
engine.pausePlayback();
engine.setPlaybackSpeed(0.5);  // スロー再生
engine.resumePlayback();

// 終了時
engine.stopRealtimePlayback();
```

### 再生状態の問い合わせ

```cpp
PlaybackState state = engine.getPlaybackState();
```

| 状態 | 意味 |
|------|------|
| `Idle` | 未開始 / 停止済み（`startRealtimePlayback()` 呼び出し前） |
| `Playing` | 再生中（音声マスタークロック進行中） |
| `Paused` | `pausePlayback()` による一時停止中 |
| `Buffering` | パケットキューが空で映像デコードを待機中（ネットワーク遅延等） |
| `EndOfStream` | ストリーム終端（再生完了）。`stopRealtimePlayback()` を呼ぶまで維持 |
| `Error` | エラー状態 |

**状態遷移:**
```
Idle → Playing（startRealtimePlayback()）
Playing → Paused（pausePlayback()）
Paused  → Playing（resumePlayback()）
Playing → Buffering（自動: キュー空）
Buffering → Playing（自動: キュー充填後）
Playing → EndOfStream（自動: EOS 到達）
任意状態 → Idle（stopRealtimePlayback()）
```

```cpp
// UI スレッドからポーリング（例: 100ms 間隔）
void updatePlayButton() {
    switch (engine.getPlaybackState()) {
        case PlaybackState::Playing:     btn->setIcon(pauseIcon);  break;
        case PlaybackState::Paused:      btn->setIcon(playIcon);   break;
        case PlaybackState::Buffering:   btn->setIcon(bufferIcon); break;
        case PlaybackState::EndOfStream: onPlaybackFinished();     break;
        default: break;
    }
}
```

### RealtimeStatistics（デバッグ・パフォーマンス監視）

```cpp
RealtimeStatistics stats = engine.getRealtimeStatistics();

// フレームドロップ率の計算
double dropRate = (stats.totalFrames > 0)
    ? static_cast<double>(stats.droppedFrames) / (stats.totalFrames + stats.droppedFrames)
    : 0.0;

printf("FPS: %.1f  Dropped: %llu (%.1f%%)  DecodeTime: %.1fms  Latency: %.1fms\n",
    stats.currentFps,
    stats.droppedFrames,
    dropRate * 100.0,
    stats.decodeTimeAvgMs,
    stats.avgLatencyMs);

printf("Queue: V=%d/%d  A=%d/%d\n",
    stats.videoQueueSize, stats.videoQueueLimit,
    stats.audioQueueSize, stats.audioQueueLimit);

// 新しい再生セッション開始時にリセット
engine.resetRealtimeStatistics();
```

| フィールド | 説明 |
|-----------|------|
| `droppedFrames` | A/V 同期維持のためスキップしたフレーム数（映像が音声より遅れた場合） |
| `totalFrames` | `VideoFrameCallback` に渡したフレーム総数 |
| `decodeTimeAvgMs` | 映像デコード処理時間の指数移動平均 [ms]（α=0.1） |
| `avgLatencyMs` | 映像提示タイミングと音声クロックの差の移動平均 [ms] |
| `currentFps` | 直近1秒のフレームレート [fps] |
| `videoQueueSize` / `audioQueueSize` | 現在のパケットキュー蓄積数 |
| `videoQueueLimit` / `audioQueueLimit` | バックプレッシャ設定値（`setVideoQueueLimit()` で変更可） |

### バックプレッシャ制御（フレームキュー上限管理）

リアルタイム再生中に UI コールバックが重い場合、パケットキューが無制限に増加してメモリを消費する。
`setVideoQueueLimit()` / `setAudioQueueLimit()` でキュー上限を制御することで、バックプレッシャをかけることができる。

```cpp
// デフォルト（通常用途）
engine.setVideoQueueLimit(60);  // 約2秒分のバッファ（30fps 時）
engine.setAudioQueueLimit(60);

// UI が重い場合（メモリ節約・早期ドロップ）
engine.setVideoQueueLimit(10);  // バッファを絞る → キューが満杯になると Demuxer が待機
engine.setAudioQueueLimit(20);

// 配信品質監視
auto stats = engine.getRealtimeStatistics();
if (stats.videoQueueSize >= stats.videoQueueLimit * 0.9) {
    // キューが 90% 以上埋まっている → 処理が追いついていない
    logWarning("Video queue near limit, consider reducing quality");
}
```

**バックプレッシャの動作:**
- キューが上限に達すると Demux スレッドが待機（コールバックが軽くなるまでブロック）
- UI/コールバックが処理を終えるとキューに空きが生まれ Demux 再開
- 上限を小さくしすぎると Demux 待機が増え、連続ドロップが発生する場合がある

**推奨設定:**

| 用途 | videoQueueLimit | audioQueueLimit |
|------|----------------|----------------|
| 通常再生（デフォルト） | 60 | 60 |
| 軽量プレビュー | 10〜20 | 20 |
| 高遅延ネットワーク | 120〜240 | 120 |

### 同期精度制御（リアルタイム再生と一体で使用）

リアルタイム再生時の映像・音声同期精度は以下の 2 つの閾値で制御する:

| API | 役割 | デフォルト | 推奨（DAW） | 推奨（動画編集） |
|-----|------|-----------|------------|----------------|
| `setSyncToleranceSeconds(sec)` | 表示許容誤差：この範囲内のずれは正常扱い | 5ms | 5ms | 20ms |
| `setLateFrameDropThreshold(sec)` | 破棄閾値：これ以上遅れたフレームは捨てる | 200ms | 100ms | 300ms |

**2つの閾値の関係:**

```
映像が音声より遅れた場合:
  ずれ < syncTolerance                   → 正常（フレームを表示）
  syncTolerance <= ずれ < dropThreshold  → 遅延表示（次フレームで追いつく）
  ずれ >= dropThreshold                  → フレーム破棄（スキップ）
```

**設定例:**

```cpp
// DAW 統合（高精度モード）
engine.setSyncTolerance(0.005);          // 5ms
engine.setLateFrameDropThreshold(0.100); // 100ms

// 動画編集プレビュー（CPU 節約モード）
engine.setSyncTolerance(0.020);          // 20ms
engine.setLateFrameDropThreshold(0.300); // 300ms

// リアルタイム再生開始
engine.startRealtimePlayback();
```

> 各 API の詳細は「[14.2 同期精度制御](#142-同期精度制御タスク2)」も参照してください。

---

## 19. 非同期音声ピーク解析 API（Round2）

`getAudioPeaks()` のブロッキング問題を解消するノンブロッキング版。バックグラウンドスレッドで解析し、完了をコールバックで通知する。LRUキャッシュ（デフォルト32エントリ）で同一範囲の再解析を回避する。

| メソッド | 説明 |
|---------|------|
| `void getAudioPeaksAsync(double startSec, double endSec, int numBands, AudioPeakCallback cb)` | バックグラウンドで非同期ピーク解析を開始 |
| `void cancelAudioPeakAnalysis()` | 進行中の解析をキャンセル |
| `bool isAudioPeakAnalysisRunning() const` | 解析中か否か |
| `double getAudioPeakAnalysisProgress() const` | 進捗（0.0〜1.0）を返す |
| `std::optional<AudioPeakData> getCachedAudioPeaks(double, double, int) const` | キャッシュからノンブロッキングで取得 |

```cpp
// 波形表示UIの更新（ノンブロッキング）
engine.getAudioPeaksAsync(0.0, 300.0, 1024,
    [&waveformView](const pbve::AudioPeakData& data, bool ok) {
        if (ok) {
            // UIスレッドへpost
            waveformView.update(data);
        }
    });

// プログレスバー更新
if (engine.isAudioPeakAnalysisRunning()) {
    progressBar.setValue(engine.getAudioPeakAnalysisProgress() * 100);
}

// キャッシュヒットチェック（即時取得）
auto cached = engine.getCachedAudioPeaks(0.0, 300.0, 1024);
if (cached.has_value()) {
    waveformView.update(*cached);
}
```

#### 再生パイプラインとの分離

`getAudioPeaksAsync()` は内部で**専用の独立した Demuxer + AudioDecoder インスタンス**を生成する。
これにより、以下が保証される:

- 解析中に `seekToPts()` / `decodeNextFrame()` / `startRealtimePlayback()` を呼んでも解析に影響しない
- 解析中も再生位置（master clock）は変化しない
- 解析スレッドと再生スレッドは完全に独立（mutex の競合なし）

```cpp
// 安全: 解析中でも再生を開始できる
engine.getAudioPeaksAsync(0.0, 60.0, 100, callback);
engine.startRealtimePlayback();  // 解析に影響しない
```

> **同期版 `getAudioPeaks()` との違い**: 同期版はメインデコーダを使用するため、
> 呼び出し後は再生位置が変化する可能性がある。DAW 用途では非同期版を推奨。

#### cancelAudioPeakAnalysis() の動作保証

| 状態 | 動作 |
|------|------|
| 解析中にキャンセル | 解析スレッドが現在処理中のチャンクを完了してから停止 |
| コールバック呼び出し | キャンセル後はコールバックが**呼ばれない** |
| 戻り値 | なし（非同期キャンセル。完全停止を待つ場合は `isAudioPeakAnalysisRunning()` でポーリング） |
| 二重呼び出し | 安全（idempotent）。既に停止中でも副作用なし |
| キャンセル後の状態 | `isAudioPeakAnalysisRunning()` が `false` を返す。進捗は保持されない |

```cpp
engine.cancelAudioPeakAnalysis();
// キャンセル完了を待つ場合（必要な場合のみ）
while (engine.isAudioPeakAnalysisRunning()) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}
// この時点でコールバックが呼ばれないことが保証される
```

#### キャッシュキーの仕様

`getCachedAudioPeaks()` のキャッシュヒット条件:

| パラメータ | 一致条件 |
|-----------|---------|
| `startSec` | 完全一致（浮動小数点の厳密比較）|
| `endSec` | 完全一致 |
| `numBands` | 完全一致 |
| ファイルパス | `open()` で開いているファイルと一致 |

キャッシュは LRU（最近最少使用）方式で最大 32 エントリを保持する。
`close()` または `open()` で別ファイルを開くとキャッシュがクリアされる。

> **注意**: 同じ区間でも `numBands` が異なると別エントリとして扱われる。
> DAW の波形ズームで numBands を変えるケースでは事前に複数解像度をキャッシュすることを推奨。

---

## 20. バックグラウンドエクスポート API（Round2）

`exportRange()` をバックグラウンドスレッドで実行してUIをブロックしないエクスポート機能。進捗と完了をコールバックで通知する。

| メソッド | 説明 |
|---------|------|
| `bool startBackgroundExport(int64_t startPts, int64_t endPts, ExportProfile, progressCb, completeCb)` | バックグラウンドエクスポート開始（既に実行中なら false） |
| `void cancelBackgroundExport()` | キャンセル（completeCbは呼ばれない） |
| `bool isBackgroundExportRunning() const` | エクスポート中か否か |
| `double getBackgroundExportProgress() const` | 進捗（0.0〜1.0） |
| `void waitForBackgroundExport()` | 完了を待つ（ブロッキング） |

```cpp
pbve::ExportProfile profile;
profile.outputPath = "/output/result.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.video.bitrate = 8000000;

engine.startBackgroundExport(0, endPts, profile,
    [&progressBar](double p) {
        progressBar.setValue(p * 100);  // UIスレッドへpost
    },
    [](bool ok, const std::string& err) {
        if (ok) showNotification("書き出し完了");
        else    showError(err);
    });

// UIは引き続き操作可能
// キャンセルボタン
cancelButton.onClick = [&engine]{ engine.cancelBackgroundExport(); };
```

---

## 21. プリフェッチスレッド制御 API（Round2）

バックグラウンドで先行デコードを行ってフレームキャッシュを事前に満たす。スクラブ再生時のデコードレイテンシを最小化する。

| メソッド | 説明 |
|---------|------|
| `void enablePrefetch(bool enable)` | プリフェッチスレッドの有効/無効切り替え |
| `void requestPrefetch(int64_t pts)` | 指定PTS中心のプリフェッチをリクエスト |

```cpp
// プリフェッチ有効化（setPreloadAheadFrames/setPreloadBehindFramesの設定を使用）
engine.setPreloadAheadFrames(8);
engine.setPreloadBehindFrames(3);
engine.enablePrefetch(true);

// スクラブ中にリクエスト（ユーザーが動かすたびに呼ぶ）
engine.requestPrefetch(currentPts);

// 停止時
engine.enablePrefetch(false);
```

---

## 22. 色空間変換 API

映像編集ソフト向けに HDR→SDR トーンマッピングおよび色空間変換を提供する。
OS ネイティブ API (VideoToolbox / Media Foundation) を使用し、FFmpeg には依存しない。

### 22.1 メソッド一覧

| メソッド | 説明 |
|---------|------|
| `void setColorSpaceConversion(ColorSpaceConversion mode, const ToneMappingParams& params = {})` | 色空間変換モードとトーンマッピングパラメータを設定する |
| `ColorSpaceConversion getColorSpaceConversion() const` | 現在の色空間変換モードを返す |
| `bool isSourceHDR() const` | ソース映像が HDR か否かを返す（open() 後に呼ぶこと） |
| `std::pair<ColorPrimaries, TransferCharacteristics> getSourceColorInfo() const` | ソース映像の色空間情報を返す |

### 22.2 ColorSpaceConversion 列挙値

| 値 | 説明 |
|---|---|
| `None` | 変換なし（ソースのまま出力） |
| `Auto` | 自動（ソースが HDR の場合のみトーンマッピングを適用） |
| `HDRtoSDR_Rec709` | HDR(PQ/HLG) → SDR BT.709 トーンマッピング |
| `BT2020_to_BT709` | BT.2020 → BT.709 ガンマ変換（SDR→SDR） |
| `HLG_to_SDR` | HLG (ARIB STD-B67) → SDR 線形変換 |
| `PQ_to_SDR` | PQ (ST 2084/HDR10) → SDR Reinhard トーンマッピング |

### 22.3 ToneMappingParams フィールド

| フィールド | 型 | デフォルト | 説明 |
|---|---|---|---|
| `maxDisplayLuminance` | float | 100.0 | 出力ディスプレイ輝度 (nits)。SDR モニターは通常 100〜300 nits |
| `hdrMaxContentLight` | float | 1000.0 | HDRコンテンツ最大輝度 (nits)。Reinhard トーンマッピングの基準値 |
| `hdrMaxFrameAvgLight` | float | 400.0 | HDRコンテンツ平均輝度 (nits)。将来の高度なマッピングで使用予定 |
| `useSdrBoost` | bool | false | SDR出力のブースト（将来の拡張用フラグ） |

### 22.4 動作仕様

- **適用対象フォーマット**: `PixelFormat::RGBA` のフレームのみソフトウェアトーンマッピングを実施する。
- **YUV系フォーマット** (`NV12`, `P010LE` 等) は色空間情報タグ付与のみで、ピクセルデータの変換は行わない。
- **Auto モード**: `isHDR == true` のソースに対してのみ変換を適用する（SDRソースは変換なし）。
- **アルゴリズム**: Reinhard トーンマッピング + sRGB ガンマ符号化 (IEC 61966-2-1)。
- **設定タイミング**: `open()` の前後どちらでも設定可能。次フレームデコード時から適用される。
- **スレッドセーフ**: `std::recursive_mutex` で保護されている。

### 22.5 コード例

#### HDR ファイルを開いて SDR に変換してエクスポートする

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;
engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
    std::cout << msg << std::endl;
});

// HDR 動画を開く
if (!engine.open("/path/to/hdr_video.mp4")) {
    std::cerr << engine.getLastErrorMessage() << "\n";
    return;
}

// HDR かどうかを確認する
if (engine.isSourceHDR()) {
    auto [primaries, transfer] = engine.getSourceColorInfo();
    std::cout << "HDR ソース検出: primaries=" << (int)primaries
              << " transfer=" << (int)transfer << "\n";
}

// トーンマッピングパラメータを設定する
pbve::ToneMappingParams tmParams;
tmParams.maxDisplayLuminance  = 100.0f;   // SDR モニター基準輝度
tmParams.hdrMaxContentLight   = 1000.0f;  // コンテンツ最大輝度

// HDR→SDR 変換モードを設定する（Auto でも HDR なら自動適用）
engine.setColorSpaceConversion(pbve::ColorSpaceConversion::HDRtoSDR_Rec709, tmParams);

// SDR H.264 としてエクスポートする
pbve::ExportProfile profile;
profile.outputPath = "/path/to/output_sdr.mp4";
profile.video.codec   = pbve::VideoCodec::H264;
profile.video.bitrate = 8000000;  // 8 Mbps
profile.audio.codec   = pbve::AudioCodec::AAC;
profile.audio.bitrate = 192000;

auto info = engine.getStreamInfo();
bool ok = engine.exportRangeSeconds(0.0, info.durationSec, profile,
    [](double p) { std::cout << "進捗: " << (int)(p * 100) << "%\n"; });

if (ok) {
    std::cout << "SDR 変換エクスポート完了: " << profile.outputPath << "\n";
}
engine.close();
```

#### HDR フレームをデコードして RGBA でトーンマッピングを適用する

```cpp
pbve::pbVideoEngine engine;
engine.open("/path/to/hdr_hlg.mp4");

// HLG → SDR 強制変換（Auto だとHDR検出次第で自動）
pbve::ToneMappingParams params;
params.hdrMaxContentLight = 1000.0f;
engine.setColorSpaceConversion(pbve::ColorSpaceConversion::HLG_to_SDR, params);

// デコードループ: 返ってくるRGBAフレームにトーンマッピングが適用済み
while (true) {
    auto frame = engine.decodeNextFrame();
    if (!frame.isValid()) break;

    if (frame.format == pbve::PixelFormat::RGBA) {
        // frame.data[0] はトーンマッピング済みの SDR RGBA データ
        renderToScreen(frame.data[0], frame.width, frame.height);
    }
}

engine.close();
```

#### PQ (HDR10) 専用トーンマッピング

```cpp
// PQ モードを明示する場合
pbve::ToneMappingParams params;
params.maxDisplayLuminance  = 200.0f;   // 高輝度モニター向け
params.hdrMaxContentLight   = 4000.0f;  // Dolby Vision 等の高輝度コンテンツ

engine.setColorSpaceConversion(pbve::ColorSpaceConversion::PQ_to_SDR, params);

// 現在の設定を確認する
auto mode = engine.getColorSpaceConversion();
// mode == pbve::ColorSpaceConversion::PQ_to_SDR

// 変換をオフにする
engine.setColorSpaceConversion(pbve::ColorSpaceConversion::None);
```

---

## 23. マルチトラック音声ミキサー API

映像編集ソフト / DAW 用途のマルチトラック音声ミキシング機能。
複数の音声トラックを各トラックのボリューム・パン・ミュート・ソロ設定を適用しながら
リアルタイムにミックスして返す。

---

### 23.1 型定義

#### `AudioTrackMixSettings` 構造体

```cpp
/// 音声トラックのミックス設定（1トラック分）
struct AudioTrackMixSettings {
    int   trackIndex = 0;     ///< 音声トラックインデックス（0始まり）
    float volume     = 1.0f;  ///< ボリューム倍率 (0.0=無音, 1.0=原音, 2.0=約+6dB)
    float pan        = 0.0f;  ///< パン (-1.0=左端, 0.0=中央, 1.0=右端)
    bool  muted      = false; ///< ミュート（true=このトラックを無音にする）
    bool  solo       = false; ///< ソロ（1つでもtrueがあれば、そのトラックのみ出力）
};
```

| フィールド | 型 | デフォルト | 説明 |
|-----------|-----|-----------|------|
| `trackIndex` | `int` | `0` | 音声トラックインデックス（0始まり、`AudioStreamInfo` の順序に対応） |
| `volume` | `float` | `1.0f` | ボリューム倍率。0.0=無音、1.0=原音量、2.0=約+6dB（内部で他トラックと加算後、マスターボリュームが掛かる） |
| `pan` | `float` | `0.0f` | パン位置。-1.0=完全左、0.0=中央、+1.0=完全右。ステレオ（2ch）時のみ有効。 |
| `muted` | `bool` | `false` | ミュートフラグ。`true` の場合、このトラックの出力は 0 になる。 |
| `solo` | `bool` | `false` | ソロフラグ。1つでも `true` のトラックがある場合、`solo=false` のトラックはスキップされる。 |

#### `MixedAudioCallback` 型

```cpp
/// ミキシング後の AudioFrame を受け取るコールバック型
using MixedAudioCallback = std::function<void(const AudioFrame& mixedFrame)>;
```

ミックス済み AudioFrame を非同期に受け取る場合に使用するコールバック型。
現バージョンでは `mixAudioTracksAtPts()` がブロッキングで値を返すため、
コールバックラッパーとして使用することを想定している。

---

### 23.2 メソッド一覧

| メソッド | 説明 |
|---------|------|
| `void setAudioTrackMixSettings(const AudioTrackMixSettings& settings)` | 指定トラックのミックス設定を行う |
| `AudioTrackMixSettings getAudioTrackMixSettings(int trackIndex) const` | 指定トラックのミックス設定を取得する |
| `void resetAllAudioTrackMixSettings()` | 全トラックの設定をリセットし、マスターボリュームを 1.0 に戻す |
| `AudioFrame mixAudioTracksAtPts(int64_t pts)` | 全音声トラックをミックスした AudioFrame を返す |
| `void setMasterVolume(float vol)` | マスターボリュームを設定する（全トラック合算後に適用） |
| `float getMasterVolume() const` | 現在のマスターボリュームを取得する |

---

### 23.3 `setAudioTrackMixSettings()`

```cpp
void setAudioTrackMixSettings(const AudioTrackMixSettings& settings);
```

- `open()` 後に呼ぶこと
- `settings.trackIndex` で対象トラックを指定する
- 設定は `close()` または `resetAllAudioTrackMixSettings()` を呼ぶまで保持される
- `trackIndex` がファイルに存在しないインデックスの場合、`mixAudioTracksAtPts()` 呼び出し時に無視される

---

### 23.4 `mixAudioTracksAtPts()`

```cpp
AudioFrame mixAudioTracksAtPts(int64_t pts);
```

**出力フォーマット**

| 項目 | 値 |
|-----|-----|
| `format` | `SampleFormat::FLTP`（32bit float 平面形式）固定 |
| `channels` | ファイル第0音声ストリームのチャンネル数 |
| `sampleRate` | ファイル第0音声ストリームのサンプルレート |

**ソロ・ミュートの動作**

| 状態 | 動作 |
|-----|------|
| 全トラックが `solo=false` | 全トラックが出力対象（`muted=true` はスキップ） |
| 1つ以上 `solo=true` | `solo=true` のトラックのみ出力（`solo=false` はスキップ） |
| `muted=true` | ソロ設定に関わらず常にスキップ |

**処理の流れ**

1. ファイルの全音声ストリームを列挙する
2. 各トラックを `seekAudioToPts(pts)` でデコードする
3. `volume` と `pan` のゲインを計算して加算バッファに積み上げる
4. マスターボリュームを乗算し、`-1.0〜+1.0` にクランプする
5. FLTP 形式の `AudioFrame` として返す

---

### 23.5 `setMasterVolume()` / `getMasterVolume()`

```cpp
void setMasterVolume(float vol);
float getMasterVolume() const;
```

- `vol` は内部で `std::clamp(vol, 0.0f, 4.0f)` される（最大 +12dB 相当）
- デフォルトは `1.0f`（原音量）
- `resetAllAudioTrackMixSettings()` を呼ぶと `1.0f` に戻る

---

### 23.6 コード例

#### 基本的なミキシング（2 音声トラック）

```cpp
pbve::pbVideoEngine engine;
engine.open("/path/to/multichannel.mp4");

// トラック 0: 原音量、左寄り
pbve::AudioTrackMixSettings track0;
track0.trackIndex = 0;
track0.volume     = 1.0f;
track0.pan        = -0.3f;  // 少し左
engine.setAudioTrackMixSettings(track0);

// トラック 1: 音量半分、右寄り
pbve::AudioTrackMixSettings track1;
track1.trackIndex = 1;
track1.volume     = 0.5f;
track1.pan        = 0.3f;   // 少し右
engine.setAudioTrackMixSettings(track1);

// マスターボリューム設定（デフォルト 1.0 で変更不要な場合は省略可）
engine.setMasterVolume(1.0f);

// PTS 0 でミックスを取得する
auto mixed = engine.mixAudioTracksAtPts(0);
if (mixed.isValid()) {
    // mixed.format == SampleFormat::FLTP
    // mixed.channels == 2（ステレオの場合）
    // mixed.data[0] → 左チャンネルの float バイト列
    // mixed.data[1] → 右チャンネルの float バイト列
}
```

#### ソロ操作（トラック 1 だけを聴く）

```cpp
// 一時的にトラック 1 をソロにする
pbve::AudioTrackMixSettings soloTrack;
soloTrack.trackIndex = 1;
soloTrack.solo       = true;
engine.setAudioTrackMixSettings(soloTrack);

auto mixed = engine.mixAudioTracksAtPts(pts);
// → トラック 1 の音声のみが出力される

// ソロ解除
soloTrack.solo = false;
engine.setAudioTrackMixSettings(soloTrack);
```

#### ミュート操作（トラック 2 を無音にする）

```cpp
pbve::AudioTrackMixSettings muteTrack;
muteTrack.trackIndex = 2;
muteTrack.muted      = true;
engine.setAudioTrackMixSettings(muteTrack);

auto mixed = engine.mixAudioTracksAtPts(pts);
// → トラック 2 は加算されない

// ミュート解除
muteTrack.muted = false;
engine.setAudioTrackMixSettings(muteTrack);
```

#### 全設定をリセットする

```cpp
// 全トラックのミックス設定をデフォルト値に戻す（マスターボリュームも 1.0 に戻る）
engine.resetAllAudioTrackMixSettings();
```

#### `MixedAudioCallback` を使ったコールバックラッパー例

```cpp
// MixedAudioCallback 型は std::function<void(const AudioFrame&)>
pbve::MixedAudioCallback cb = [](const pbve::AudioFrame& frame) {
    // frame.format == SampleFormat::FLTP
    // 音声出力デバイスに送るなど...
    const float* leftCh  = reinterpret_cast<const float*>(frame.data[0].data());
    const float* rightCh = reinterpret_cast<const float*>(frame.data[1].data());
    (void)leftCh;
    (void)rightCh;
};

// 再生ループ内で使用する例
auto info = engine.getStreamInfo();
if (!info.audioStreams.empty()) {
    const auto& as = info.audioStreams[0];
    const double duration = as.durationSec;
    const double stepSec  = 0.1;  // 100ms 刻みで処理
    const auto&  tb       = as.timeBase;
    for (double t = 0.0; t < duration; t += stepSec) {
        auto frame = engine.mixAudioTracksAtPts(pbve::secondsToPts(t, tb));
        if (frame.isValid()) {
            cb(frame);
        }
    }
}
```

---

## 24. 10bit パイプライン API

macOS VideoToolbox および Windows Media Foundation が出力する 10bit HW デコードフレーム（`P010LE`）を透過的に処理するための API と内部パイプラインの仕様。

---

### 24.1 概要

| 項目 | 内容 |
|-----|------|
| 対象ピクセルフォーマット | `PixelFormat::P010LE`（HW 10bit デコード出力）、`PixelFormat::YUV420P10LE`（SW 10bit） |
| 追加PixelFormat | `PixelFormat::BGRA64`（16bit BGRA、各チャンネル 16bit little-endian） |
| macOS バックエンド | VideoToolbox HW デコード → `kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange` (P010) |
| Windows バックエンド | Media Foundation MFT HW デコード → `MFVideoFormat_P010` |

---

### 24.2 getSourcePixelFormat / isSource10bit

```cpp
/// ソース映像のピクセルフォーマットを返す。open() 前は PixelFormat::None
PixelFormat getSourcePixelFormat() const;

/// ソース映像が 10bit かどうかを返す（P010LE / YUV420P10LE 等が対象）
bool isSource10bit() const;
```

**使用例:**

```cpp
pbve::pbVideoEngine engine;
engine.open("/path/to/hdr10bit.mp4");

// 10bit 素材かどうかを確認する
if (engine.isSource10bit()) {
    auto fmt = engine.getSourcePixelFormat();
    // fmt == pbve::PixelFormat::P010LE の場合が多い（HW デコード時）
    std::cout << "10bit ソース検出: format=" << (int)fmt << "\n";
}

// P010LE フレームを直接デコードする（合成・サムネイルは自動変換）
while (true) {
    auto frame = engine.decodeNextFrame();
    if (!frame.isValid()) break;

    if (frame.format == pbve::PixelFormat::P010LE) {
        // P010LE フレーム: Yプレーン = data[0]（uint16_t 上位10bit利用）
        //                  UVプレーン = data[1]（インターリーブ uint16_t）
        // CompositorEngine::p010LeToRgba() で RGBA 変換可能
    }
}
```

---

### 24.3 P010LE フォーマット仕様

| 項目 | 内容 |
|-----|------|
| Yプレーン（data[0]） | `uint16_t` 配列、上位 10bit が輝度値（下位 6bit はパディング） |
| UVプレーン（data[1]） | `uint16_t` インターリーブ（U,V,U,V…）、上位 10bit 利用 |
| linesize[0] | Yプレーンの 1行バイト数（`width * 2` 以上） |
| linesize[1] | UVプレーンの 1行バイト数（`width * 2` 以上） |
| スケーリング係数 | 10bit 値を正規化するには `value / 1023.0` （または `>> 6` で 10bit 取り出し）|

**P010LE の内部表現（`data[0]`）の例:**

```
// P010LE Yプレーンの 1ピクセルを読む
const uint16_t* yPlane = reinterpret_cast<const uint16_t*>(frame.data[0]);
uint16_t raw = yPlane[x + y * (frame.linesize[0] / 2)];
uint16_t y10bit = raw >> 6;   // 上位 10bit を取り出す（0〜1023）
float    yNorm  = y10bit / 1023.0f;  // 0.0〜1.0 に正規化
```

---

### 24.4 CompositorEngine::p010LeToRgba()

`CompositorEngine` クラスが内部で使用する P010LE → RGBA 変換関数。

```
変換仕様:
- 色空間: BT.709 Limited Range (Studio Swing)
- Y範囲:  64〜940 (10bit)
- UV範囲: 64〜960 (10bit)
- 出力:   RGBA 8bit (各チャンネル 0〜255)
- 精度:   1024倍精度整数演算（浮動小数点演算なし、パフォーマンス最適化）
```

**BT.709 Limited Range 変換係数（1024倍整数）:**

| 係数 | 値 | 説明 |
|-----|-----|------|
| Ry | 1192 | Y → R の係数 (= 1.164 × 1024) |
| Gy | 1192 | Y → G の係数 |
| By | 1192 | Y → B の係数 |
| Rv | 1634 | V（Cr）→ R の係数 (= 1.596 × 1024) |
| Gv | 833  | V（Cr）→ G の係数（負: -0.813 × 1024） |
| Gu | 400  | U（Cb）→ G の係数（負: -0.391 × 1024） |
| Bu | 2066 | U（Cb）→ B の係数 (= 2.018 × 1024) |

---

### 24.5 FilterGraph での 10bit 扱い

FilterGraph はピクセル変換を行わない設計のため、P010LE フレームはパススルーされます。

| 操作 | P010LE の扱い |
|-----|--------------|
| CFR 変換 | PTS のみ変換、ピクセルデータはパススルー |
| スロー再生 | PTS スケーリングのみ、ピクセルデータはパススルー |
| テロップオーバーレイ | RGBA 変換後にオーバーレイを適用（内部で自動変換） |

---

### 24.6 コード例: 10bit フレームの取得と変換

```cpp
pbve::pbVideoEngine engine;
engine.open("/path/to/hevc_10bit.mp4");

auto info = engine.getStreamInfo();
const auto& vs = info.videoStreams[0];

// ソースのピクセルフォーマットを確認する
if (engine.isSource10bit()) {
    std::cout << "10bit ソース: "
              << (engine.getSourcePixelFormat() == pbve::PixelFormat::P010LE
                  ? "P010LE" : "YUV420P10LE")
              << "\n";
}

// サムネイル生成: P010LE でも自動的に RGBA 変換される
auto thumb = engine.generateThumbnailAtSeconds(5.0, 320, 180);
if (thumb.isValid()) {
    // thumb.rgbaData は RGBA 8bit（P010LE を BT.709 で変換済み）
    std::cout << "サムネイル取得成功: " << thumb.width << "x" << thumb.height << "\n";
}

// 10bit + HDR 組み合わせの場合: 色空間変換を併用する
if (engine.isSource10bit() && engine.isSourceHDR()) {
    pbve::ToneMappingParams params;
    params.hdrMaxContentLight = 1000.0f;
    engine.setColorSpaceConversion(pbve::ColorSpaceConversion::HDRtoSDR_Rec709, params);
    // 以降 decodeNextFrame() が返す RGBA フレームはトーンマッピング済み
}
```

---

## 25. GPUコンポジタ API

> v1.0 実装済み（macOS Metal）。`enableGpuCompositor()` を呼び出すことで Metal コンポジタが有効化される。Windows D3D11 コンポジタは将来予定。

### 25.1 CompositorTier 列挙型

| 値 | 説明 |
|---|---|
| `CpuFallback` | CPUコンポジタ（全環境対応・フォールバック） |
| `GpuMetal` | Metalコンポジタ（macOS 10.14+ / Apple Silicon）— v1.0 実装済み |
| `GpuD3D11` | D3D11コンポジタ（Windows 10+）— 将来予定 |

### 25.2 API 一覧

| メソッド | 説明 |
|----------|------|
| `CompositorTier getActiveCompositorTier() const` | 現在使用中のTierを返す |
| `bool enableGpuCompositor()` | GPUコンポジタ有効化を試みる（失敗時はCPUフォールバック） |

### 25.3 パフォーマンス実績（macOS Metal）

| 解像度 | トラック数 | CPU | GPU（Metal） |
|--------|------------|-----|--------------|
| 1080p | 2 | ✅ 60fps | ✅ 120fps+ |
| 4K | 2 | ⚠ 24fps | ✅ 60fps |
| 4K | 4+ | ❌ コマ落ち | ✅ 60fps |

---

## 26. プレビュー品質・高負荷対策 API

高負荷（4K多トラック等）時に品質を落としてプレビューを維持するための API。
`exportRange()` / `exportTimeline()` には影響しない（エクスポートは常にフル解像度）。

### 26.1 PreviewQuality 列挙型

| 値 | 解像度スケール | 用途 |
|----|--------------|------|
| `Full` | 1.0（フル解像度） | デフォルト。通常再生 |
| `Half` | 0.5（縦横各 1/2） | 1080p→HD など |
| `Quarter` | 0.25（縦横各 1/4） | 4K→1080p 相当 |
| `Thumbnail` | 0.125（縦横各 1/8） | スクラブ時の高速プレビュー |

### 26.2 API 一覧

| メソッド | 説明 |
|----------|------|
| `void setPreviewQuality(PreviewQuality)` | プレビュー品質を設定 |
| `PreviewQuality getPreviewQuality() const` | 現在の品質を返す |
| `void setPreviewScale(float scale)` | スケールを数値で設定（0.125〜1.0） |
| `float getPreviewScale() const` | 現在のスケールを返す |
| `void setCompositorFrameInterval(int n)` | 合成間引き（1=毎フレーム, 2=2f に 1 回） |
| `int getCompositorFrameInterval() const` | 現在の間引き間隔を返す |

### 26.3 使用例

```cpp
// 4K素材を Quarter で再生（CPU負荷を約 1/16 に削減）
engine.setPreviewQuality(pbve::PreviewQuality::Quarter);
engine.startRealtimePlayback();

// スクラブ時は Thumbnail モードで高速化
engine.setPreviewQuality(pbve::PreviewQuality::Thumbnail);

// 合成を 2 フレームに 1 回に間引く（CPU コンポジタ用）
engine.setCompositorFrameInterval(2);

// エクスポート前に必ずフル解像度に戻す（自動では戻らない）
engine.setPreviewQuality(pbve::PreviewQuality::Full);
engine.exportRange(startPts, endPts, profile);

// 数値指定も可能（PreviewQuality 列挙値と双方向同期される）
engine.setPreviewScale(0.75f);   // 75% スケール（Quarter と Half の中間）
float scale = engine.getPreviewScale();  // 0.75
```

### 26.4 動作仕様

- 対象フォーマット: `PixelFormat::RGBA` のみ（デコーダが直接 RGBA を返す場合）
- リサイズアルゴリズム: 最近傍サンプリング（低レイテンシ優先）
- `NV12` / `P010LE` など YUV 系フォーマットはリサイズをスキップ（フル解像度のまま返る）
- エクスポート系メソッド（`exportRange()` / `exportTimeline()`）は `previewScale` を参照しない

### 26.5 パフォーマンス目安

| 解像度 | モード | CPU コンポジタ fps 目安 |
|--------|--------|----------------------|
| 4K | Full | 5〜10 fps（マルチトラック時） |
| 4K | Half | 15〜25 fps（面積 1/4 に削減） |
| 4K | Quarter | 30〜60 fps（1080p 相当の処理量） |
| 4K | Thumbnail | 120 fps+（スクラブ用途） |
