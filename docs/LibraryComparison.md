# pbVideoEngine バックエンド選定理由・ライブラリ比較

調査日: 2026-02-23
対象: OS ネイティブ API vs FFmpeg vs GStreamer vs libVLC

---

## 概要

pbVideoEngine は **OS ネイティブ API 専用構成（NativeOnly）** を採用しています。
本文書では、主要なバックエンドライブラリを比較し、ネイティブ API 採用の根拠を記録します。

---

## 1. 比較対象ライブラリ

| ライブラリ | バージョン (2026年2月) | ライセンス | 概要 |
|---|---|---|---|
| **OS Native (VideoToolbox / Media Foundation)** | macOS 13+ / Windows 10+ | OS標準（ライセンスフリー） | Apple・Microsoft 製 HW コーデック API |
| **FFmpeg (libav*)** | 8.0.x (2025) | LGPL-2.1+ (条件付) | 汎用動画処理ライブラリ。最も広く使われる |
| **GStreamer** | 1.26.x (2025.12) | LGPL-2.1+ | パイプライン型フレームワーク |
| **libVLC** | 3.0.x / 4.0-dev | LGPL-2.1+ | VLC プレーヤーの組み込みAPI |

---

## 2. 詳細比較表

### 2.1 基本属性

| 項目 | OS Native | FFmpeg | GStreamer | libVLC |
|---|---|---|---|---|
| **Win/Mac 共通 API** | ○ (pbVideoEngine が吸収) | ○ | ○ | ○ |
| **追加バイナリ配布** | **不要** | 必要 (DLL/dylib) | 必要 | 必要 |
| **ライセンス義務** | **なし** | LGPL 動的リンク義務 | LGPL | LGPL+GPL混在リスク |
| **macOS 対応** | ○ Apple Silicon HW | ○ | ○ | ○ |
| **Windows 対応** | ○ MFT HW | ○ | ○ | ○ |

### 2.2 HWアクセラレーション対応

| HW API | OS Native | FFmpeg | GStreamer | libVLC |
|---|---|---|---|---|
| VideoToolbox (macOS HW decode) | **○ ネイティブ** | ○ `-hwaccel videotoolbox` | ○ `vtdec` | ○ (内部) |
| ProRes HW decode (Apple Silicon) | **○ ネイティブ** | ○ | ○ `vtdec` | ○ |
| ProRes HW encode | **○ VTCompressionSession** | **△ エンコーダ制限あり** | ○ `vtenc_prores` | ✗ |
| Media Foundation (Windows HW) | **○ ネイティブ** | ○ `-hwaccel d3d11va` | ○ | ○ |
| H.264 HW encode (Windows) | **○ MFT** | ○ `h264_nvenc` 等 | ○ | ✗ |
| HEVC HW encode (Windows) | **○ MFT** | ○ `hevc_nvenc` 等 | ○ | ✗ |
| SWフォールバック | **○ 自動** | △ 手動実装必要 | ○ 自動 | ○ 自動 |

### 2.3 コーデック対応（NativeOnly構成での範囲）

| コーデック | OS Native (NativeOnly) | FFmpeg | GStreamer | libVLC |
|---|---|---|---|---|
| H.264 decode/encode | **○** | ○ | ○ | ○ |
| HEVC decode/encode | **○** | ○ | ○ | ○ |
| ProRes decode/encode (macOS) | **○** | △ | ○ | △ |
| AAC decode/encode | **○** | ○ | ○ | ○ |
| PCM/WAV | **○ パススルー** | ○ | ○ | ○ |
| VP9 | ✗ | ○ | ○ | ○ |
| AV1 | ✗ | ○ | ○ | ✗ |
| MP3 encode | ✗ | ○ (LGPL条件付) | ○ | △ |
| FLAC | ✗ | ○ | ○ | ○ |

> NativeOnly 構成は対応コーデック範囲が FFmpeg より狭いが、商用製品における H.264/HEVC/ProRes+AAC の用途であれば十分。

### 2.4 編集・タイムライン用途適性

| 機能 | OS Native (pbVideoEngine) | FFmpeg | GStreamer | libVLC |
|---|---|---|---|---|
| PTSベース管理 | **○** | ○ | ○ | △ |
| フレーム番号API (CFR) | **○ 新実装** | ○ | ○ | ✗ |
| SMPTEタイムコード | **○ 新実装** | △ (手動実装) | △ | ✗ |
| GOP跨ぎシーク | **○ SeekPlanner** | ○ `AVSEEK_FLAG_BACKWARD` | ○ | △ |
| VFR対応 | **○** | ○ | △ | △ |
| CFR変換 | **○** | ○ `fps filter` | ○ `videorate` | ✗ |
| スロー再生 | **○** | ○ `setpts` | ○ | △ |
| 音声ピーク取得 (DAW) | **○ getAudioPeaks** | △ (手動実装) | △ | ✗ |
| マルチストリーム音声選択 | **○** | ○ | ○ | ○ |
| サムネイル生成 | **○** | ○ | ○ | ○ |
| スレッドセーフ公開API | **○ recursive_mutex** | △ (手動管理) | ○ | △ |
| Audioマスタークロック | **○ 組み込み** | △ (手動実装) | ○ | ○ |

### 2.5 商用利用・ライセンスリスク

| 評価項目 | OS Native | FFmpeg | GStreamer | libVLC |
|---|---|---|---|---|
| **商用利用ライセンス義務** | **なし** | LGPL 動的リンク必須 | LGPL | LGPL + GPL混在 |
| **追加バイナリ配布** | **不要** | DLL/dylib 必要 | 複数 .so 必要 | 大量 .dll 必要 |
| **GPL 汚染リスク** | **なし** | プラグイン依存 (中) | プラグイン依存 (中) | **高** |
| **静的リンク** | 不要 | **動的リンク必須** | 要確認 | 非推奨 |
| **App Store 審査** | **問題なし** | 要注意 (GPL混入) | 要注意 | **困難** |
| **Windows Store 提出** | **問題なし** | 要注意 | 要注意 | 困難 |

---

## 3. なぜ OS ネイティブ API を選択したか

### 3.1 商用製品への組み込みリスク最小化

FFmpeg・GStreamer・libVLC はいずれも LGPL ライセンスであり、**動的リンク**が要求されます（静的リンクは LGPL 義務を強化させる）。

OS ネイティブ API は Apple・Microsoft が提供する OS 標準機能であり、ライセンス上の追加義務が一切発生しません。

### 3.2 配布の簡素化

FFmpeg を使用する場合、`libavcodec`, `libavformat`, `libswresample` 等の DLL/dylib を製品と共に配布する必要があります。
OS ネイティブ API は OS に内蔵されており、追加バイナリは不要です。

### 3.3 App Store / Microsoft Store 対応

App Store のガイドラインでは GPL 系ライブラリの同梱に制限があります。
OS ネイティブ API のみを使用することで、審査上の問題を完全に排除できます。

### 3.4 Apple Silicon 最適化

VideoToolbox は Apple Silicon (M1/M2/M3) に最適化された HW コーデック API です。
FFmpeg から VideoToolbox を使う場合より、ネイティブで直接呼び出す方が:
- 初期化オーバーヘッドが少ない
- メモリコピーが少ない（CVPixelBuffer の直接操作）
- ProRes HW エンコードが確実に動作する

### 3.5 Windows Media Foundation の安定性

Windows 10 以降の Media Foundation は Microsoft が積極的にメンテナンスしており、
H.264/HEVC のハードウェアエンコード/デコードが安定して動作します。

---

## 4. OS Native の限界と対処

### 4.1 対応コーデック範囲が狭い

**限界:** VP9, AV1, FLAC, Opus 等は NativeOnly では未対応。

**対処:** 現在の用途（DAW・プロ動画編集ソフト向け）では H.264/HEVC/ProRes+AAC/PCM が主要フォーマットであり、実用上問題なし。将来的に FFmpeg バックエンドを追加できる設計（`BackendPolicy::FfmpegOnly` を予約済み）。

### 4.2 WMV/VC-1 等の旧フォーマット

**限界:** WMV3/VC-1 は NativeOnly では非対応。

**対処:** プロ動画編集の現場では旧フォーマットのプロジェクトは少なく、H.264 に変換されていることがほとんど。

### 4.3 高度なフィルタ処理

**限界:** libavfilter ほどの多様なフィルタは提供できない（`drawtext` 等は簡易実装）。

**対処:** コア機能（CFR変換・スロー再生・テロップ挿入）は実装済み。本格的な VFX は別のコンポジットエンジンと組み合わせることを想定。

---

## 5. 採用可否まとめ

| バックエンド | Win/Mac共通 | HW対応 | 商用安全 | 追加配布不要 | DAW品質 | **pbVideoEngine採用** |
|---|---|---|---|---|---|---|
| **OS Native (VideoToolbox/MF)** | ○ | ○ | **◎** | **◎** | ○ | **◎ 採用** |
| FFmpeg (libav*) | ○ | ○ | △ | ✗ | △ | △ バックエンド予約 |
| GStreamer | ○ | ○ | △ | ✗ | ○ | ✗ 除外 |
| libVLC | ○ | ○ | ✗ | ✗ | ✗ | ✗ 除外 |

---

## 6. 参考情報

| 項目 | 情報 |
|---|---|
| VideoToolbox 公式ドキュメント | https://developer.apple.com/documentation/videotoolbox |
| Media Foundation 公式ドキュメント | https://learn.microsoft.com/en-us/windows/win32/medfound/microsoft-media-foundation-sdk |
| FFmpeg LGPL ガイドライン | https://ffmpeg.org/legal.html |
| SMPTE タイムコード規格 | SMPTE ST 12-1:2014 |

---
