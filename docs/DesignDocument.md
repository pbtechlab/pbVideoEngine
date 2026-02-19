# pbVideoEngine 設計書

## 1. 概要設計

### 目的
`pbVideoEngine` は Windows 10+ / macOS Apple Silicon M1+ 両対応のクロスプラットフォームな動画・音声エンコード/デコード/編集エンジンライブラリです。

- 商用利用可能（LGPL安全構成）
- HW優先デコード/エンコード（SWフォールバック自動）
- PTSベースのタイムライン制御
- Audioマスタークロック同期

### アーキテクチャ概観

```
┌─────────────────────────────────────────┐
│          pbVideoEngine (Public API)      │
│                                         │
│  open / close / seek / decode / export  │
└──────────────┬──────────────────────────┘
               │ PImplパターン
               ▼
┌─────────────────────────────────────────┐
│                   Impl                  │
│                                         │
│  ┌──────────┐  ┌──────────────────────┐ │
│  │ Demuxer  │  │  HwAccelManager      │ │
│  │          │  │  (HWデバイス管理)    │ │
│  │ av_read  │  └──────────────────────┘ │
│  │ _frame() │                           │
│  └────┬─────┘                           │
│       │ RawPacket                        │
│  ┌────▼──────┐  ┌──────────────────┐   │
│  │VideoDecoder│  │  AudioDecoder    │   │
│  │ HW優先    │  │                  │   │
│  └────┬──────┘  └────────┬─────────┘   │
│       │ VideoFrame        │ AudioFrame  │
│  ┌────▼──────┐  ┌─────────▼──────────┐  │
│  │FilterGraph │  │  AudioProcessor    │  │
│  │(setpts,fps │  │  (swresample)      │  │
│  │ drawtext) │  │  MasterClock↑      │  │
│  └────┬──────┘  └────────────────────┘  │
│       │                                  │
│  ┌────▼──────┐  ┌──────────────────────┐│
│  │FrameCache │  │  TimelineController  ││
│  │ (LRU)     │  │  (PTS同期・シーク)   ││
│  └───────────┘  └──────────────────────┘│
│                                         │
│  ┌──────────────────────────────────────┐│
│  │  VideoEncoder + AudioEncoder + Muxer ││
│  │  (エクスポートパイプライン)          ││
│  └──────────────────────────────────────┘│
└─────────────────────────────────────────┘
```

---

## 2. 詳細設計

### 2.1 Demuxer（デマルチプレクサ）

**責務**: コンテナファイルの解析とパケット取り出し

| メソッド | 内部API | 説明 |
|---------|---------|------|
| `open()` | `avformat_open_input()` + `avformat_find_stream_info()` | ファイルオープン・ストリーム解析 |
| `readNextPacket()` | `av_read_frame()` | 次パケット読み出し |
| `seekToPts()` | `av_seek_frame(AVSEEK_FLAG_BACKWARD)` | キーフレームシーク |

**VFR検出ロジック**:
```
avg_frame_rate と r_frame_rate の差が1%以上 → isVFR = true
```

**破損ファイル対応**:
- `avformat_find_stream_info()` エラー時は `PbveError::InvalidFormat` で返却
- `av_read_frame()` エラー時は EOS として扱う

---

### 2.2 Decoder（デコーダ）

**責務**: パケット→フレームのデコード

**HW優先デコード戦略**:
```
for each hwType in priority[]:
  hwDecName = HwAccelManager::getHwDecoderName(codec, hwType)
  codec = avcodec_find_decoder_by_name(hwDecName)
  if codec OK:
    hwDevice = HwAccelManager::initHwDevice(hwType)
    if hwDevice OK:
      USE HW DECODER
      break
else:
  codec = avcodec_find_decoder(codec_id)  // SWフォールバック
```

**HWフレーム転送**:
```
if frame.format == AV_PIX_FMT_VIDEOTOOLBOX || D3D11 || CUDA:
  av_hwframe_transfer_data(swFrame, hwFrame, 0)  // GPUメモリ→CPUメモリ
```

**マルチスレッドデコード**:
```cpp
codecCtx->thread_count = 0;  // 自動（CPUコア数に応じて設定）
codecCtx->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
```

---

### 2.3 HwAccelManager

**責務**: HWデバイスコンテキストの管理・HWアクセラ利用可否の判定

**HWアクセラ優先順位**:

| プラットフォーム | 優先順位 |
|---------------|---------|
| macOS | VideoToolbox → SW |
| Windows | D3D11VA → QSV → NVENC → AMF → SW |

**HWデコーダ名一覧**:

| コーデック | VideoToolbox | D3D11VA | QSV | NVDEC |
|-----------|-------------|---------|-----|-------|
| H.264 | h264_videotoolbox | h264_d3d11va | h264_qsv | h264_cuvid |
| HEVC | hevc_videotoolbox | hevc_d3d11va | hevc_qsv | hevc_cuvid |
| ProRes | prores_videotoolbox | - | - | - |
| VP9 | - | vp9_d3d11va | vp9_qsv | vp9_cuvid |
| AV1 | - | av1_d3d11va | av1_qsv | av1_cuvid |

**HWエンコーダ名一覧**:

| コーデック | VideoToolbox | NVENC | QSV | AMF |
|-----------|-------------|-------|-----|-----|
| H.264 | h264_videotoolbox | h264_nvenc | h264_qsv | h264_amf |
| HEVC | hevc_videotoolbox | hevc_nvenc | hevc_qsv | hevc_amf |
| AV1 | - | av1_nvenc | av1_qsv | av1_amf |

---

### 2.4 AudioProcessor（音声プロセッサ）

**責務**: swresampleを使った音声変換 + Audioマスタークロック管理

**対応変換**:
- サンプルレート: 8kHz〜192kHz（任意 → 任意）
- チャンネル: 1〜64ch（AVChannelLayout対応）
- ビット深度: U8/S16/S32/FLT/DBL（インターリーブ・平面）

**Audioマスタークロック**:
```
音声フレームのPTSを秒単位で保持
→ TimelineController::updateMasterClock() に渡す
→ 動画フレームはこのクロックと同期して表示/スキップを判断
```

**FFmpeg APIフロー（擬似コード）**:
```c
// 初期化
swrCtx = swr_alloc();
av_opt_set_chlayout(swrCtx, "in_chlayout", &srcLayout, 0);
av_opt_set_chlayout(swrCtx, "out_chlayout", &dstLayout, 0);
av_opt_set_int(swrCtx, "in_sample_rate", srcRate, 0);
av_opt_set_int(swrCtx, "out_sample_rate", dstRate, 0);
av_opt_set_sample_fmt(swrCtx, "in_sample_fmt", srcFmt, 0);
av_opt_set_sample_fmt(swrCtx, "out_sample_fmt", dstFmt, 0);
swr_init(swrCtx);

// 変換
outSamples = av_rescale_rnd(
    swr_get_delay(swrCtx, srcRate) + inSamples,
    dstRate, srcRate, AV_ROUND_UP);
swr_convert(swrCtx, dstData, outSamples, srcData, inSamples);
```

---

### 2.5 FilterGraph（フィルタグラフ）

**責務**: libavfilterを使ったビデオフィルタ処理

**主要フィルタ**:

| 用途 | FFmpegフィルタ文字列 | 例 |
|------|-------------------|---|
| スロー再生 | `setpts=N*PTS` | 0.5倍速: `setpts=2.0*PTS` |
| CFR変換 | `fps=N` | 30fps: `fps=30` |
| スケール | `scale=W:H` | `scale=1920:1080` |
| テロップ | `drawtext=...` | 後述 |
| VFR→CFR | `fps=30,settb=1/30` | |

**drawtext フィルタ例**:
```
drawtext=fontfile='/path/to/font.ttf':text='テロップ':
fontsize=48:fontcolor=0xFFFFFFFF:x=50:y=50:
enable='between(t,1.0,5.0)'
```

**フィルタグラフ構造**:
```
[buffer src] → [フィルタ1] → [フィルタ2] → ... → [buffersink]
```

---

### 2.6 FrameCache（フレームキャッシュ）

**責務**: LRUベースのVideoFrameキャッシュ（PTSキー）

**実装**: `std::list<CacheEntry>` (LRU順序) + `std::map<int64_t, iterator>` (高速ルックアップ)

**キャッシュ戦略**:
- 同じPTSへの繰り返しアクセス（サムネイル生成等）でデコードを省略
- シーク後の連続フレーム再生で前後フレームが残存
- `evictBefore(pts)` でシーク後の古いフレームを削除

---

### 2.7 TimelineController（タイムライン制御）

**責務**: AudioマスタークロックとVideo PTSの同期制御

**Audio-Video同期ロジック**:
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

**GOP跨ぎシーク**:
```
av_seek_frame(formatCtx, streamIdx, targetPts, AVSEEK_FLAG_BACKWARD)
→ 前のキーフレームまで自動的に戻される
→ そこからデコードを進めて targetPts まで到達
```

---

### 2.8 Encoder + Muxer（エンコーダ・マルチプレクサ）

**責務**: フレームのエンコードと出力ファイル書き出し

**SWエンコーダ（LGPL安全）**:

| コーデック | エンコーダ名 | 備考 |
|-----------|------------|------|
| ProRes | `prores_ks` | FFmpeg native、品質良好 |
| VP8 | `libvpx` | LGPL |
| VP9 | `libvpx-vp9` | LGPL |
| AV1 | `libaom-av1` | LGPL（低速注意） |
| MPEG-2 | `mpeg2video` | FFmpeg native |
| H.264 | **libx264は禁止（GPL）** | HW専用 |
| HEVC | **libx265は禁止（GPL）** | HW専用 |
| AAC | `aac` | FFmpeg native |
| MP3 | `libmp3lame` | LGPL ✓ |
| Opus | `libopus` | BSD ✓ |
| FLAC | `flac` | FFmpeg native |

**エクスポートパイプライン**:
```
seekToPts(startPts)
while not EOS:
  pkt = Demuxer::readNextPacket()
  if pkt.streamIndex == videoStream:
    frame = VideoDecoder::sendPacket(pkt)
    if frame.pts > endPts: break
    encoded = VideoEncoder::encode(frame)
    Muxer::writePacket(encoded)
  elif pkt.streamIndex == audioStream:
    frame = AudioDecoder::sendPacket(pkt)
    encoded = AudioEncoder::encode(frame)
    Muxer::writePacket(encoded)
drain VideoEncoder
drain AudioEncoder
Muxer::finalize()  // av_write_trailer()
```

---

## 3. HWデコード/エンコード実装フロー（擬似コード）

### 3.1 macOS VideoToolbox

```cpp
// HWデコーダ初期化
codec = avcodec_find_decoder_by_name("h264_videotoolbox");
codecCtx = avcodec_alloc_context3(codec);
avcodec_parameters_to_context(codecCtx, stream->codecpar);

// VideoToolboxはhw_device_ctxなしで直接動作（FFmpegが内部管理）
avcodec_open2(codecCtx, codec, nullptr);

// デコード
avcodec_send_packet(codecCtx, pkt);
avcodec_receive_frame(codecCtx, frame);
// frame->format == AV_PIX_FMT_VIDEOTOOLBOX

// HWフレーム→SWフレーム転送（NV12）
swFrame->format = AV_PIX_FMT_NV12;
av_hwframe_transfer_data(swFrame, frame, 0);
```

### 3.2 Windows D3D11VA

```cpp
// HWデバイス初期化
av_hwdevice_ctx_create(&hwDeviceCtx, AV_HWDEVICE_TYPE_D3D11VA,
    nullptr, nullptr, 0);

// HWデコーダ初期化
codec = avcodec_find_decoder_by_name("h264_d3d11va");
codecCtx->hw_device_ctx = av_buffer_ref(hwDeviceCtx);
avcodec_open2(codecCtx, codec, nullptr);

// デコード→転送
avcodec_receive_frame(codecCtx, frame);
// frame->format == AV_PIX_FMT_D3D11
swFrame->format = AV_PIX_FMT_NV12;
av_hwframe_transfer_data(swFrame, frame, 0);
```

### 3.3 NVENC エンコード

```cpp
// HWエンコーダ初期化
codec = avcodec_find_encoder_by_name("h264_nvenc");
codecCtx = avcodec_alloc_context3(codec);
codecCtx->width = 1920; codecCtx->height = 1080;
codecCtx->time_base = {1, 30};
codecCtx->pix_fmt = AV_PIX_FMT_CUDA;  // CUDA フレームフォーマット

// NVENC固有オプション
av_opt_set(codecCtx->priv_data, "preset", "p4", 0);  // バランス
av_opt_set(codecCtx->priv_data, "tune", "hq", 0);
avcodec_open2(codecCtx, codec, nullptr);
```

---

## 4. タイムライン設計（編集用途）

### 4.1 GOP跨ぎ処理

```
目標PTS: 200
GOP構造: I(0) P(10) P(20) ... P(190) I(200) P(210) ...

av_seek_frame(AVSEEK_FLAG_BACKWARD) → I(0)にシーク
デコードループ: 0, 10, 20, ..., 190 → 廃棄
PTS==200のフレームを返す

※ GOP長が長い素材（長GOP: GOP=120等）では
  シーク後に最大4秒分のデコードが必要になる場合がある
```

### 4.2 スロー再生

```
FilterGraph: setpts=2.0*PTS  (0.5倍速)
setpts=4.0*PTS               (0.25倍速)

PTS が2倍に伸びることでフレーム表示時間が長くなる
→ Audioマスタークロックとの同期に注意
   スロー時はAudioも同じレートでスロー処理が必要
```

### 4.3 VFR素材

```
VFR検出: avg_frame_rate != r_frame_rate
VFR処理: 各フレームのdurationを使ってPTSを計算
         フレーム番号管理は禁止 → PTSで管理

CFR変換: FilterGraph "fps=30" を適用
         重複フレームを間引き・不足フレームを補完
```

### 4.4 キャッシュ設計（LRU）

```
シーク位置: 100秒
キャッシュ(30フレーム): 98.0〜100.9秒のフレームを保持

→ 100.5秒へのシーク: キャッシュヒット（デコード不要）
→ 120秒へのシーク: キャッシュミス → GOPからデコード
```

---

## 5. LGPL安全ビルド構成

### 5.1 禁止フラグ一覧

| フラグ | 理由 |
|-------|------|
| `--enable-gpl` | GPLライセンスが混入（libx264等が有効になる） |
| `--enable-nonfree` | 商用利用不可ライセンス（libfdk-aac等） |
| `--enable-libx264` | GPL（H.264 SWエンコード）|
| `--enable-libx265` | GPL（HEVC SWエンコード）|
| `--enable-libfdk-aac` | nonfree（AACエンコード）|
| `--enable-openssl` | GPL/LGPL混在（httpsストリーミング）|

### 5.2 macOS LGPL安全configure

```bash
./configure \
  --prefix=/opt/ffmpeg-lgpl \
  --disable-gpl \
  --disable-nonfree \
  --enable-shared \
  --disable-static \
  --enable-videotoolbox \
  --enable-audiotoolbox \
  --arch=arm64 \
  --target-os=darwin \
  --enable-cross-compile \
  --cc=clang
```

### 5.3 Windows LGPL安全configure（MSYS2/MinGW）

```bash
./configure \
  --prefix=/opt/ffmpeg-lgpl-win \
  --disable-gpl \
  --disable-nonfree \
  --enable-shared \
  --disable-static \
  --enable-d3d11va \
  --enable-dxva2 \
  --target-os=win64 \
  --arch=x86_64 \
  --toolchain=msvc
```

### 5.4 配布時の義務（LGPL v2.1）

1. **動的リンク必須**: 共有ライブラリ（.dylib/.dll）として配布
2. **FFmpegライブラリの同梱**: avformat, avcodec, avutil, swresample, swscale, avfilter
3. **ソースコード提供**: FFmpegのソースコードへのリンクまたはソースの提供
4. **LGPLライセンス文書の同梱**: LGPL v2.1のテキストを同梱
5. **改変の明示**: FFmpegを改変した場合は改変内容を公開

> **重要**: pbVideoEngineライブラリ自体のソースコードは開示不要（アプリケーション側はプロプライエタリ可）

---

## 6. コーデック対応表（LGPL構成）

### 6.1 動画コーデック

| コーデック | Decode | Encode | HW Decode | HW Encode | ライセンス |
|-----------|--------|--------|-----------|-----------|-----------|
| H.264 | ✓ | △(HW専用) | VideoToolbox/D3D11VA/QSV/NVDEC | VideoToolbox/NVENC/QSV/AMF | LGPL(decode) |
| HEVC | ✓ | △(HW専用) | VideoToolbox/D3D11VA/QSV/NVDEC | VideoToolbox/NVENC/QSV/AMF | LGPL(decode) |
| ProRes | ✓ | ✓(prores_ks) | VideoToolbox | (VideoToolbox*) | LGPL |
| VP8 | ✓ | ✓(libvpx) | - | - | LGPL |
| VP9 | ✓ | ✓(libvpx-vp9) | D3D11VA/QSV/NVDEC | - | LGPL |
| AV1 | ✓ | ✓(libaom-av1) | D3D11VA/QSV/NVDEC | NVENC/QSV/AMF | LGPL |
| MPEG-2 | ✓ | ✓ | D3D11VA/QSV | - | LGPL |
| MPEG-4 | ✓ | ✓ | - | - | LGPL |
| WMV3/VC-1 | ✓ | △ | D3D11VA | - | LGPL |
| MJPEG | ✓ | ✓ | - | - | LGPL |

> △: 制限あり　* ProResのVideoToolboxエンコードはFFmpegでは未実装（将来対応）

### 6.2 音声コーデック

| コーデック | Decode | Encode | エンコーダ名 | ライセンス |
|-----------|--------|--------|------------|-----------|
| PCM (全種) | ✓ | ✓ | `pcm_*` | LGPL |
| AAC | ✓ | ✓ | `aac` (native) | LGPL |
| MP3 | ✓ | ✓ | `libmp3lame` | LGPL ✓ |
| Opus | ✓ | ✓ | `libopus` | BSD |
| FLAC | ✓ | ✓ | `flac` | LGPL |
| Vorbis | ✓ | ✓ | `libvorbis` | BSD |
| ALAC | ✓ | ✓ | `alac` (native) | LGPL |
| AC-3 | ✓ | ✓ | `ac3` | LGPL |

---

## 7. 実装リスクと対策

| リスク | 症状 | 対策 |
|-------|------|------|
| **長GOP素材** | シークが遅い (最大5秒) | GOPサイズを把握しキャッシュ充実化 |
| **破損ファイル** | `av_read_frame` エラー | エラーを `PbveError::IoError` で返し上位に通知 |
| **VFR素材** | 再生速度がおかしい | `avg_frame_rate` でVFR検出、PTSベース管理徹底 |
| **高チャンネルPCM** | 64ch対応時のメモリ増大 | AVChannelLayout対応、平面形式で処理 |
| **HW初期化失敗** | デバイスなし/ドライバ問題 | SWフォールバック自動切替 |
| **ProRes HWエンコード** | VideoToolboxエンコーダなし | `prores_ks` SWエンコーダで対応 |
| **H.264 SWエンコード** | libx264=GPLのため使用不可 | HWエンコーダ必須（HW非対応環境では非対応を通知） |
| **ffmpegバージョン差** | AVChannelLayout新旧API差 | バージョン分岐 (`LIBAVUTIL_VERSION_MAJOR`) |
| **PTS不正値** | `AV_NOPTS_VALUE` (INT64_MIN) | sanitizePts()で0に補正 |
