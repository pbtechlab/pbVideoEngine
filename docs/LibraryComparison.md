# pbVideoEngine バックエンドライブラリ調査・比較報告書

調査日: 2026-02-19
調査方法: WebSearch（最新情報）+ FFmpeg公式ドキュメント参照

---

## 1. ライブラリ比較表

### 1-1. 基本属性

| 項目 | GStreamer | FFmpeg (libav*) | libVLC | Vulkan Video |
|------|-----------|-----------------|--------|--------------|
| **現行バージョン** | 1.26.x (2025.12) | 8.0.1 (2025) | 3.0.x / 4.0-dev | Vulkan 1.4.321 |
| **ライセンス(コア)** | LGPL-2.1+ | LGPL-2.1+ (条件付) | LGPL-2.1+ | Apache-2.0 |
| **Win/Mac 共通API** | YES | YES | YES | **NO** (macOS非対応) |
| **設計モデル** | パイプライン/プラグイン | ライブラリ群 | 組み込みプレーヤーAPI | GPUコマンドキュー |

### 1-2. HWアクセラレーション対応状況

| HW API | GStreamer | FFmpeg | libVLC | Vulkan Video |
|--------|-----------|--------|--------|--------------|
| VideoToolbox (macOS) | YES `vtdec/vtenc_*` | YES `-hwaccel videotoolbox` | YES (内部) | **NO** (MoltenVK未実装) |
| ProRes HW decode (M1+) | YES `vtdec` | YES `prores_videotoolbox` | YES | NO |
| ProRes HW encode | YES `vtenc_prores` | **制限あり (FFmpegにVideoToolboxエンコーダなし)** | NO | NO |
| D3D11VA (Windows) | YES | YES `-hwaccel d3d11va` | YES | YES (NVIDIA/AMD) |
| NVENC (Windows) | YES (nvcodec plugin) | YES `h264_nvenc` | NO | YES (NVIDIA) |
| QSV/Intel VPL | YES | YES `h264_qsv` | NO | NO |
| AMD AMF | YES | YES `h264_amf` | NO | YES (AMD beta) |
| SWフォールバック | YES (自動) | YES (手動実装必要) | YES (自動) | NO |

### 1-3. 編集用途適性

| 編集機能 | GStreamer (GES) | FFmpeg (libav*) | libVLC | Vulkan Video |
|---------|---------------|-----------------|--------|--------------|
| PTSベース管理 | YES (ナノ秒精度) | YES (time_base単位) | 部分的 | 対象外 |
| フレーム単位カット | YES (GES API) | YES (GOP考慮必要) | **NO** (不得意) | 対象外 |
| タイムライン制御 | YES (GESTimeline) | 要自作 | **NO** | 対象外 |
| VFR対応 | 部分的 (videorate要) | YES | 制限 | 対象外 |
| CFR変換 | YES (videorate) | YES (fps filter) | NO | 対象外 |
| スロー再生 | YES | YES (setpts) | 基本のみ | 対象外 |
| GOP跨ぎシーク | YES (accurate_seek) | YES (AVSEEK_FLAG_BACKWARD) | 部分的 | 対象外 |
| サムネイル生成 | YES | YES | YES | 対象外 |
| フィルターグラフ | YES | YES (libavfilter) | NO | 対象外 |

### 1-4. LGPL商用安全性

| 評価項目 | GStreamer | FFmpeg | libVLC | Vulkan Video |
|---------|-----------|--------|--------|--------------|
| コアライセンス | LGPL-2.1+ | LGPL-2.1+ | LGPL-2.1+ | Apache-2.0 |
| GPL汚染リスク | プラグイン依存 (中) | configureフラグ依存 (中) | プラグイン依存 (高) | なし |
| 静的リンク可否 | 要確認 | **動的リンク必須** | 要確認 | 自由 |
| 動的リンク推奨 | YES | **必須** | YES | N/A |

---

## 2. 採用可否まとめ

| ライブラリ | Win/Mac共通 | HW対応 | 編集適性 | LGPL安全 | **採用可否** |
|-----------|------------|-------|---------|---------|-----------|
| **FFmpeg (libav*)** | YES | 最良 | 高 (要実装) | 条件付OK | **主採用推奨** |
| **GStreamer (+GES)** | YES | 良 | 高 (GES) | OK | 補助/代替候補 |
| **libVLC** | YES | 中 | **低** | 条件付OK | **不採用** |
| **Vulkan Video** | **NO (macOS非対応)** | 中 (Win/Linuxのみ) | 対象外 | OK | **不採用** |

---

## 3. 採用ライブラリ: FFmpeg (libav*)

### 採用理由

1. **Win/Mac共通C APIが唯一の最適解**: VideoToolbox(macOS)とD3D11VA(Windows)を同一の`AVHWDeviceContext`設計パターンで扱える
2. **ProRes対応が最も信頼性が高い**: `prores_videotoolbox`でHWデコード確認済み、`prores_ks`でLGPL SWエンコード対応
3. **フレーム単位編集に必要な全プリミティブが揃っている**: `AVSEEK_FLAG_BACKWARD`、`setpts`、`fps`フィルタ等
4. **音声の全要件がLGPL構成で満たせる**: PCM全bit深度・AAC native・MP3(libmp3lame)・Opus・FLAC・Vorbis・ALAC
5. **「FFmpegをラップして共通APIを構築」という設計方針と直接合致**

### なぜGStreamerを主採用にしないか

- パイプラインモデルはフレーム単位の細粒度制御に対してFFmpeg直接APIより複雑
- ProRes encode: `vtenc_prores` はGStreamer Bad Plugins（安定性保証外）
- GES(タイムライン機能)は別途依存関係を追加する必要がある

### なぜlibVLCを不採用にするか

- フレーム単位カットが設計外（プレーヤー向けAPI）
- HWアクセラレーションAPIが非公式
- エンコードAPIが存在しない

### なぜVulkan Videoを不採用にするか

- **macOSで動作しない**: MoltenVKが`VK_KHR_video_decode_queue`を未実装（2025年時点で未解決issue #1337）
- ProRes/WMV非対応
- 採用事例が少なく完成度が低い

---

## 4. 最終推奨構成

```
pbVideoEngine
    ├── FFmpeg libavcodec   (コーデック)
    ├── FFmpeg libavformat  (コンテナ)
    ├── FFmpeg libavfilter  (フィルター)
    ├── FFmpeg libswresample (音声変換)
    ├── FFmpeg libswscale   (画像変換)
    │
    ├── [macOS] VideoToolbox (h264/hevc_videotoolbox via AVHWDeviceContext)
    └── [Windows] D3D11VA / NVENC / QSV / AMF (via AVHWDeviceContext)

LGPL動的リンク: --disable-gpl --disable-nonfree --enable-shared
```
