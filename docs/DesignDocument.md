# pbVideoEngine 設計書

## 1. 概要設計

### 目的
`pbVideoEngine` は Windows 10+ / macOS Apple Silicon M1+ 両対応のクロスプラットフォームな動画・音声エンコード/デコード/編集エンジンライブラリです。

- 商用利用可能（FFmpeg 非依存の Native-only 構成）
- HW 優先デコード/エンコード（SW フォールバック自動）
- PTS ベースのタイムライン制御
- Audio マスタークロック同期

### バックエンド構成

本ライブラリは **BackendPolicy** によってバックエンドを切り替えられる設計です。

| Policy | macOS | Windows | 備考 |
|---|---|---|---|
| `NativeOnly` | VideoToolbox + AVFoundation + AudioToolbox | Media Foundation + IMFSinkWriter | FFmpeg 非リンク・デフォルト推奨 |
| `Auto` | Native 優先 → FFmpeg フォールバック | Native 優先 → FFmpeg フォールバック | FFmpeg リンクビルドで有効 |
| `FfmpegOnly` | FFmpeg のみ | FFmpeg のみ | FFmpeg リンクビルドが必要 |

> 現在のデフォルトビルド（`build_native`）は **NativeOnly 構成**です。FFmpeg は一切リンクしません。

### アーキテクチャ概観

```
┌─────────────────────────────────────────────┐
│          pbVideoEngine (Public API)          │
│                                             │
│  open / close / seek / decode / export      │
│  setBackendPolicy(NativeOnly|Auto|Ffmpeg)   │
└──────────────┬──────────────────────────────┘
               │ PImpl パターン
               ▼
┌─────────────────────────────────────────────┐
│               Impl (内部実装)                │
│                                             │
│  ┌──────────────────────────────────────┐   │
│  │         BackendPolicy 切り替え        │   │
│  │  NativeOnly: OS ネイティブのみ使用    │   │
│  │  Auto:       Native 優先 + FFmpeg FB  │   │
│  │  FfmpegOnly: FFmpeg のみ使用          │   │
│  └──────────────────────────────────────┘   │
│                                             │
│  ┌──────────────┐  ┌─────────────────────┐  │
│  │  Demuxer     │  │  HwAccelManager     │  │
│  │  (コンテナ   │  │  (HW デバイス管理)  │  │
│  │   パース)    │  └─────────────────────┘  │
│  └──────┬───────┘                           │
│         │ RawPacket                          │
│  ┌──────▼───────┐  ┌─────────────────────┐  │
│  │ VideoDecoder │  │  AudioDecoder       │  │
│  │ (HW 優先)    │  │  (OS ネイティブ)    │  │
│  └──────┬───────┘  └──────────┬──────────┘  │
│         │ VideoFrame           │ AudioFrame  │
│  ┌──────▼───────┐  ┌──────────▼──────────┐  │
│  │ FilterGraph  │  │  AudioProcessor     │  │
│  │ (setpts/fps  │  │  MasterClock 管理   │  │
│  │  drawtext)   │  │  (swr 相当処理)     │  │
│  └──────┬───────┘  └─────────────────────┘  │
│         │                                    │
│  ┌──────▼───────┐  ┌─────────────────────┐  │
│  │  FrameCache  │  │  TimelineController │  │
│  │  (LRU)       │  │  (PTS 同期・シーク) │  │
│  └──────────────┘  └─────────────────────┘  │
│                                             │
│  ┌──────────────────────────────────────────┐│
│  │  VideoEncoder + AudioEncoder + Muxer     ││
│  │  (エクスポートパイプライン)              ││
│  │  macOS: AVAssetWriter                    ││
│  │  Windows: IMFSinkWriter                  ││
│  └──────────────────────────────────────────┘│
└─────────────────────────────────────────────┘
```

---

## 2. 詳細設計

### 2.1 Demuxer（デマルチプレクサ）

**責務**: コンテナファイルの解析とパケット取り出し

**NativeOnly 構成での実装**:
- macOS: `AVAsset` / `AVAssetReader` (AVFoundation) でパケットを読み出す
- Windows: `IMFSourceReader` (Media Foundation) でパケットを読み出す

| メソッド | macOS 内部 API | Windows 内部 API | 説明 |
|---|---|---|---|
| `open()` | `AVAsset`, `AVAssetTrack` | `MFCreateSourceReaderFromURL` | ファイルオープン・ストリーム解析 |
| `readNextPacket()` | `AVAssetReaderOutput copyNextSampleBuffer` | `IMFSourceReader::ReadSample` | 次パケット読み出し |
| `seekToPts()` | `AVAssetReaderOutput set(timeRange:)` | `IMFSourceReader::SetCurrentPosition` | キーフレームシーク |

**VFR 検出ロジック**:
```
avg_frame_rate と r_frame_rate の差が 1% 以上 → isVFR = true
```

> **Note**: NativeOnly 構成では FFmpeg の `av_read_frame()` は使用しない。

---

### 2.2 Decoder（デコーダ）

**責務**: パケット → フレームのデコード

**NativeOnly 構成での HW デコード**:

| プラットフォーム | デコーダ | 内部 API |
|---|---|---|
| macOS | VideoToolbox | `VTDecompressionSession` |
| Windows | Media Foundation | `IMFTransform` (H.264/HEVC MFT) |

**HW フレーム転送**:
```
macOS:   CMSampleBuffer → CVPixelBuffer → CPU バッファ (NV12/BGRA)
Windows: IMFSample → IMFMediaBuffer → CPU バッファ (NV12)
```

**マルチスレッドデコード**:
- macOS: VideoToolbox が内部で並列デコードを管理
- Windows: MFT が内部で並列デコードを管理

> **Note**: NativeOnly 構成では FFmpeg の `avcodec_*` API は使用しない。

---

### 2.3 HwAccelManager

**責務**: HW デバイスコンテキストの管理・HW アクセラ利用可否の判定

**HW アクセラ優先順位**:

| プラットフォーム | 優先順位 |
|---|---|
| macOS | VideoToolbox → SW (AVFoundation) |
| Windows | Media Foundation MFT (D3D11 accelerated) → SW |

**NativeOnly 構成での HW エンコーダ**:

| コーデック | macOS | Windows |
|---|---|---|
| H.264 | `VTCompressionSession` (VideoToolbox) | `IMFTransform` H264 MFT |
| HEVC | `VTCompressionSession` (VideoToolbox) | `IMFTransform` HEVC MFT |
| AAC | `AudioConverter` (AudioToolbox) | `IMFTransform` AAC MFT |

---

### 2.4 AudioProcessor（音声プロセッサ）

**責務**: 音声変換 + Audio マスタークロック管理

**NativeOnly 構成での実装**:
- macOS: `AudioConverter` (AudioToolbox) でサンプルレート変換・フォーマット変換
- Windows: `IMFTransform` Resampler MFT で変換

**対応変換**:
- サンプルレート: 8kHz 〜 192kHz（任意 → 任意）
- チャンネル: 1 〜 64ch
- ビット深度: U8/S16/S32/FLT/DBL（インターリーブ・平面）

**Audio マスタークロック**:
```
音声フレームの PTS を秒単位で保持
→ TimelineController::updateMasterClock() に渡す
→ 動画フレームはこのクロックと同期して表示/スキップを判断
```

> **Note**: NativeOnly 構成では FFmpeg の `swr_convert()` は使用しない。

---

### 2.5 FilterGraph（フィルタグラフ）

**責務**: ビデオフィルタ処理

**NativeOnly 構成での制限**:

NativeOnly 構成では FFmpeg の `libavfilter` を使用しない。以下の機能は簡易実装となる。

| 機能 | NativeOnly での実装状況 | 備考 |
|---|---|---|
| スロー再生 (setpts) | 対応 | PTS スケーリングで実現 |
| CFR 変換 (fps) | 対応 | タイムスタンプ補間で実現 |
| スケール | 対応 (vImage/WIC) | macOS は vImage、Windows は WIC |
| テロップ (drawtext) | 部分対応（簡易版） | 完全な位置合わせは未対応 |
| 複合フィルタチェーン | 非対応 | FFmpegOnly ビルドが必要 |

**macOS vImage を使ったスケール処理**:
```
CVPixelBuffer → vImageBuffer → vImageScale_ARGB8888 → リサイズ後 CVPixelBuffer
```

**Windows WIC を使ったスケール処理**:
```
IMFSample → IWICBitmapSource → IWICBitmapScaler → リサイズ後 IMFSample
```

---

### 2.6 FrameCache（フレームキャッシュ）

**責務**: LRU ベースの VideoFrame キャッシュ（PTS キー）

**実装**: `std::list<CacheEntry>` (LRU 順序) + `std::map<int64_t, iterator>` (高速ルックアップ)

**キャッシュ戦略**:
- 同じ PTS への繰り返しアクセス（サムネイル生成等）でデコードを省略
- シーク後の連続フレーム再生で前後フレームが残存
- `evictBefore(pts)` でシーク後の古いフレームを削除

---

### 2.7 TimelineController（タイムライン制御）

**責務**: Audio マスタークロックと Video PTS の同期制御

**Audio-Video 同期ロジック**:
```
videoPtsSec = pts_to_sec(videoPts, videoTimeBase)
diff = videoPtsSec - masterClockSec

if |diff| <= 40ms:
  表示 (on time)
elif diff > 40ms:
  待機 (video ahead)
else:
  スキップ (video behind)
```

**GOP 跨ぎシーク**:
```
macOS:   AVAssetReader の timeRange を先頭キーフレームから設定
         → キーフレームからデコードを進めて targetPts まで到達
Windows: IMFSourceReader::SetCurrentPosition でキーフレームシーク
         → targetPts まで中間フレームを廃棄
```

---

### 2.8 Encoder + Muxer（エンコーダ・マルチプレクサ）

**責務**: フレームのエンコードと出力ファイル書き出し

**NativeOnly 構成でのエンコーダ**:

| コーデック | macOS | Windows |
|---|---|---|
| H.264 | VideoToolbox (`VTCompressionSession`) | Media Foundation MFT |
| HEVC | VideoToolbox (`VTCompressionSession`) | Media Foundation MFT |
| AAC | AudioToolbox (`AudioConverter`) | Media Foundation MFT |
| ProRes | AVAssetWriter 経由 | 非対応 |

**NativeOnly 構成での Muxer**:

| macOS | Windows |
|---|---|
| `AVAssetWriter` + `AVAssetWriterInput` | `IMFSinkWriter` |

**エクスポートパイプライン（NativeOnly）**:
```
seekToPts(startPts)
while not EOS:
  sample = Demuxer::readNextPacket()
  if sample.streamIndex == videoStream:
    frame = VideoDecoder::decode(sample)
    if frame.pts > endPts: break
    encoded = VideoEncoder::encode(frame)   // VTCompressionSession / MFT
    Muxer::writePacket(encoded)             // AVAssetWriterInput / IMFSinkWriter
  elif sample.streamIndex == audioStream:
    frame = AudioDecoder::decode(sample)
    encoded = AudioEncoder::encode(frame)
    Muxer::writePacket(encoded)
Muxer::finalize()  // AVAssetWriter.finishWriting / IMFSinkWriter.Finalize
```

> **Note**: NativeOnly 構成では FFmpeg の `avcodec_encode_*` / `av_write_frame()` は使用しない。

---

## 3. BackendPolicy 切り替え実装

### 3.1 切り替えのタイミング

`setBackendPolicy()` は `open()` の前に呼び出すこと。`open()` 内部でポリシーに応じたバックエンドが選択される。

```cpp
pbve::pbVideoEngine engine;
engine.setBackendPolicy(pbve::BackendPolicy::NativeOnly); // open() 前に設定
engine.open("/path/to/video.mp4");
```

### 3.2 NativeOnly での制限

- `FfmpegOnly` や FFmpeg フォールバックは使用しない
- FFmpeg がリンクされていないビルドでは `BackendPolicy::FfmpegOnly` を指定した場合は `open()` が失敗する
- `libavfilter` を使った複合フィルタチェーンは使用不可

### 3.3 Auto でのフォールバック動作

```
NativeCodecProvider::open() 試行
  → 成功: NativeOnly と同等
  → 失敗: FFmpegCodecProvider::open() 試行（FFmpeg リンク時のみ）
    → 成功: FFmpeg バックエンドで処理
    → 失敗: open() false 返却
```

---

## 4. タイムライン設計（編集用途）

### 4.1 GOP 跨ぎ処理

```
目標 PTS: 200
GOP 構造: I(0) P(10) P(20) ... P(190) I(200) P(210) ...

シーク操作: I(0) にシーク（最近傍キーフレームへ後退）
デコードループ: 0, 10, 20, ..., 190 → 廃棄
PTS==200 のフレームを返す

※ GOP 長が長い素材（長 GOP: GOP=120 等）では
  シーク後に最大 4 秒分のデコードが必要になる場合がある
```

### 4.2 スロー再生

```
NativeOnly: setSlowPlaybackRatio(0.5) → PTS を 2.0 倍にスケール
            出力フレームの PTS = 元 PTS * (1.0 / ratio)

Audio マスタークロックとの同期:
  スロー時は Audio も同じ比率でスロー処理が必要
  AudioProcessor 内でサンプル補間（タイムストレッチ）を行う
```

### 4.3 VFR 素材

```
VFR 検出: avg_frame_rate != r_frame_rate（1% 以上の差）
VFR 処理: 各フレームの duration を使って PTS を計算
          フレーム番号管理は禁止 → PTS で管理

CFR 変換: タイムスタンプ補間でフレームレートを均一化
          （NativeOnly: 重複フレームを間引き・不足フレームを補完）
```

### 4.4 キャッシュ設計（LRU）

```
シーク位置: 100 秒
キャッシュ (30 フレーム): 98.0 〜 100.9 秒のフレームを保持

→ 100.5 秒へのシーク: キャッシュヒット（デコード不要）
→ 120 秒へのシーク: キャッシュミス → GOP からデコード
```

---

## 5. コーデック対応表（NativeOnly 構成）

### 5.1 動画コーデック

| コーデック | macOS デコード | macOS エンコード | Windows デコード | Windows エンコード |
|---|---|---|---|---|
| H.264 | VideoToolbox | VideoToolbox | Media Foundation | Media Foundation |
| HEVC | VideoToolbox | VideoToolbox | Media Foundation | Media Foundation |
| ProRes | AVFoundation | AVAssetWriter | - | - |
| VP8 | - | - | - | - |
| VP9 | - | - | - | - |
| AV1 | - | - | - | - |
| MPEG-2 | - | - | - | - |
| WMV3/VC-1 | - | - | Media Foundation (要テスト) | - |
| MJPEG | - | - | - | - |

> VP8/VP9/AV1 等は FfmpegOnly ビルドが必要。

### 5.2 音声コーデック

| コーデック | macOS | Windows |
|---|---|---|
| AAC | AudioToolbox（デコード・エンコード） | Media Foundation（デコード・エンコード） |
| ALAC | AudioToolbox（デコードのみ） | - |
| MP3 | AudioToolbox（デコードのみ） | Media Foundation（デコードのみ） |
| PCM | 対応 | 対応 |
| Opus / FLAC / Vorbis | - | - |
| AC-3 / DTS | - | - |

---

## 6. 実装リスクと対策

| リスク | 症状 | 対策 |
|---|---|---|
| **長 GOP 素材** | シークが遅い（最大 5 秒） | GOP サイズを把握しキャッシュ充実化 |
| **破損ファイル** | Demuxer エラー | `PbveError::IoError` で返し上位に通知 |
| **VFR 素材** | 再生速度がおかしい | `avg_frame_rate` で VFR 検出、PTS ベース管理徹底 |
| **高チャンネル PCM** | 64ch 対応時のメモリ増大 | 平面形式で処理 |
| **HW 初期化失敗** | デバイスなし/ドライバ問題 | SW フォールバック自動切替 |
| **ProRes HW エンコード (macOS)** | AVAssetWriter 依存 | AVAssetWriter 経由で対応 |
| **H.264 エンコード (NativeOnly)** | libx264 不使用 | HW エンコーダ（VideoToolbox/MFT）専用 |
| **Windows 未実機検証** | MFT コード動作未確認 | CI 環境での Windows ビルドテストが必要 |
| **WIC リサイズ** | サムネイルリサイズ失敗の可能性 | 失敗時はフルサイズで返却（テスト側でスキップ扱い） |
| **PTS 不正値** | `AV_NOPTS_VALUE` (INT64_MIN) 相当 | sanitizePts() で 0 に補正 |
