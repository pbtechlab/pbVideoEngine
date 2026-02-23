# pbVideoEngine 設計書

> バージョン: 3.0
> 最終更新: 2026-02-23

---

## 目次

1. [概要設計](#1-概要設計)
2. [アーキテクチャ概観](#2-アーキテクチャ概観)
3. [コンポーネント詳細設計](#3-コンポーネント詳細設計)
4. [OS別バックエンド実装](#4-os別バックエンド実装)
5. [タイムライン設計 (PTSベース)](#5-タイムライン設計-ptsベース)
6. [フレーム番号・タイムコード設計](#6-フレーム番号タイムコード設計)
7. [音声マスタークロック設計](#7-音声マスタークロック設計)
8. [HWアクセラレーション設計](#8-hwアクセラレーション設計)
9. [スレッドセーフ設計](#9-スレッドセーフ設計)
10. [エクスポートパイプライン設計](#10-エクスポートパイプライン設計)
11. [音声波形ピーク設計 (DAW向け)](#11-音声波形ピーク設計-daw向け)
12. [エラーハンドリング設計](#12-エラーハンドリング設計)
13. [プラットフォーム別注意事項](#13-プラットフォーム別注意事項)
14. [フェーズ1 DAW特化型設計](#14-フェーズ1-daw特化型設計)
15. [ビルドシステム設計](#15-ビルドシステム設計)
16. [正確シーク設計（seekToPtsAccurate / seekToSecondsAccurate）](#16-正確シーク設計seektoptsaccurate--seektosecondsaccurate)
17. [色空間変換パイプライン設計](#17-色空間変換パイプライン設計)
18. [10bit パイプライン設計](#18-10bit-パイプライン設計)
19. [マルチトラックミキサー設計](#19-マルチトラックミキサー設計)

---

## 1. 概要設計

### 目的

`pbVideoEngine` は Windows 10+ / macOS Apple Silicon M1+ 両対応のクロスプラットフォームな動画・音声エンコード/デコード/編集エンジンライブラリです。

**設計上の絶対条件:**
- **FFmpeg ゼロ依存**: OS ネイティブ API のみ使用（追加バイナリ配布義務なし）
- **商用利用安全**: LGPL・GPL の依存一切なし
- **HW 優先**: macOS = VideoToolbox / Windows = Media Foundation MFT
- **PTS ベース**: フレーム番号管理禁止、全タイムライン操作を PTS + time_base で統一
- **Audio マスタークロック**: 動画表示は音声 PTS に追従
- **DAW/プロ品質**: タイムコード・フレーム番号・音声ピーク・スレッドセーフを完備

### バックエンド構成

| Policy | macOS | Windows | 備考 |
|---|---|---|---|
| `NativeOnly` (デフォルト・推奨) | VideoToolbox + AVFoundation + AudioToolbox | Media Foundation MFT + IMFSinkWriter | FFmpeg 非リンク |
| `Auto` | Native 優先 | Native 優先 | 現バージョンは NativeOnly と同等 |
| `FfmpegOnly` | 予約 | 予約 | 現バージョンでは使用不可 |

---

## 2. アーキテクチャ概観

```
┌────────────────────────────────────────────────────────────────────┐
│                    pbVideoEngine (Public API)                       │
│                                                                    │
│  open / close / seekToPts / seekToTimecode / decodeNextFrame       │
│  decodeFrameAt / getTotalFrameCount / getAudioPeaks                │
│  exportRange / generateThumbnail / getMetadata                     │
│  setActiveAudioStreamIndex / setBackendPolicy                      │
└──────────────────────────────┬─────────────────────────────────────┘
                               │ PImpl パターン (ABI 安定)
                               ▼
┌────────────────────────────────────────────────────────────────────┐
│                          Impl (内部実装)                            │
│  ┌────────────────┐   ┌───────────────────┐  ┌──────────────────┐ │
│  │  Demuxer       │   │  HwAccelManager   │  │ TimelineController│ │
│  │  macOS: AVAsset│   │  macOS: VT        │  │ PTSマスタークロック│ │
│  │  Win: IMFReader│   │  Win:  MF MFT     │  │ シーク解決        │ │
│  └──────┬─────────┘   └───────────────────┘  └──────────────────┘ │
│         │ RawPacket                                                 │
│  ┌──────▼───────────┐  ┌──────────────────────────────────────┐   │
│  │  VideoDecoder    │  │  AudioDecoder                        │   │
│  │  macOS: VT HW    │  │  macOS: AudioToolbox                 │   │
│  │  Win:  MF HW     │  │  Win:  Media Foundation / PCM PT    │   │
│  └──────┬───────────┘  └──────────────┬───────────────────────┘   │
│         │ VideoFrame                  │ AudioFrame                  │
│  ┌──────▼───────────┐  ┌──────────────▼───────────────────────┐   │
│  │  FilterGraph     │  │  AudioProcessor                      │   │
│  │  (CFR/スロー/TC) │  │  (MasterClock / フォーマット変換)    │   │
│  └──────┬───────────┘  └──────────────────────────────────────┘   │
│         │                                                           │
│  ┌──────▼───────────┐  ┌──────────────────────────────────────┐   │
│  │  FrameCache      │  │  VideoEncoder / AudioEncoder / Muxer │   │
│  │  LRU PTS キャッシュ│  │  macOS: VT + AVAssetWriter          │   │
│  └──────────────────┘  │  Win:  MF MFT + IMFSinkWriter        │   │
│                        └──────────────────────────────────────┘   │
└────────────────────────────────────────────────────────────────────┘
```

### データフロー

```
[ファイル]
    │
    ▼ open()
[Demuxer] ──────── getStreamInfo() ──▶ StreamInfo
    │
    │ readNextPacket()
    ▼
[RawPacket]
    │
    ├─── streamIndex == videoIdx ──▶ [VideoDecoder] ──▶ VideoFrame
    │                                    │
    │                               (HW失敗時)
    │                                    ▼
    │                               [SW Decoder]
    │
    └─── streamIndex == audioIdx ──▶ [AudioDecoder] ──▶ AudioFrame
                                          │
                                          ▼
                                   [AudioProcessor]
                                   (MasterClock更新)
```

---

## 3. コンポーネント詳細設計

### 3.1 Demuxer

コンテナファイルを解析してストリームを分離するコンポーネントです。

| OS | バックエンド | 備考 |
|---|---|---|
| macOS | `AVAsset` (AVFoundation) | `.mm` ファイル（Objective-C++） |
| Windows | `IMFSourceReader` (Media Foundation) | `.cpp` ファイル |

**設計方針:**
- `StreamInfo` に全ストリーム情報をキャッシュ（動画・音声のコーデック・フォーマット・タイムベース等）
- HNS（100ナノ秒単位）← → PTS 変換は内部で透過的に処理
- `seekToPts()` はキーフレームに自動スナップ

**Windows 特有の時間単位変換:**
```
HNS (100ns) ←→ PTS 変換
hnsToPts(hns, tb) = (hns / 10000000.0) * tb.den / tb.num
ptsToHns(pts, tb) = pts * tb.num / tb.den * 10000000.0
```

### 3.2 NativeCodecProvider (抽象化層)

OS ネイティブのコーデックプロバイダを統一インターフェースで扱う抽象化層です。

```
NativeCodecProvider (abstract)
├── VideoToolboxProvider (macOS)
│   ├── VTDecompressionSession (HW decode)
│   ├── VTCompressionSession (HW encode)
│   └── ProRes Proxy/LT/422/HQ/4444 対応
└── MediaFoundationProvider (Windows)
    ├── MFT (Media Foundation Transform) - HW decode/encode
    ├── WinPCMAudioDecoderProvider (PCM パススルー)
    └── WinPCMAudioEncoderProvider (PCM パススルー)
```

### 3.3 VideoDecoder / AudioDecoder

デコーダの HW/SW 選択ロジック:

```
init(streamInfo, hwAccelMgr, priority)
  │
  ├─ priority リストを順番に試行
  │    例: [VideoToolbox] → 成功 → HW デコード
  │
  └─ 全て失敗 (allowHwFallback=true) → SW フォールバック
       macOS: native SW decoder
       Windows: MFT SW mode
```

### 3.4 HwAccelManager

プラットフォーム別の HW アクセラレーション管理:

| プラットフォーム | 優先順位 |
|---|---|
| macOS | VideoToolbox → SW |
| Windows | Media Foundation (HW) → Media Foundation (SW) |

### 3.5 FrameCache

PTSキーのLRUキャッシュ。スレッドセーフ設計（内部 `std::mutex` 使用）。

- デフォルト 30 フレーム
- `evictBefore(pts)` でシーク後の古いフレームをパージ
- `getHitRate()` でキャッシュ効率監視可能

### 3.6 TimelineController

PTS ベースタイムライン管理:

- マスタークロック: 音声 PTS をリアルタイムで更新
- `isVideoFrameOnTime()`: 映像と音声の同期判定（±5ms 閾値、DAW推奨値）
- `EditRange`: in/out 点管理（エクスポート範囲指定）
- `estimateNextPts()`: VFR 素材でのフレーム長推定

### 3.7 FilterGraph

OS ネイティブによるビデオフィルタ処理:

- CFR 変換（VFR → CFR）
- スロー再生 PTS スケーリング
- テロップオーバーレイ（drawtext 相当の簡易実装）

---

## 4. OS別バックエンド実装

### 4.1 macOS バックエンド

| 機能 | フレームワーク / API |
|---|---|
| コンテナ解析 | `AVAsset` / `AVAssetTrack` (AVFoundation) |
| H.264/HEVC デコード | `VTDecompressionSession` (VideoToolbox) HW |
| H.264/HEVC エンコード | `VTCompressionSession` (VideoToolbox) HW |
| ProRes デコード | `VTDecompressionSession` + `kCMVideoCodecType_AppleProRes*` |
| ProRes エンコード | `VTCompressionSession` + プロファイル選択 |
| AAC デコード | `AudioToolbox` (AudioConverterRef) |
| AAC エンコード | `AudioToolbox` |
| PCM 処理 | パススルー（変換不要） |
| Mux / コンテナ書き出し | `AVAssetWriter` |
| リサイズ | vImage (Accelerate.framework) |

#### ProRes プロファイルと CMVideoCodecType 対応表

| ProResProfile | CMVideoCodecType |
|---|---|
| Proxy | `kCMVideoCodecType_AppleProRes422Proxy` |
| LT | `kCMVideoCodecType_AppleProRes422LT` |
| Standard | `kCMVideoCodecType_AppleProRes422` |
| HQ | `kCMVideoCodecType_AppleProRes422HQ` |
| 4444 / XQ | `kCMVideoCodecType_AppleProRes4444` |

### 4.2 Windows バックエンド

| 機能 | API |
|---|---|
| コンテナ解析 | `IMFSourceReader` (Media Foundation) |
| H.264/HEVC デコード | Media Foundation MFT (HW) |
| H.264/HEVC エンコード | Media Foundation MFT (HW) |
| AAC デコード/エンコード | Media Foundation MFT |
| PCM デコード/エンコード | パススルー（WinPCMAudioDecoderProvider / WinPCMAudioEncoderProvider） |
| Mux / コンテナ書き出し | `IMFSinkWriter` |
| リサイズ | 純 C++ バイリニア補間 (WinUtils.cpp) |

#### Windows 時間単位

Media Foundation は 100ナノ秒（HNS）単位を使用します。

```cpp
// PTS → HNS 変換（Demuxer.cpp 内部）
LONGLONG ptsToHns(int64_t pts, const TimeBase& tb) {
    // pts * (tb.num / tb.den) * 10000000
}
// HNS → PTS 変換
int64_t hnsToPts(LONGLONG hns, const TimeBase& tb) {
    // (hns / 10000000.0) * tb.den / tb.num
}
```

---

## 5. タイムライン設計 (PTSベース)

### 設計原則

> **フレーム番号管理禁止** — 全タイムライン操作は PTS + time_base で行う

PTS (Presentation Time Stamp) は `TimeBase` で定義された時間単位の整数値です。

```
PTS（秒への変換）= pts * timeBase.num / timeBase.den
```

例:
- `timeBase = {1, 90000}`, `pts = 90000` → **1.0 秒**
- `timeBase = {1, 10000000}`, `pts = 10000000` → **1.0 秒** (Windows HNS)

### API 設計原則

#### PTS/秒 二重提供の方針
pbVideoEngine では同じ操作に対して PTS 版と秒版の両方を提供している:

| PTS 版 | 秒版 | 方針 |
|--------|------|------|
| `seekToPts(pts)` | `seekToSeconds(sec)` | 秒版は内部で PTS 変換 |
| `seekToPtsAccurate(pts)` | `seekToSecondsAccurate(sec)` | 秒版は内部で PTS 変換 |
| `exportRange(startPts, endPts, ...)` | `exportRangeSeconds(startSec, endSec, ...)` | 秒版は内部で PTS 変換 |

**設計上の意図:**
- プロ用途（NLE、DAW 連携）では PTS が基本単位 → PTS 版を主 API
- 秒版は UI 実装者への利便性ラッパー
- フレーム番号 API (`decodeFrameAt`, `getTotalFrameCount`) は CFR 素材向けユーティリティ

**将来の方向:**
- PTS 版 API を正規 API、秒版・フレーム番号版はラッパーとして明確化
- VFR 素材では秒版の精度に限界があることを API ドキュメントで明示

### シーク設計

```
seekToPts(targetPts)
    │
    ├─ SeekPlanner::planVideoSeek(targetPts, keyframePts, frameDuration)
    │    ├─ demuxSeekPts: Demuxer に渡すシーク PTS（キーフレーム境界）
    │    └─ decodeTargetPts: 目的 PTS（GOP内ならキーフレームから順デコード）
    │
    ├─ Demuxer::seekToPts(videoIdx, demuxSeekPts)
    │    macOS: AVAsset setCurrentTime
    │    Windows: IMFSourceReader SetCurrentPosition (HNS)
    │
    ├─ VideoDecoder::flush() / AudioDecoder::flush()
    ├─ FrameCache::evictBefore(pts)
    └─ TimelineController::onSeek(pts)  (マスタークロックリセット)
```

### GOP 跨ぎシーク

GOP（Group of Pictures）を跨ぐシークは以下の手順で処理されます:

```
目的 PTS: P フレーム（GOP 中間）
    │
    ▼ SeekPlanner で前方キーフレームを特定
    │
    ▼ Demuxer::seekToPts(keyframePts)
    │
    ▼ I フレームからデコードを開始
    │
    ▼ frame.pts >= targetPts になるまでデコードを進める
    │
    ▼ 目的フレームを返す
```

---

## 6. フレーム番号・タイムコード設計

### 6.1 フレーム番号 API（CFR 素材向けユーティリティ）

フレーム番号は PTS から計算されるユーティリティです。内部的には PTS で管理し、ユーザーに対してフレーム番号のインターフェースを提供します。

**VFR 素材では精度が保証されない**点に注意してください。

```
frameNumberToPts(frameNumber, timeBase, fps):
    sec = frameNumber * (fps.den / fps.num)
    return secondsToPts(sec, timeBase)

ptsToFrameNumber(pts, timeBase, fps):
    sec = ptsToSeconds(pts, timeBase)
    return (int64_t)(sec * fps.num / fps.den + 0.5)

getTotalFrameCount():
    return ptsToFrameNumber(durationPts, timeBase, frameRate)
```

### 6.2 SMPTE タイムコード設計

SMPTE タイムコード形式: `HH:MM:SS:FF`（ドロップフレーム時は `HH:MM:SS;FF`）

#### ドロップフレーム (29.97fps = 30000/1001)

29.97fps は整数フレームレートではないため、実際の時刻とフレーム番号がずれていきます。
ドロップフレーム方式では、一部のフレーム番号をスキップして補正します。

- 毎分: フレーム 0, 1 をスキップ（ドロップ）
- 10 分ごとにはスキップしない
- これにより実時間と概ね一致するタイムコードになる

#### ptsToTimecode アルゴリズム

```
1. PTS → 秒 に変換
2. fps から総フレーム数 d を計算
3. ドロップフレームの場合: ドロップ補正を加算
4. frames = totalFrames % nominalFps
5. seconds = (totalFrames / nominalFps) % 60
6. minutes = ...
7. hours = ...
```

---

## 7. 音声マスタークロック設計

### 原則

> **Audio が Master Clock** — 動画表示タイミングは常に音声 PTS に追従する

これにより映像と音声のリップシンクを保証します。

### 同期判定

```cpp
// TimelineController::isVideoFrameOnTime()
double videoPtsSec = ptsToSeconds(videoPts, videoTimeBase);
double diff = videoPtsSec - masterClockSec;
return std::abs(diff) <= 0.005;  // 5ms 以内なら同期とみなす（DAW推奨値）
```

**表示判定:**
- `diff > syncTolerance_`: 映像が先行 → 待機（再生ループで再試行）
- `diff < -lateFrameDropThreshold_`: 映像が遅延 → スキップ（デフォルト: 200ms）
- `|diff| <= syncTolerance_`: 同期範囲 → 表示（デフォルト: 5ms）

### シーク後の同期復帰

```
seekToPts(pts)
    → TimelineController::onSeek(pts)
    → masterClockSec = ptsToSeconds(pts, videoTimeBase)
    → 音声デコーダもフラッシュ・シーク
```

---

## 8. HWアクセラレーション設計

### フォールバック戦略

```
VideoDecoder::init(streamInfo, hwAccelMgr, priority)
    │
    for each hwType in priority:
    │
    ├─ hwAccelMgr->initHwDevice(hwType) が成功 →
    │    NativeCodecProvider::createVideoDecoder(codec, hwType) を試行
    │    ├─ 成功: HW デコード確定
    │    └─ 失敗: 次の hwType へ
    │
    └─ 全て失敗 かつ allowHwFallback=true →
         SW デコード（NativeCodecProvider SW mode）
```

### macOS: VideoToolbox

```objc
// VTDecompressionSession 生成（HW decode）
NSDictionary* spec = @{
    (NSString*)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder: @YES
};
VTDecompressionSessionCreate(
    kCFAllocatorDefault,
    formatDescription,
    (__bridge CFDictionaryRef)spec,
    NULL,
    &callbacks,
    &session
);
```

### Windows: Media Foundation MFT

HW デコードは `CLSID_CMSH264DecoderMFT` / `CLSID_CMSH265DecoderMFT` を使用。
`IMFTransform::ProcessInput` → `ProcessOutput` でデコード処理。

---

## 9. スレッドセーフ設計

### recursive_mutex の採用

`pbVideoEngine` クラスの公開メソッドは全て `std::recursive_mutex` で保護されています。
`std::mutex` ではなく `std::recursive_mutex` を採用した理由:

1. `open()` 内で `close()` を再帰呼び出しするため
2. `seekToPts()` が内部で `decodeNextFrame()` を呼び出すため
3. `getAudioPeaks()` が内部で `seekAudioToPts()` / `decodeNextAudio()` を呼び出すため

```cpp
// Impl 構造体
mutable std::recursive_mutex mutex;

// 全公開メソッドの先頭
std::lock_guard<std::recursive_mutex> lock(m_impl->mutex);
```

### ロック範囲

| メソッド | ロック | 理由 |
|---|---|---|
| `open()` | ○ | `close()` を内部再帰呼び出し |
| `close()` | ○ | リソース解放の競合防止 |
| `decodeNextFrame()` | ○ | Demuxer/Decoder の排他制御 |
| `seekToPts()` | ○ | `decodeNextFrame()` を内部呼び出し |
| `decodeNextAudio()` | ○ | Demuxer/Decoder の排他制御 |
| `seekAudioToPts()` | ○ | `decodeNextAudio()` を内部呼び出し |
| `getStreamInfo()` | ○ | Demuxer アクセスの排他制御 |
| `getAudioPeaks()` | ○ | シーク・デコードループを含む |
| `exportRange()` | ○ (内部経由) | `seekToPts()` 経由でロック |

### コールバックスレッドの契約

**コールバックが呼ばれるタイミングとスレッド**:
- `VideoCallback`: `VideoThread` から呼ばれる。メインスレッドではない
- `AudioCallback`: `AudioThread` から呼ばれる。メインスレッドではない
- 再生停止後（`stopRealtimePlayback()` 完了後）はコールバックが呼ばれないことを保証する

**デッドロック防止設計（v1.1 以降）**:
- `PlaybackController::VideoThread` / `AudioThread` は mutex を**保持しない**状態でコールバックを呼ぶ
- そのためコールバック内で `pbVideoEngine` の任意のメソッドを安全に呼び出せる
- `LogCallback` も v1.1 以降は `pbve::mutex` 非保持で呼ばれる（後述）

### コールバック設計の改善 (v1.1)

#### 問題点（v1.0）
初期設計では `exportTimeline()` が `std::lock_guard<std::recursive_mutex>` を保持したまま `exportRange()` を呼び、その中で `progressCb` が実行されていた。

この設計の問題:
- ユーザーの progressCb が別スレッドを起動して API を呼ぶとデッドロック
- `recursive_mutex` により同一スレッドの再入は許容されるが、別スレッドからのアクセスが全てブロックされる

#### 修正（v1.1）
`exportTimeline()` のパターンを以下に変更:

```cpp
// 旧: mutex 保持中に progressCb を呼ぶ
bool exportTimeline(...) {
    std::lock_guard lock(mutex);
    ...
    return exportRange(..., progressCb); // progressCb が mutex 内で呼ばれる
}

// 新: params 計算のみ mutex 内、コールバック呼び出しは mutex 外
bool exportTimeline(...) {
    int64_t startPts, endPts;
    {
        std::lock_guard lock(mutex);
        // 範囲計算のみ
    } // mutex 解放
    return exportRange(..., progressCb); // progressCb は mutex 外
}
```

#### LogCallback の分離（v1.1 実装済み）

v1.0 では `log()` が `pbve::mutex` 保持中に直接 `logCallback` を呼んでいたため、
コールバック内での API 呼び出しに制限があった。

v1.1 で `logMutex` を導入し、以下のパターンに変更した:
1. `log()` は `logMutex` のみ取得してキューに積む（`pbve::mutex` を解放しない）
2. `PbveGuard` RAII が `pbve::mutex` 解放後に `flushLogs()` を呼ぶ
3. `flushLogs()` は `logMutex` のみ取得してコールバックを呼ぶ（`pbve::mutex` 非保持）

これにより `LogCallback` は `pbve::mutex` を保持しない状態で呼ばれることが保証された。

#### 他のコールバックの保証
- `VideoFrameCallback` / `AudioFrameCallback`: PlaybackController スレッド内、pbVideoEngine の mutex 非保持 ✅
- `ProgressCallback` (exportRange): mutex 非保持 ✅
- `BgExportProgressCallback` / `BgExportCompleteCallback`: BackgroundExporter スレッド内、mutex 非保持 ✅

---

### PlaybackState 状態管理

`PlaybackController` は以下の atomic フラグから `PlaybackState` を導出する:

| 条件 | PlaybackState |
|------|--------------|
| `!running` かつ `!eosReached` | `Idle` |
| `!running` かつ `eosReached` | `EndOfStream` |
| `running` かつ `paused` | `Paused` |
| `running` かつ `videoBuffering` | `Buffering` |
| `running` かつ `!paused` かつ `!buffering` | `Playing` |

`videoBuffering` は映像パケットキューが空のときに true、パケット受信後に false となる。

### RealtimeStatistics の計測方法

- **droppedFrames**: `videoLoop()` 内で `diff < -syncTolerance` のときインクリメント
- **decodeTimeAvgMs**: デコード前後の `chrono::steady_clock` 差を指数移動平均（α=0.1）で平滑化
- **avgLatencyMs**: `|frameSec - masterClockSec|` の指数移動平均（α=0.1）
- **currentFps**: 1秒スライディングウィンドウでフレーム数をカウント

### バックプレッシャ設計

`PacketQueue::maxSize` を `std::atomic<int>` にして `setVideoQueueLimit()` / `setAudioQueueLimit()` から動的変更可能にした。

キューが満杯のとき `push()` は `condition_variable::wait()` でブロックする。
これにより Demux スレッドが自然にバックプレッシャを受け、コールバックが重い場合に自動的にスロットリングされる。

設計上の注意:
- `audioQueueLimit` を小さくしすぎると音声が途切れる
- `videoQueueLimit` のみ絞ることで映像ドロップを増やし音声を優先できる（音声マスタークロック方式のため映像ドロップはA/V同期を壊さない）

---

## 10. エクスポートパイプライン設計

```
exportRange(startPts, endPts, profile, progressCb)
    │
    ├─ Muxer::open(outputPath, formatName)
    │    macOS: AVAssetWriter を初期化
    │    Windows: IMFSinkWriter を初期化
    │
    ├─ VideoEncoder::init(profile.video, hwAccelMgr)
    │    HW エンコーダ優先
    │
    ├─ AudioEncoder::init(profile.audio)
    │    AAC: AudioToolbox / Media Foundation
    │    PCM: パススルー
    │
    ├─ Muxer::writeHeader()
    │
    ├─ seekToPts(startPts)
    │
    ├─ デコード→エンコードループ
    │    while !(videoDone && audioDone):
    │        pkt = Demuxer::readNextPacket()
    │        if pkt.streamIndex == videoIdx && pkt.pts <= endPts:
    │            frame = VideoDecoder::sendPacketAndReceiveFrame(pkt)
    │            ep = VideoEncoder::encode(frame)
    │            Muxer::writePacket(ep)
    │            progressCb(elapsed / total)
    │        if pkt.streamIndex == audioIdx && pkt.pts <= audioEndPts:
    │            frame = AudioDecoder::sendPacketAndReceiveFrame(pkt)
    │            ep = AudioEncoder::encode(frame)
    │            Muxer::writePacket(ep)
    │
    ├─ VideoEncoder::drain() / AudioEncoder::drain()
    │    (エンコーダ内部バッファをフラッシュ)
    │
    └─ Muxer::finalize()
         macOS: AVAssetWriter::finishWriting
         Windows: IMFSinkWriter::Finalize
```

### 進捗計算

```cpp
double processedSec = frame.presentationTimeSec() - ptsToSeconds(startPts, videoTb);
double progress = std::min(1.0, processedSec / totalSec);
if (progressCb) progressCb(progress);
```

### 10.2 exportTimeline() の評価順

タイムラインを評価してエンコード出力する際の処理順序:

```
1. EditTimeline からクリップリストを PTS 昇順で列挙
2. クリップごとにデマルチプレクサでフレームを取得
3. FilterGraph でフィルタ適用（スローモーション、CFR変換等）
4. KeyframeEngine でトランスフォームを評価（position/scale/rotation/opacity）
5. CompositorEngine でトラックを下から順に合成（Track 0 が最下層）
6. トランジション: 2クリップの境界で前後フレームをブレンド
7. テロップ/オーバーレイを最上層に合成
8. 出力フレームを Encoder → Muxer へ送出
```

**注意事項**:
- トラックの合成順: `Track.index` の昇順（index=0 が最下層、大きいほど上）
- キーフレームの評価: 各フレームの PTS でキーフレームカーブを補間して適用
- トランジション: 前クリップの末尾 N フレームと後クリップの先頭 N フレームを重複デコード

---

## 11. 音声波形ピーク設計 (DAW向け)

`getAudioPeaks(startSec, endSec, numBands)` は DAW の波形表示ウィジェットに必要なデータを計算します。

### アルゴリズム

```
1. seekAudioToPts(secondsToPts(startSec, videoTb))

2. bandDurationSec = (endSec - startSec) / numBands

3. while decodeNextAudio():
     for each sample s in frame:
         t = frameSec + s / sampleRate
         band = (int)((t - startSec) / bandDurationSec)
         
         for each channel ch:
             sample = normalize(frame[ch][s])  // -1.0 〜 1.0
             peak[ch][band] = max(peak[ch][band], abs(sample))
             rms[ch][band]  += sample^2
             sampleCount[ch][band]++

4. rms[ch][band] = sqrt(rms[ch][band] / sampleCount[ch][band])
```

### 対応サンプルフォーマット

| SampleFormat | 正規化 |
|---|---|
| FLTP (32bit float 平面) | そのまま（-1.0〜1.0） |
| FLT (32bit float インターリーブ) | そのまま |
| S16P (16bit 平面) | ÷ 32768.0 |
| S16 (16bit インターリーブ) | ÷ 32768.0 |
| S32P (32bit 平面) | ÷ 2147483648.0 |
| S32 (32bit インターリーブ) | ÷ 2147483648.0 |

### 注意事項

- `getAudioPeaks()` はブロッキング処理（全範囲をデコードするため、長い動画では時間がかかる）
- 呼び出し後はデコーダの再生位置が変わる → 必要に応じて `seekToPts()` で戻す
- バックグラウンドスレッドで非同期実行を推奨（UI スレッドから直接呼ばないこと）

### 11.2 非同期ピーク解析の設計詳細

#### 再生パイプラインとの分離設計

`getAudioPeaksAsync()` は**専用の独立した Demuxer + AudioDecoder インスタンス**を生成して解析を行う。
メインの再生パイプラインとは完全に分離されており、以下が保証される:

```
再生パイプライン:
  Demuxer(main) → VideoDecoder → FrameCache → VideoCallback
  Demuxer(main) → AudioDecoder → MasterClock → AudioCallback

非同期ピーク解析パイプライン（独立）:
  Demuxer(async) → AudioDecoder(async) → PeakAccumulator → LRUCache
```

- 解析スレッドは再生スレッドの mutex を一切取得しない
- `seekToPts()` / `decodeNextFrame()` / `startRealtimePlayback()` を解析中に呼んでも干渉しない
- 解析スレッドと再生スレッドは完全に独立（共有リソースなし）

#### キャンセル保証

| 状態 | 動作 |
|------|------|
| 解析中にキャンセル | 解析スレッドが現在処理中のチャンクを完了してから停止 |
| コールバック呼び出し | キャンセル後はコールバックが**呼ばれない** |
| 二重呼び出し | 安全（idempotent）。既に停止中でも副作用なし |
| キャンセル後の状態 | `isAudioPeakAnalysisRunning()` が `false` を返す。進捗は保持されない |

内部実装では `std::atomic<bool> cancelFlag_` を使ってキャンセル要求を伝達する。
解析ループはチャンク境界でフラグを確認し、`true` の場合はコールバックを呼ばずに終了する。

#### LRUキャッシュキー一致条件

キャッシュヒットの判定は以下の4条件すべてが一致する場合に限る:

| パラメータ | 一致条件 |
|-----------|---------|
| `startSec` | 完全一致（浮動小数点の厳密比較）|
| `endSec` | 完全一致 |
| `numBands` | 完全一致 |
| ファイルパス | `open()` で開いているファイルと一致 |

キャッシュは最大 32 エントリを LRU（最近最少使用）方式で管理する。
`close()` または `open()` で別ファイルを開くとキャッシュがクリアされる。
同じ区間でも `numBands` が異なると別エントリとして扱われる。

---

## 12. エラーハンドリング設計

### エラー伝搬モデル

```
内部エラー発生
    │
    ├─ setError(PbveError, message) を呼ぶ
    │    → lastError に保存
    │    → logCallback に Error レベルで通知
    │
    └─ 呼び出し元へ false / 空の構造体を返す

呼び出し側:
    bool ok = engine.open(path);
    if (!ok) {
        PbveError err = engine.getLastError();
        std::string msg = engine.getLastErrorMessage();
    }
```

### 非致命的エラー

以下のエラーはライブラリがエラーを Warning として記録しつつ処理を継続します:

- 音声デコーダの初期化失敗 → 動画のみで続行
- 音声エンコーダの初期化失敗 → 動画のみでエクスポート
- HW アクセラレーション失敗（allowHwFallback=true 時）→ SW フォールバック

---

## 13. プラットフォーム別注意事項

### macOS

- **ファイル:** `.mm`（Objective-C++）と `.cpp` を使用
- `tracksWithMediaType:` は macOS 15 以降で deprecated → 将来的に `loadTracksWithMediaType:completionHandler:` への移行が必要（現在は警告のみ）
- ProRes デコードは `kCMVideoCodecType_AppleProRes*` で自動的に HW デコード
- `AVAssetWriter` は非同期完了のため `waitUntilFinished` 相当の待機処理が必要

### Windows

- **文字コード:** MSVC の `/utf-8` フラグ必須（日本語コメント対応）
- **NOMINMAX:** Windows ヘッダの `min`/`max` マクロ競合防止のため `#define NOMINMAX` 必須
- **DLL エクスポート:** `CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON` で自動エクスポート
- **必要 lib:** `mfplat.lib`, `mfreadwrite.lib`, `mfuuid.lib`, `wmcodecdspuuid.lib`, `propsys.lib`, `strmiids.lib`
- PCM/WAV は MFT を経由せず直接バイトコピーするパススルー実装

### 共通

- `AV_NOPTS_VALUE` (INT64_MIN) 相当の無効 PTS は `sanitizePts()` で 0 に変換
- タイムベース `{1, 10000000}` は Windows Media Foundation の HNS 単位

---

## 15. ビルドシステム設計

### CMake 構成

```
CMakeLists.txt
├── PBVE_BUILD_SHARED      ON/OFF (デフォルト ON)
├── PBVE_BUILD_TESTS       ON/OFF (デフォルト ON)
└── PBVE_NATIVE_ONLY       常に ON（FFmpeg 依存なし）

platform/
├── mac/PlatformMac.cmake
│   ├── VideoToolbox.framework
│   ├── AVFoundation.framework
│   ├── AudioToolbox.framework
│   └── Accelerate.framework
└── windows/PlatformWindows.cmake
    ├── /utf-8 フラグ
    ├── mfplat.lib, mfreadwrite.lib, mfuuid.lib
    ├── wmcodecdspuuid.lib, propsys.lib, strmiids.lib
    └── CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON
```

### ビルド手順

#### macOS (Apple Silicon)

```bash
mkdir -p build/mac && cd build/mac
cmake ../.. -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build . --parallel
ctest --output-on-failure
```

#### Windows (MSVC 2022)

```cmd
platform\windows\build_windows.bat Release
```

または SSH でビルドサーバー（build-host）にて:

```cmd
cmake -S . -B build\windows -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build build\windows --config Release --parallel
```

### テスト構成

| テストファイル | 内容 |
|---|---|
| `tests/test_basic.cpp` | open/getStreamInfo/getBackendInfo/getSupportedCodecs の基本動作確認 |
| `tests/test_seek_regression.cpp` | seekToPts / SeekPlanner のリグレッションテスト |

---

## 14. フェーズ1 DAW特化型設計

### 14.1 サンプルレベルタイムライン設計

音声サンプルインデックスと PTS の相互変換を提供する。サンプルレートは AudioStreamInfo.sampleRate から取得し、タイムベースと組み合わせて変換する。

変換式:
- sampleIndex = pts x sampleRate x timeBase.num / timeBase.den
- pts = sampleIndex x timeBase.den / (sampleRate x timeBase.num)

主要API:
- `getTotalSamples()`: 総サンプル数 = durationSec x sampleRate
- `ptsToSample(pts)`: PTS → サンプルインデックス変換
- `sampleToPts(idx)`: サンプルインデックス → PTS 変換
- `decodeAudioAtSample(idx)`: 内部で seekToSample() → decodeNextAudio() を実行
- `seekToSample(idx)`: 内部で sampleToPts() → seekAudioToPts() を実行

### 14.2 同期精度制御設計

`syncTolerance_` フィールドで AV 同期の許容誤差を管理する。デフォルト値は **5ms**（DAW・映像編集用途推奨値）。

| 用途 | 推奨値 | 根拠 |
|---|---|---|
| DAW・高精度編集 | **5ms（デフォルト）** | 音声1フレーム(≒23ms@44.1kHz/1024samples)より十分小さく、体感遅延ゼロ |
| 放送マスタリング | 5〜10ms | SMPTE規格: ±1フレーム(≒33ms@30fps)以内 |
| プレビュー・モバイル | 40〜80ms | 処理負荷軽減優先 |

### 14.3 スクラブ最適化設計

`FrameCache` に「先読みウィンドウ」と「後読みウィンドウ」の概念を追加する。

- `preloadAheadFrames_`: 現在位置より先のフレームを非同期でキャッシュ（順方向スクラブ向け）
- `preloadBehindFrames_`: 現在位置より後ろのフレームをキャッシュに保持（逆方向スクラブ向け）
- `peekFrame(pts)`: キャッシュから即時取得。ミスの場合は無効フレームを返す（ブロックしない）

### 14.4 WSOLAタイムストレッチ設計

WSOLA (Waveform Similarity-based Overlap-Add) アルゴリズムによりピッチを保持したまま速度を変更する。

処理フロー: 入力バッファ → 解析フレーム分割 → 類似波形探索 → OLA合成 → 出力バッファ

- `ratio < 1.0`: 伸張（テンポ減速・ピッチ保持）
- `ratio > 1.0`: 圧縮（テンポ加速・ピッチ保持）
- `preservePitch = false`: 単純リサンプル（計算コスト最小）

### 14.5 映像オフセット補正設計

`videoOffsetSamples_` フィールドで音声基準の映像タイミング補正を管理する。

- 正値: 映像を遅らせる（音声が先行している場合の補正）
- 負値: 映像を早める（映像が先行している場合の補正）
- decodeNextFrame() の PTS 計算時に videoOffsetSamples_ を PTS に換算して加算する

### 14.6 フェーズ2 Premiereクラス設計概要

| コンポーネント | クラス | 責務 |
|---|---|---|
| タイムライン管理 | `EditTimeline` | Track/Clip CRUD・タイムライン座標管理 |
| 映像合成 | `CompositorEngine` | ブレンドモード適用・変形合成・トランジション |
| アニメーション | `KeyframeEngine` | プロパティ補間・ベジェ曲線計算 |
| 操作履歴 | `EditHistory` | CommandパターンによるUndo/Redo |
| フォーマット出力 | `XmlEdlExporter` | FCPXML v1.10 / CMX3600 EDL文字列生成 |
| プロキシ管理 | `ProxyMediaRegistry` | 元ファイルとプロキシのマッピング管理 |


---

## 16. 正確シーク設計（seekToPtsAccurate / seekToSecondsAccurate）

### 16.1 目的と概要

編集ソフトのフレーム精度カット・サムネイル確定生成など、任意 PTS のフレームを**確実に**取得したい用途向けの API 設計。

通常の `seekToPts()` はキーフレーム単位にスナップするため、GOP 内のフレームを正確に取得できない。`seekToPtsAccurate()` はこの問題を解決する。

### 16.2 動作原理

```
seekToPtsAccurate(targetPts)
    │
    ├─ 1. seekToPts() と同様に最寄りキーフレームにデマルチプレクサをシークする
    │       demuxSeekPts = SeekPlanner::planVideoSeek(targetPts).demuxSeekPts
    │
    ├─ 2. Demuxer::seekToPts(videoIdx, demuxSeekPts)
    │
    ├─ 3. VideoDecoder::flush() / FrameCache::evictBefore(demuxSeekPts)
    │
    └─ 4. デコードループ（GOP 内の順次デコード）
             while true:
                 frame = VideoDecoder::sendPacketAndReceiveFrame(pkt)
                 if frame.pts >= targetPts:
                     return frame  // 目的フレームに到達
                 if frame.pts > targetPts + 2秒 (カットオフ):
                     break         // 過走防止
```

### 16.3 `seekToPts()` との比較

| 項目 | `seekToPts()` | `seekToPtsAccurate()` |
|-----|--------------|----------------------|
| 速度 | 高速（キーフレームまで飛ぶ） | 低速（GOP 長分の追加デコードあり） |
| 精度 | キーフレーム単位 | フレーム単位（±1 フレーム以内） |
| 用途 | 通常再生・プレビュー | 編集カット点確定・サムネイル確定生成 |
| CPU コスト | 最小 | GOP 長（通常 30〜60 フレーム）分の追加デコード |

### 16.4 過走防止ロジック

GOP が異常に長い素材や、B フレームの順序が乱れているコンテンツで無限ループが発生しないよう、`targetPts + 2秒分の PTS` をカットオフとして設定する。

```
cutoffPts = targetPts + secondsToPts(2.0, videoTimeBase)
while decodeNextFrame():
    if frame.pts >= targetPts → 返す
    if frame.pts > cutoffPts  → ループを中断してエラーログを出力
```

### 16.5 スレッドセーフ

`seekToPtsAccurate()` / `seekToSecondsAccurate()` は他の公開メソッドと同様に `std::recursive_mutex` で保護されている。内部で `seekToPts()` / `decodeNextFrame()` を再帰的に呼び出すため `recursive_mutex` が必須。

### 16.6 SeekOptions による拡張（v1.1）

固定の 2 秒タイムアウトと「最近傍フレーム返却」という動作をユーザーが制御できるよう
`SeekOptions` 構造体を追加した。

設計上の判断:
- `maxDecodeSeconds` のデフォルト 2.0 秒は GOP 長 30〜60 フレーム（通常1〜2秒）をカバーする現実的な値
- `requireExactMatch = false` がデフォルト: 後方互換を維持しつつ、用途に応じて厳格化できる
- `maxDecodeFrames` は CPU 予算制限が必要なモバイル/低スペック向けの安全弁

---

## 17. 色空間変換パイプライン設計

### 17.1 目的と概要

HDR コンテンツ（PQ/HLG）を SDR ディスプレイ向けに変換する、OS ネイティブ API のみを使ったソフトウェアトーンマッピング設計。

### 17.2 適用対象フォーマットの分類

| フォーマット | 変換動作 | 理由 |
|------------|---------|------|
| `PixelFormat::RGBA` | ピクセル変換（Reinhard トーンマッピング）を実施 | RGB 空間での線形演算が可能 |
| `PixelFormat::NV12` | 色空間情報タグ付与のみ、ピクセル変換なし | YUV 空間での変換は複雑でコストが高い |
| `PixelFormat::P010LE` | 色空間情報タグ付与のみ、ピクセル変換なし | 同上 |
| `PixelFormat::YUV420P` 等 | 色空間情報タグ付与のみ、ピクセル変換なし | 同上 |

### 17.3 Auto モードの判定ロジック

```
setColorSpaceConversion(Auto)
    │
    ├─ decodeNextFrame() が呼ばれるたびに判定
    │
    └─ VideoStreamInfo.isHDR == true かつ frame.format == RGBA
           → HDRtoSDR_Rec709 と同等の変換を適用
           それ以外 → 変換なし（パススルー）
```

`isHDR` の判定基準:
- `TransferCharacteristics::SMPTE2084`（PQ / HDR10）
- `TransferCharacteristics::ARIB_STD_B67`（HLG）

### 17.4 Reinhard トーンマッピング採用理由

| 選択肢 | 採用理由 / 不採用理由 |
|-------|---------------------|
| **Reinhard（採用）** | 低コスト・GPU 不要・実装が単純・広く普及した標準手法 |
| ACES | 高品質だが係数テーブルが複雑、OS ネイティブ実装との統合が難しい |
| Hable (Filmic) | 品質は高いが係数チューニングが製品依存 |
| GPU シェーダー | 高速だが FFmpeg ゼロ方針・OS API 制約と競合 |

**Reinhard トーンマッピング式:**

```
// 入力: HDR 線形輝度 L_hdr (0.0 〜 hdrMaxContentLight)
// 出力: SDR 線形輝度 L_sdr (0.0 〜 1.0)

float scale    = maxDisplayLuminance / hdrMaxContentLight;
float L_scaled = L_hdr * scale;
float L_sdr    = L_scaled / (1.0f + L_scaled);  // Reinhard 圧縮

// sRGB ガンマ符号化 (IEC 61966-2-1)
float gamma    = (L_sdr <= 0.0031308f)
                 ? L_sdr * 12.92f
                 : 1.055f * powf(L_sdr, 1.0f / 2.4f) - 0.055f;
```

### 17.5 設定タイミングと適用フロー

```
setColorSpaceConversion(mode, params)
    → mode_ / params_ を保存（ロックあり）

decodeNextFrame()
    → VideoDecoder でフレームをデコード
    → frame.format == RGBA かつ mode_ != None かつ
      (mode_ == Auto → isHDR チェック)
         → applyToneMapping(frame, mode_, params_)
              → 各ピクセルを YUV→線形RGB→トーンマップ→sRGB に変換
    → フレームを返す
```

---

## 18. 10bit パイプライン設計

### 18.1 P010LE の内部表現

P010LE（Planar 10bit 4:2:0 Little-Endian）は macOS VideoToolbox および Windows Media Foundation が HW デコード時に出力する標準的な 10bit フォーマット。

```
Yプレーン (data[0]):
  各ピクセルは uint16_t (2バイト) で格納
  上位 10bit が輝度値（0〜1023）、下位 6bit はパディング（0）
  例: 輝度 512 → 0x8000 (512 << 6)

UVプレーン (data[1]):
  U と V がインターリーブで格納（U0, V0, U1, V1, ...）
  各値は uint16_t (2バイト) で格納
  上位 10bit が色差値、下位 6bit はパディング
```

### 18.2 `CompositorEngine::p010LeToRgba()` の変換係数

BT.709 Limited Range（Studio Swing）を使用する。

**オフセット値（10bit スケール）:**

```cpp
// Limited Range オフセット
const int Y_OFFSET  = 64;   // 10bit: 16 (8bit) << 2
const int UV_OFFSET = 512;  // 10bit: 128 (8bit) << 2
```

**変換係数（1024倍精度整数演算）:**

```cpp
// BT.709 変換行列（1024倍スケール整数、浮動小数点演算回避）
// R = clip((1192 * (Y - 64) + 1634 * (V - 512)) >> 20, 0, 255)
// G = clip((1192 * (Y - 64) -  833 * (V - 512) - 400 * (U - 512)) >> 20, 0, 255)
// B = clip((1192 * (Y - 64) + 2066 * (U - 512)) >> 20, 0, 255)
```

`>> 20` は `>> 10`（1024倍の逆スケール）＋ `>> 10`（P010LE の下位6bitパディング除去）の合計。

### 18.3 FilterGraph での P010LE パススルー設計

FilterGraph はビデオフィルタのグラフ処理担当だが、ピクセル変換は担当しない設計になっている。

**設計方針:**

- FilterGraph の責務は「PTS 変換・フレームレート変換・テキストオーバーレイ」のみ
- P010LE フレームはピクセルデータを変換せずそのまま下流に渡す（パススルー）
- テキストオーバーレイが必要な場合のみ内部で RGBA に変換してからオーバーレイを適用する

```
FilterGraph::pushFrame(P010LE frame)
    │
    ├─ CFR 変換モード → PTS のみ変換、data/linesize はコピーのみ
    ├─ スロー再生モード → PTS スケーリングのみ
    └─ テロップオーバーレイ → RGBA 変換後にテキスト描画して出力
```

### 18.4 対応状況まとめ

| 機能 | P010LE 対応 | 備考 |
|-----|------------|------|
| `decodeNextFrame()` | ○ | P010LE フレームをそのまま返す |
| `generateThumbnail()` | ○ | 内部で RGBA 変換（BT.709 Limited Range） |
| `Compositor::composite()` | ○ | 内部で RGBA 変換してから合成 |
| `FilterGraph` CFR/スロー | ○ | PTS 変換のみ、ピクセルはパススルー |
| `exportRange()` エンコード | ○ | エンコーダが P010LE を直接受け付けるか、RGBA 変換後にエンコード |
| `isSource10bit()` | ○ | `P010LE` / `YUV420P10LE` を 10bit と判定 |
| `getSourcePixelFormat()` | ○ | `open()` 後に `VideoStreamInfo.pixelFormat` を返す |

---

## 19. マルチトラックミキサー設計

### 19.1 目的と概要

複数の音声トラックを持つファイルに対して、トラックごとに独立したボリューム・パン・ミュート・ソロを設定してリアルタイムにミックスする機能の設計。

### 19.2 `mixerReadNormalizedSample()` のフォーマット対応

ミキサー内部で各 AudioFrame のサンプルを `-1.0〜+1.0` の float に正規化する処理。

| SampleFormat | 正規化係数 | 備考 |
|-------------|----------|------|
| `FLTP` | ÷ 1.0（そのまま） | 32bit float 平面形式 |
| `FLT` | ÷ 1.0（そのまま） | 32bit float インターリーブ |
| `S16P` | ÷ 32768.0 | 16bit 符号付き整数 平面 |
| `S16` | ÷ 32768.0 | 16bit 符号付き整数 インターリーブ |
| `S32P` | ÷ 2147483648.0 | 32bit 符号付き整数 平面 |
| `S32` | ÷ 2147483648.0 | 32bit 符号付き整数 インターリーブ |

**出力フォーマット:** 常に `SampleFormat::FLTP`（32bit float 平面形式）

### 19.3 ソロ・ミュートの優先順位

```
mixAudioTracksAtPts(pts) 処理フロー:
    │
    ├─ 1. ソロトラックが1つ以上あるか判定
    │       hasSolo = any(settings.solo == true for settings in trackSettings_)
    │
    ├─ 2. 各トラックをループ
    │       for track in allAudioTracks:
    │           settings = trackSettings_[track.index]
    │
    │           // ミュート判定（ソロ設定に関わらず常に優先）
    │           if settings.muted:
    │               continue
    │
    │           // ソロ判定（ソロがあれば非ソロをスキップ）
    │           if hasSolo && !settings.solo:
    │               continue
    │
    │           frame = seekAudioToPts(pts) → decodeNextAudio()
    │           gain_L = settings.volume * (settings.pan <= 0 ? 1.0 : 1.0 - settings.pan)
    │           gain_R = settings.volume * (settings.pan >= 0 ? 1.0 : 1.0 + settings.pan)
    │           加算バッファに gain_L / gain_R を掛けて積み上げる
    │
    └─ 3. マスターボリューム適用 → clamp(-1.0, +1.0) → FLTP AudioFrame として返す
```

**優先順位まとめ:**

| 条件 | 動作 |
|-----|------|
| `muted = true` | ソロ設定に関わらず常にスキップ（最高優先） |
| `solo = true` が1つ以上ある | `solo = false` のトラックをスキップ |
| 全トラック `solo = false` | 全トラック（`muted = false` のもの）を出力 |

### 19.4 マスターボリュームの範囲

| 値 | デシベル換算 | 用途 |
|---|------------|------|
| `0.0` | -∞ dB（無音） | ミュート相当 |
| `0.5` | 約 -6 dB | 半分の音量 |
| `1.0` | 0 dB（原音量） | デフォルト |
| `2.0` | 約 +6 dB | 2倍の音量 |
| `4.0` | 約 +12 dB | 最大値（`std::clamp` 上限） |

`setMasterVolume(vol)` は内部で `std::clamp(vol, 0.0f, 4.0f)` を適用するため、範囲外の値は自動的に制限される。

### 19.5 出力フォーマットの固定化理由

出力を常に `SampleFormat::FLTP` に統一することで、呼び出し元（DAW / 音声デバイス出力コード）が受け取るフォーマットを一定にし、フォーマット判定の分岐を排除する。

- FLTP（32bit float 平面）は業界標準の内部処理フォーマット（Pro Tools / Logic Pro の内部形式と互換）
- 音声デバイスへの送出時に `AudioProcessor::convert()` で所望のフォーマット（S16 等）に変換する

---

## 20. GPUコンポジタ設計（Metal / D3D11）

### 20.1 現状と課題

現在の `CompositorEngine` はCPUのみで処理を行う。4K解像度・複数トラックでは以下の制約がある：

| 条件 | CPUコンポジタ | GPUコンポジタ（目標） |
|------|--------------|----------------------|
| 1080p 2トラック | ✅ リアルタイム可 | ✅ |
| 4K 2トラック | ⚠ 処理落ちリスク | ✅ |
| 4K 4トラック以上 | ❌ リアルタイム不可 | ✅ |

### 20.2 設計方針

**Tier構成（自動選択）**:
1. **GpuMetal**: macOS 10.14+ / Apple Silicon — Metal Shaders
2. **GpuD3D11**: Windows 10+ — HLSL Compute Shaders / D3D11 Blend
3. **CpuFallback**: GPU非対応環境 — 現行CPUコンポジタ

**フレームバッファ管理**:
- macOS: `MTLTexture` (BGRA8Unorm / RGBA16Float for HDR)
- Windows: `ID3D11Texture2D` (DXGI_FORMAT_B8G8R8A8_UNORM / DXGI_FORMAT_R16G16B16A16_FLOAT for HDR)
- ゼロコピー: VideoToolbox → `CVMetalTextureRef`、D3D11VA → `ID3D11Texture2D` を直接利用

**合成パイプライン**:
```
入力フレーム群 (HW テクスチャ or CPU バッファ)
    ↓ アップロード（CPU→GPU, 必要な場合のみ）
[GPU] トランスフォーム適用（Affine行列）
[GPU] ブレンドモード計算（Normal/Add/Multiply/Screen/Overlay 等）
[GPU] キーフレームアニメーション適用（opacity/position/scale/rotation）
    ↓ ダウンロード（GPU→CPU, 必要な場合のみ）
出力フレーム
```

### 20.3 Metal実装設計（macOS）

**Shader概要**:
```metal
// コンポジットカーネル（例）
kernel void compositeBlend(
    texture2d<float, access::read>  srcTex  [[texture(0)]],
    texture2d<float, access::read>  dstTex  [[texture(1)]],
    texture2d<float, access::write> outTex  [[texture(2)]],
    constant BlendParams& params            [[buffer(0)]],
    uint2 gid                               [[thread_position_in_grid]]
) {
    float4 src = srcTex.read(gid) * params.alpha;
    float4 dst = dstTex.read(gid);
    // Normal blend: src over dst
    float4 out = src + dst * (1.0 - src.a);
    outTex.write(out, gid);
}
```

**セットアップ手順**:
1. `MTLDevice` 取得（`MTLCreateSystemDefaultDevice()`）
2. `MTLCommandQueue` 作成
3. Metal Shader Library コンパイル（ビルド時 `.metallib` 生成）
4. `MTLComputePipelineState` 作成（各ブレンドモード1つ）
5. 入力 `CVPixelBuffer` → `CVMetalTextureRef`（ゼロコピー）
6. `MTLBlitCommandEncoder` で出力テクスチャにコンポジット

**VideoToolbox→Metal ゼロコピー**:
- `CVMetalTextureCacheCreate()` でキャッシュ作成
- `CVMetalTextureCacheCreateTextureFromImage()` でCVPixelBuffer→MTLTexture変換（メモリコピーなし）

### 20.4 D3D11実装設計（Windows）

**Shader概要**:
```hlsl
// PixelShader（例: Normal Blend）
float4 PS_CompositeNormal(VS_OUTPUT input) : SV_Target {
    float4 src = srcTex.Sample(sampler0, input.uv) * alpha;
    float4 dst = dstTex.Sample(sampler0, input.uv);
    return src + dst * (1.0 - src.a);
}
```

**セットアップ手順**:
1. `ID3D11Device` 取得（BackgroundExporter と共有）
2. `ID3D11DeviceContext` でレンダリング
3. 入力テクスチャ: D3D11VA デコード済み `ID3D11Texture2D` を直接バインド
4. レンダーターゲット: `ID3D11RenderTargetView`
5. `IASetPrimitiveTopology` → フルスクリーンクアッドで合成

**D3D11VA→D3D11 ゼロコピー**:
- `IMFDXGIDeviceManager` で D3D11 デバイスを MFT と共有済み
- デコード済みフレームの `ID3D11Texture2D` を直接 SRV としてバインド

### 20.5 API設計

```cpp
/// コンポジタ実装Tier
enum class CompositorTier {
    CpuFallback,  ///< CPUコンポジタ（フォールバック）
    GpuMetal,     ///< Metal（macOS）— v1.0 実装済み
    GpuD3D11,     ///< D3D11（Windows）— 将来予定
};

/// コンポジタTierを取得
CompositorTier getActiveCompositorTier() const;

/// GPUコンポジタへの切り替えを試みる（失敗時はCPUフォールバック）
bool enableGpuCompositor();
```

### 20.6 実装優先度とロードマップ

| フェーズ | 内容 | 状態 |
|----------|------|------|
| v1.0 | CPUコンポジタ | ✅ 実装済み |
| v1.0 | Metal コンポジタ（macOS） — NV12→MTLTexture ゼロコピー + Normal/Add blend | ✅ 実装済み |
| v1.2 | Metal 全ブレンドモード + キーフレーム | 8種ブレンド、GPU補間（将来予定） |
| v1.3 | D3D11 コンポジタ（Windows） | D3D11VA デコードと統合（将来予定） |
| v2.0 | HDR GPU合成（RGBA16F） | P3/BT.2020 ワイドガモット対応（将来予定） |

---

## 21. マルチカメラ編集設計

### 21.1 マルチカメラ編集の概念

複数のカメラで同時収録した映像を同期させ、カット点でカメラを切り替える編集手法。
Premiere Pro では「マルチカメラシーケンス」として実装されている。

### 21.2 pbVideoEngine でのアーキテクチャ設計

**データモデル**:

```
MultiCamSession {
    cameras: vector<CameraTrack>     // 各カメラのファイル+オフセット
    syncPoint: SyncPointType         // 同期基準
    activeCamera: int                // 現在表示中のカメラインデックス
    switchPoints: vector<CamSwitch>  // カメラ切替リスト（PTS + カメラインデックス）
}

CameraTrack {
    filePath: string
    ptsOffset: int64_t     // タイムコード同期後のオフセット
    engine: pbVideoEngine  // 各カメラ独自のエンジンインスタンス
}

CamSwitch {
    pts: int64_t    // 切替PTS
    cameraIndex: int  // 切替先カメラ
}
```

### 21.3 同期方式

| 方式 | 精度 | 実装難度 | 推奨用途 |
|------|------|---------|---------|
| タイムコード同期 | フレーム単位 | 中 | 放送・報道 |
| In点同期（手動マーカー） | 任意 | 低 | 汎用 |
| オーディオ波形同期 | 〜数ms | 高 | ドキュメンタリー |
| 音声クラップボード検出 | フレーム単位 | 高 | 映画・ドラマ |

**pbVideoEngine v1.x 対応方針**: まず「In点（手動PTS指定）同期」と「タイムコード同期」から実装する。

### 21.4 マルチカメラ同期実装アーキテクチャ

```
MultiCamSession::sync()
    ↓
各 CameraTrack.engine.seekToTimecode(masterTimecode)
    ↓ 並列（std::async / スレッドプール）
全カメラが同一マスタークロックPTSに到達
    ↓
renderMultiCamPreview():
  4分割 / 9分割 / PiP プレビュー表示
    ↓
onCameraSwitch(pts, cameraIndex):
  EditTimeline にカット点として自動追加
```

### 21.5 将来のAPI設計

```cpp
// 将来追加予定のAPI（現時点では未実装）

/// マルチカメラセッションを作成する
/// @param cameraPaths 各カメラの動画ファイルパス
/// @return セッションID（0始まり）
int createMultiCamSession(const std::vector<std::string>& cameraPaths);

/// タイムコードで全カメラを同期させる
/// @param sessionId セッションID
/// @param timecode マスタータイムコード文字列（"HH:MM:SS:FF"）
bool syncMultiCamByTimecode(int sessionId, const std::string& timecode);

/// カメラ切替ポイントを追加する
/// @param sessionId セッションID
/// @param pts 切替PTS（マスタークロック基準）
/// @param cameraIndex 切替先カメラインデックス（0始まり）
void addCameraSwitch(int sessionId, int64_t pts, int cameraIndex);

/// マルチカメラプレビューフレームを返す
/// @param sessionId セッションID
/// @param pts 取得したいPTS
/// @param layoutType 0=1分割(アクティブのみ), 1=4分割, 2=9分割
VideoFrame renderMultiCamPreview(int sessionId, int64_t pts, int layoutType);
```

### 21.6 実装ロードマップ

| フェーズ | 内容 |
|----------|------|
| v1.0（現行） | シングルカメラのみ |
| v1.2（予定） | MultiCamSession基本実装（In点同期 + 手動カット点） |
| v1.3（予定） | タイムコード同期 + マルチカムプレビュー |
| v2.0（将来） | オーディオ波形自動同期 |

---

## 22. 背景レンダリング スレッド設計詳細

### 22.1 現行実装（BackgroundExporter）

`BackgroundExporter` は `std::thread` 1本で `exportRange()` を呼ぶシンプルな実装。

```
BackgroundExporter::start()
    ↓
std::thread([&] {
    engine->exportRange(start, end, profile, progressCb);
    completeCb(true, "");
})
```

**制約**:
- スレッド数: 1本固定
- キュー: なし（1ジョブのみ）
- キャンセル: `std::atomic<bool>` フラグ経由

### 22.2 プロダクション級スレッド設計（目標アーキテクチャ）

**スレッド構成**:

```
[Demux Thread]  1本
    ↓ DemuxedPacketQueue（ring buffer, max 256パケット）
    ↓ ↓
[Video Decode Thread(s)]  N本（HW: 1本, SW: CPU数/2本）
[Audio Decode Thread]     1本
    ↓ ↓
[Compositor Thread]       1本（CPU) / GPU非同期（将来）
    ↓
[Encode Thread(s)]        N本（HW: 1本, SW: CPU数/2本）
    ↓ EncodedPacketQueue（ring buffer, max 256パケット）
    ↓
[Mux Thread]              1本
    ↓
出力ファイル
```

### 22.3 スレッド間キュー設計

```cpp
// リングバッファ型スレッドセーフキュー（将来実装）
template<typename T>
class BoundedBlockingQueue {
    std::deque<T> queue_;
    size_t maxSize_;          // デフォルト: 256エントリ
    std::mutex mutex_;
    std::condition_variable notFull_;
    std::condition_variable notEmpty_;

    // Producerブロッキング: maxSize到達時
    void push(T item);
    // Consumerブロッキング: 空のとき
    T pop();
};
```

| キュー名 | Producer | Consumer | maxSize | バックプレッシャー |
|---------|---------|---------|---------|-----------------|
| DemuxedPacketQueue | Demux Thread | Decode Threads | 256パケット | Demuxを停止 |
| DecodedVideoQueue | Video Decode | Compositor | 32フレーム（4K: 8フレーム） | Decodeを停止 |
| DecodedAudioQueue | Audio Decode | Compositor | 256サンプルブロック | Decodeを停止 |
| EncodedPacketQueue | Encode Thread | Mux Thread | 256パケット | Encodeを停止 |

### 22.4 キャンセル処理設計

```
cancel() 呼び出し
    ↓
cancelFlag_.store(true)  // atomic<bool>
    ↓
各スレッドがキャンセルフラグをチェック:
  - Demux: seekループの先頭でチェック
  - Decode: デコードループの先頭でチェック
  - Encode: エンコードループの先頭でチェック
    ↓
全キューに「EOS (End-of-Stream) センチネル」をpush
    ↓
全スレッドがEOSを受信したらclean shutdown
    ↓
不完全なファイルを削除（出力先ファイルのunlink）
    ↓
completeCb(false, "cancelled")  ← cancelのみ呼ばれない（仕様上）
```

**保証事項**:
- キャンセル後、不完全な出力ファイルは削除される
- キャンセル完了まで最大2秒（タイムアウト付き join）
- `cancel()` は何度呼んでも安全（idempotent）

### 22.5 進捗報告設計

```
進捗 = processedPts / totalPts

updateProgress():
  double progress = static_cast<double>(processedPts - startPts)
                  / static_cast<double>(endPts - startPts);
  progress = std::clamp(progress, 0.0, 1.0);
  progressCb_(progress);  // UIスレッドへのポスト推奨
```

**注意**: `progressCb` は background thread から呼ばれる。UI更新は `dispatch_async(main_queue, ...)` / `PostMessage` 等でメインスレッドに転送すること。

### 22.6 将来拡張：レンダリングキュー

複数エクスポートジョブのキュー管理（Premiere の「書き出しキュー」相当）:

```cpp
// 将来追加予定のAPI（現時点では未実装）

/// エクスポートジョブをキューに追加する
/// @return ジョブID
int queueExportJob(int64_t startPts, int64_t endPts,
                   const ExportProfile& profile,
                   BgExportProgressCallback progressCb = nullptr,
                   BgExportCompleteCallback completeCb  = nullptr);

/// キュー内の全ジョブをキャンセルする
void cancelAllExportJobs();

/// キュー内のジョブ数を返す
int getPendingExportJobCount() const;
```

---

## 23. Undo/Redo メモリ戦略詳細

### 23.1 採用方式：差分保存（コマンドパターン）

pbVideoEngine の Undo/Redo は**差分保存方式**（Command Pattern）を採用する。フルスナップショット方式は採用しない。

| 方式 | メモリ消費 | 実装複雑度 | 採用 |
|------|-----------|-----------|------|
| フルスナップショット | 非常に大きい（操作数×プロジェクトサイズ） | 低 | 不採用 |
| 差分保存（コマンドパターン） | 最小（変更差分のみ） | 中 | 採用 |
| 混合方式（定期スナップショット+差分） | 中程度 | 高 | 将来検討 |

### 23.2 EditCommand の差分保存設計

各 `EditCommand` サブクラスは以下の2段階情報のみを保持する:

```
EditCommand {
    void execute()  → 変更後の状態を適用
    void undo()     → 変更前の状態に戻す
}
```

**保存する差分の例**:

| コマンド | 保存する差分 |
|---------|------------|
| `TrimClipCommand` | クリップID + 変更前in/out + 変更後in/out（各8byte × 4 = 32byte） |
| `MoveClipCommand` | クリップID + 変更前position + 変更後position（32byte） |
| `AddClipCommand` | クリップのメタデータ（パス・in/out・位置、〜256byte） |
| `DeleteClipCommand` | 削除前のクリップ全情報（〜256byte） |
| `SetKeyframeCommand` | キーフレームID + 変更前値 + 変更後値（64byte） |

→ 操作1回あたりの差分は **最大数百byte** 程度（ピクセルデータは含まない）

### 23.3 メモリ上限設計

```
履歴スタック最大エントリ数: デフォルト 256 操作
メモリ上限目安: 256 × 最大差分サイズ(1KB) ≒ 256KB
```

**上限超過時の動作**:
- `EditHistory` は `std::deque<EditCommand>` で管理
- `push()` 時に `deque.size() >= maxHistory_` なら先頭（最古）を `pop_front()` して破棄
- アプリ側で `setMaxUndoHistory(n)` で変更可能（推奨: 50〜500）

### 23.4 メモリ消費の実測目安

| プロジェクト規模 | 操作256回の履歴メモリ |
|----------------|----------------------|
| 短尺（〜10クリップ） | 〜64KB |
| 中規模（〜100クリップ） | 〜256KB |
| 長尺・複雑（〜1000クリップ） | 〜1MB |

→ ピクセルデータを含まないため、**いかなるプロジェクト規模でも数MB以下** に収まる。

### 23.5 将来：混合方式（定期スナップショット+差分）

長時間編集セッション（数百〜千回の操作）でも高速Undo/Redoを実現するために、将来的には以下の混合方式を検討する:

- **定期スナップショット**: 50操作ごとにタイムラインの軽量スナップショット（メタデータのみ、〜10KB）を保存
- **スナップショット間は差分**: 最大50操作分のコマンドスタック
- **Undo時の高速ロード**: 対象スナップショットをベースに差分を再適用（フルリプレイ不要）

### 23.6 EditTimeline の ID 体系と永続性

**trackId / clipId の生成規則**:
- 単調増加の 64bit 整数（`int64_t`）
- セッション内でユニーク（ファイル保存・ロード後も再利用しない）
- 削除されたトラック/クリップの ID は再利用しない

**Undo/Redo との整合性**:
- `AddClipCommand::undo()` でクリップを削除しても、clipId は解放しない
- `AddClipCommand::redo()` で再追加する際は**同じ clipId を再利用する**（参照の一貫性を保つため）
- キーフレームは clipId に紐付く。クリップ削除時にキーフレームも一括削除される

**ID 参照の安全性**:
- 無効な clipId を渡した場合は `PbveError::NotFound` を返す（クラッシュしない）
- `trackId` が `EditTimeline` に存在しない場合も同様

---

## 24. 大規模プロジェクト キャッシュ戦略

### 24.1 対象シナリオ

| シナリオ | フレーム数 | 4K想定メモリ/フレーム | 課題 |
|---------|-----------|----------------------|------|
| 短尺 (3分) | 4,320f | 33MB×50f = 1.6GB | 問題なし |
| 中尺 (30分) | 43,200f | 全キャッシュ不可 | 立ち退き戦略が必要 |
| 長尺 (2時間) | 172,800f | 全キャッシュ絶対不可 | スマートキャッシュ必須 |

### 24.2 FrameCache のメモリ管理方針

**LRUキャッシュ（最近最少使用）** + **メモリ上限監視**の2段階で管理する。

```
FrameCache {
    capacity_  = 上限フレーム数（デフォルト: 50フレーム）
    maxBytes_  = 上限バイト数（デフォルト: 512MB または 総RAM×25%の小さい方）

    eviction:  LRU（最も古くアクセスされたフレームを立ち退き）
    prefetch:  再生方向に最大N秒先読み（setPreloadAheadFrames(n)）
}
```

### 24.3 解像度別キャッシュ上限推奨値

| 解像度 | 1フレームサイズ | デフォルト上限 | キャッシュ可能フレーム数 |
|--------|----------------|----------------|------------------------|
| 720p (NV12) | 約1.5MB | 256MB | 約170f (5.7秒@30fps) |
| 1080p (NV12) | 約3MB | 512MB | 約170f (5.7秒@30fps) |
| 4K (NV12) | 約12MB | 512MB | 約43f (1.4秒@30fps) |
| 4K (P010LE) | 約24MB | 512MB | 約21f (0.7秒@30fps) |

### 24.4 プロキシメディア戦略（推奨）

長尺・4K・多トラックプロジェクトでは**プロキシメディア**の活用を強く推奨する。

```
本線 4K素材 → ProxyMedia → 1/4解像度プロキシ (ProRes Proxy / H.264 CRF28)
編集時: プロキシで低遅延スクラブ → 出力時: 本線 4K で高品質エンコード
```

pbVideoEngine のプロキシ対応:
- `registerProxyMedia(originalPath, proxyPath)` で登録
- `setUseProxyMedia(true)` で有効化
- `open()` 時に自動でプロキシに差し替え
- `exportTimeline()` / `exportRange()` 時は本線素材を使用

### 24.4.1 Proxy 運用の詳細仕様

**映像/音声の使用ルール**:

| 操作 | 映像ソース | 音声ソース |
|------|----------|----------|
| `open()` (プロキシ有効) | プロキシファイル | プロキシファイル |
| `startRealtimePlayback()` | プロキシ | プロキシ |
| `generateThumbnail()` | プロキシ | - |
| `exportRange()` / `exportTimeline()` | **本線ファイル** | **本線ファイル** |
| `getAudioPeaks()` / `getAudioPeaksAsync()` | - | プロキシ（十分な精度） |

**PTS 一致の保証**:
- プロキシと本線は同じ尺・フレームレートで作成すること（pbVideoEngine は検証しない）
- PTS がズレている場合、エクスポート時に映像/音声がズレる可能性がある
- 推奨: プロキシ生成時はタイムコードを本線から引き継いで作成する

**音声トラック**:
- プロキシが音声を持つ場合: 再生時はプロキシの音声を使用
- プロキシが音声を持たない場合: 再生時の音声は無音（サイレント）になる
- エクスポート時は常に本線の音声を使用

**プロキシの解除**:
- `setUseProxyMedia(false)` で無効化
- `close()` / `open()` でプロキシマップはリセットされない（`registerProxyMedia()` の登録は保持）

### 24.5 マルチトラック時のメモリ戦略

4トラック4K同時再生の場合、単純合算で 4K×4 = 48MB/フレーム となる。

対応策:
1. **トラック別FrameCache**: 各トラックに独立したFrameCache（上限を均等分割）
2. **コンポジット済みフレームキャッシュ**: 合成後の1フレームをキャッシュ（48MB→12MB）
3. **バックグラウンドレンダリング**: 再生前にコンポジット済みフレームをプリレンダリング

| 戦略 | メモリ | 初回再生レイテンシ | 品質 |
|------|--------|-------------------|------|
| リアルタイムコンポジット（現行） | 低 | 低 | 低 |
| コンポジット済みキャッシュ | 中 | 中（初回） | 高 |
| バックグラウンドレンダリング | 高 | 高（初回） | 最高 |

### 24.6 メモリ警告・解放API設計

```cpp
// 将来追加予定のAPI（現時点では未実装）

/// 現在のFrameCacheメモリ使用量を返す（バイト単位）
size_t getFrameCacheMemoryUsage() const;

/// FrameCacheの上限を動的に変更する（バイト単位）
void setFrameCacheMemoryLimit(size_t maxBytes);

/// FrameCacheを全クリアする（メモリ解放）
void clearFrameCache();
```

---
