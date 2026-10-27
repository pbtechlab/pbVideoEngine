# pbVideoEngine

[English README is here](README.md)

Windows 10+ / macOS Apple Silicon M1+ 対応の C++17 動画・音声エンジン。
**FFmpeg 完全非依存** — OS ネイティブ API のみで動作。

---

## 特徴

- **Windowsのコンテナ読み込みとシーク**: WMV3/VC-1の初期化に必要なネイティブ圧縮メディア型を保持し、D3Dで受け付けない型はソフトウェアで再試行。パケットのDTSとHDR伝達特性を保持し、選択した各トラックをそれぞれ終端まで読み込みます。シーク時はトラックを再選択し、保留パケットを初期化します。
- **時間制約のあるWindowsエンコード**: `VideoEncodeSettings::lowLatency = true` で低遅延とBフレーム並べ替え遅延の抑制を要求できます。既定値は `false`。`VideoStreamInfo::nativeMediaType` は任意のWindows `IMFMediaType`を共有所有で保持します。この公開構造体の変更後は、アプリとDLLを両方再ビルドしてください。

- **FFmpeg ゼロ依存**: macOS = VideoToolbox + AVFoundation + AudioToolbox、Windows = Media Foundation MFT
- **LGPL フリー構成**: 商用利用可能（サードパーティライセンス義務なし）
- **HW アクセラレーション優先**: macOS = VideoToolbox (Apple Silicon HW)、Windows = D3D11VA / MFT
- **HW 失敗時は SW 自動フォールバック**: `VideoEncodeSettings::allowHwFallback = true` がデフォルト。`VideoDecoder::init()` の `priority` パラメータで HW/SW を明示選択可能
- **PTS ベースタイムライン**: フレーム番号管理禁止。常に PTS + time_base で管理
- **Audio マスタークロック**: 動画は音声タイムラインに追従
- **音声タイムスタンプのサンプル精度（Windows）**: Media Foundation は MP4 のエディットリストで負の時刻になる AAC 先頭（プライミング）パケットを 0 として返すため、開いた直後／シーク直後の最初の音声パケットを次のパケットまで保留し、本来の時刻へ戻す。これでデコードした音声が映像とサンプル単位で揃う。100ns ↔ PTS の変換は四捨五入（1024 サンプルが 1023 にならない）
- **Mac/Win 完全共通 API**: 単一ヘッダ `pbVideoEngine.h` で両プラットフォーム対応
- **正確シーク**: `seekToPtsAccurate()` / `seekToSecondsAccurate()` によるキーフレーム + GOP 内順次デコードでフレーム単位の精度を実現
- **色空間変換・HDR→SDR トーンマッピング**: `setColorSpaceConversion()` で HDR(PQ/HLG) → SDR BT.709 変換（Reinhard トーンマッピング）をサポート
- **10bit パイプライン**: P010LE（HW 10bit デコード出力）に対応。サムネイル・コンポジット・フィルタグラフでの自動変換
- **マルチトラック音声ミキサー**: `setAudioTrackMixSettings()` / `mixAudioTracksAtPts()` でトラックごとのボリューム・パン・ミュート・ソロを設定可能（出力: FLTP 32bit float 平面形式）
- **DAW特化型API (フェーズ1)**: サンプルレベルタイムライン・WSOLA タイムストレッチ・スクラブ最適化・同期精度制御・映像オフセット補正
- **Premiere クラス編集エンジン (フェーズ2)**: マルチトラック EditTimeline・CPU コンポジター（8種ブレンドモード）・キーフレームアニメーション・Undo/Redo・FCPXML/EDL エクスポート・プロキシメディア
- **Metal GPU コンポジタ（macOS）**: `enableGpuCompositor()` で Metal コンポジタを有効化。NV12→MTLTexture ゼロコピー + リアルタイム 4K 合成
- **プレビュー品質スケール**: `setPreviewQuality()` / `setPreviewScale()` で 4K 高負荷時に解像度を下げてプレビューを維持（Full / Half / Quarter / Thumbnail）
- **エクスポートのキャンセル**: `ExportProfile::cancelRequested`（`std::atomic<bool>*`）により `exportRange()` / `exportTimeline()` をフレーム単位で安全に中断可能（未設定時は影響なし、既存コードと完全後方互換）

---

## 対応プラットフォーム

| プラットフォーム | OS | CPU | HW アクセラ |
|---|---|---|---|
| macOS | macOS 13+ (Ventura 以降) | Apple Silicon M1+ | VideoToolbox |
| Windows | Windows 10 / 11 (64bit) | x64 | Media Foundation / D3D11VA |

---

## 対応コーデック

| 機能 | macOS | Windows |
|---|---|---|
| **H.264 デコード** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.264 エンコード** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.265/HEVC デコード** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.265/HEVC エンコード** | VideoToolbox (HW) | Media Foundation (HW) |
| **WMV3 デコード** | - | Media Foundation (HW/SW) |
| **WMV3 エンコード** | - | Media Foundation (HW/SW) |
| **VC-1 デコード** | - | Media Foundation (HW/SW) |
| **ProRes デコード** | VideoToolbox (HW) | - |
| **ProRes エンコード** | VideoToolbox (HW) — Proxy/LT/422/HQ/4444 | - |
| **AAC デコード** | AudioToolbox | Media Foundation |
| **AAC エンコード** | AudioToolbox | Media Foundation |
| **PCM/WAV デコード** | パススルー | パススルー |
| **PCM/WAV エンコード** | パススルー | パススルー |
| **MP4 / MOV Mux** | AVAssetWriter | IMFSinkWriter |
| **PTS シーク** | 対応 | 対応 |
| **正確シーク（GOP内順次デコード）** | 対応 | 対応 |
| **サムネイル生成** | 対応（バイリニア補間） | 対応（バイリニア補間） |
| **スロー再生** | 対応 | 対応 |
| **CFR 変換** | 対応 | 対応 |
| **テロップ挿入** | 対応（簡易版） | 対応（簡易版） |
| **色空間変換・HDR→SDR トーンマッピング** | 対応（Reinhard） | 対応（Reinhard） |
| **10bit パイプライン（P010LE）** | 対応（VideoToolbox HW出力） | 対応（Media Foundation HW出力） |
| **マルチトラック音声ミキサー** | 対応（ボリューム/パン/ミュート/ソロ） | 対応（ボリューム/パン/ミュート/ソロ） |

---

## BackendPolicy

| Policy | 説明 |
|---|---|
| `Auto` | OS ネイティブを優先（デフォルト） |
| `NativeOnly` | OS ネイティブ実装のみ使用（推奨） |
| `FfmpegOnly` | 予約（現バージョンでは使用不可） |

> 現在のビルドは **NativeOnly** 専用です。FFmpeg は一切リンクされません。

---

## ビルド

### macOS (Apple Silicon)

```bash
mkdir -p build/mac && cd build/mac
cmake ../.. -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build . --parallel
ctest --output-on-failure
```

### Windows (MSVC 2022)

```cmd
platform\windows\build_windows.bat Release
```

または手動:

```cmd
mkdir build\windows && cd build\windows
cmake ..\.. -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build . --config Release --parallel
ctest -C Release --output-on-failure
```

---

## 使い方

### 基本: 動画を開いてデコード

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;

// ログコールバック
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

### エクスポート: H.264 + AAC で 0〜10 秒を切り出し

```cpp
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

### エクスポートの途中キャンセル

`ExportProfile::cancelRequested` には呼び出し側が所有する `std::atomic<bool>*` を設定します。
別スレッド（例: UIの「キャンセル」ボタン）からこれを `true` にすると、`exportRange()` /
`exportTimeline()` がフレーム単位でこのフラグを監視し、`true` を検知した時点で出力を
finalize せず（`moov`/box の確定処理を実行せず）安全に中断します。呼び出しは `false` を返し、
`getLastError()` は `PbveError::ExportCancelled` を返すため、通常の失敗とキャンセルを区別できます。
デフォルトの `nullptr` のままにしておけばこの挙動は一切発生せず、既存コードはそのまま動作します
（完全後方互換）。中断時に残る可能性のある部分出力ファイルの削除は呼び出し側の責務であり、
`std::atomic<bool>` はエクスポート呼び出しが完了するまで呼び出し側が生存を保証する必要があります。

```cpp
#include <atomic>
#include <cstdio>
#include <thread>

std::atomic<bool> cancelFlag{false};

pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
profile.cancelRequested = &cancelFlag;  // nullptr のままならキャンセル不可（従来動作）

// 別スレッドからキャンセルを要求（例: UIで「キャンセル」ボタンが押された時）
std::thread cancelButtonThread([&] {
    // ... ユーザーのキャンセル操作を待つ ...
    cancelFlag.store(true);
});

bool ok = engine.exportRange(0, pbve::secondsToPts(60.0, vs.timeBase), profile);
if (!ok && engine.getLastError() == pbve::PbveError::ExportCancelled) {
    std::cout << "エクスポートはユーザーによりキャンセルされました\n";
    std::remove(profile.outputPath.c_str());  // 部分出力ファイルが残っていれば削除
}
cancelButtonThread.join();
```

同じ `profile.cancelRequested` フラグで `exportTimeline()` / `exportTimelineRange()` もキャンセルできます。

### 編集タイムラインの区間をエクスポート（複数ソース・空白は黒）

`exportTimelineRange()` は `EditTimeline` の `[startPts, endPts)` を 1 本の動画に書き出します。
区間を出力フレームレートで走査し、各出力フレームにその時刻で最前面（トラックの `zOrder` が最大）の
クリップのフレームを配置します。クリップは別々のソースファイルでよく、**クリップの無い時刻は黒フレーム**
になります。エンジン自身でファイルを開いておく必要はありません（各ソースは内部で開きます）。

- **解像度**: `profile.video.width/height`。`0` なら区間内で最初のクリップのソース寸法。寸法の異なる
  ソースはアスペクト比を保って拡縮し、余白は黒。
- **フレームレート**: `profile.video.frameRate`。未指定なら最初のクリップのソースのレート。
- **音声**: `profile.externalAudioData` を区間先頭から始まる音声として mux（空なら音声なし）。
- **カット**: 表示クリップが切り替わるたび（黒との出入りを含む）に IDR キーフレームを強制するため、
  カット後に前のショットの残像が残りません。

```cpp
pbve::EditTimeline tl;
const pbve::TimeBase tb{1, 1000000};           // マイクロ秒
tl.setTimeBase(tb);
const pbve::TrackId v1 = tl.addTrack("V1");

pbve::Clip a;
a.source.filePath = "a.mp4";
a.source.videoStreamIndex = 0;
a.timeBase = tb;
a.timelineStartPts = 500000;                   // 0.5 秒に配置
a.sourceInPts = 1000000;                        // a.mp4 の 1.0 秒から
a.sourceOutPts = 3000000;                       // 3.0 秒まで
tl.addClip(v1, a);
// 他のファイルのクリップも同様に追加 ...

pbve::ExportProfile profile;
profile.outputPath = "out.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.video.frameRate = {30, 1};

pbve::pbVideoEngine engine;
engine.exportTimelineRange(tl, 0, 6500000, profile);  // 0〜6.5 秒。空白は黒
```

- **不透明度・フェード**: クリップの不透明度（`Clip::opacity`、または各フレーム時刻で評価する
  `ClipProperty::Opacity` キーフレーム）を黒に対して適用します。0→1 のキーフレームで黒からの
  フェードイン、1→0 で黒へのフェードアウトになります。
- **重ね画像（テロップ・ロゴ）**: `profile.overlayProvider` を設定します。出力フレームごとに
  タイムライン時刻と出力解像度を渡して呼ばれるので、`OverlayImage`（RGBA・ストレートアルファ・
  左上座標）を埋めて `true` を返すと、そのフレームの最前面にアルファブレンドされます。
  クリップの合成と暗転の後に描くため、黒の区間にも載ります。

```cpp
profile.overlayProvider = [](double t, int w, int h, pbve::OverlayImage& out) {
    if (t < 1.0 || t >= 3.0) return false;          // 1〜3 秒だけ表示
    out.x = w / 4; out.y = h * 3 / 4;
    out.width = w / 2; out.height = h / 10;
    out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4, 0);
    for (size_t i = 0; i < out.rgba.size(); i += 4) {  // 半透明の白い帯
        out.rgba[i] = out.rgba[i + 1] = out.rgba[i + 2] = 255;
        out.rgba[i + 3] = 128;
    }
    return true;
};
```

`exportTimeline()` はミュートされていない全クリップが占める区間に対して同じ処理を行います。

Windows の品質ベース符号化（`video.bitrate = 0`・`video.crf`）は、Media Foundation の品質レート制御
（CRF を `AVEncCommonQuality` へ写像）を実際に使うようになりました。品質モード非対応のエンコーダ向けに、
解像度・フレームレート・CRF から見積もった平均ビットレートも併せて設定します。以前は常に 4Mbps で
符号化しており、フェードの明るさが遅れて追従したり、カット後に残像が残ったりしていました。
ファイル末尾付近への正確シーク（`seekToPtsAccurate`）は、デコーダが抱えている末尾のフレームを
すべて取り出すようになり、手前のフレームを返さなくなりました。
`VideoEncoder::forceKeyframeAtPts()` は、その PTS のフレームで OS エンコーダへ実際に IDR を要求する
ようになりました（Media Foundation: `CODECAPI_AVEncVideoForceKeyFrame`）。

### macOS 専用: ProRes HQ でエクスポート

```cpp
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mov";
profile.video.codec = pbve::VideoCodec::ProRes;
profile.video.proResProfile = pbve::ProResProfile::HQ;
profile.audio.codec = pbve::AudioCodec::PCM_S16LE;  // WAV 形式の音声
engine.exportRangeSeconds(0.0, 30.0, profile);
```

### Windows 専用: WMV3 / VC-1 ファイルをデコード

Windows では WMV3 (Windows Media Video 9) および VC-1 の入力ファイルを Media Foundation MFT でデコードできます。
エンジンが `MFTEnumEx` で利用可能なデコーダーを自動選択します。

```cpp
// Windows: WMV3 (.wmv) ファイルをデコードして H.264 にトランスコード
pbve::pbVideoEngine engine;
engine.open("C:/path/to/video.wmv");  // WMV3 または VC-1 を自動検出

auto info = engine.getStreamInfo();
std::cout << "Codec: " << info.videoStreams[0].codecName << "\n";  // "wmv3" 等

pbve::ExportProfile profile;
profile.outputPath = "C:/output/converted.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
engine.exportRangeSeconds(0.0, info.durationSec, profile);
```

### HW/SW フォールバック制御

```cpp
// HW を強制使用（失敗時にエラーとする場合）
pbve::ExportProfile profile;
profile.video.preferredHwAccel = pbve::HwAccelType::D3D11VA;  // Windows HW優先
profile.video.allowHwFallback  = false;  // HW失敗時は SW に移行しない
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
engine.exportRangeSeconds(0.0, 10.0, profile);

// デコーダーの HW/SW 優先順を明示指定（低レベルAPI）
pbve::VideoDecoder decoder;
std::vector<pbve::HwAccelType> priority = {
    pbve::HwAccelType::VideoToolbox,  // macOS: HW 優先
    pbve::HwAccelType::None           // 失敗時は SW にフォールバック
};
decoder.init(info.videoStreams[0], &hwAccelMgr, priority);
```

### サムネイル生成

```cpp
auto thumb = engine.generateThumbnailAtSeconds(5.0, 320, 180);
// thumb.rgbaData: RGBA 8bit ピクセルデータ（320 x 180）
```

---

## 設計原則

| 原則 | 内容 |
|---|---|
| **フレーム番号管理禁止** | 全タイムライン操作は PTS + time_base |
| **Audio マスタークロック** | 動画は音声 PTS に追従して表示タイミングを決定 |
| **HW 優先・SW 自動フォールバック** | `VideoEncodeSettings::allowHwFallback = true` がデフォルト。HW初期化失敗時は SW に自動移行 |
| **PImpl パターン** | 公開ヘッダに実装依存を露出しない（ABI 安定） |
| **FFmpeg ゼロ** | OS API のみ使用。追加バイナリ配布義務なし |

---

## プロジェクト構成

```
pbVideoEngine/
├── include/pbVideoEngine/        # 公開ヘッダ（インストール対象）
│   ├── pbVideoEngine.h           # メイン API（Mac/Win 共通）
│   ├── Types.h                   # 共通型定義
│   ├── NativeCodecProvider.h     # OSネイティブプロバイダ抽象化
│   ├── SeekPlanner.h
│   └── HwAccelManager.h
├── src/
│   ├── core/                     # エンジン本体・Demuxer
│   ├── codec/                    # Encoder・Decoder・Muxer・NativeCodecProvider
│   ├── audio/                    # AudioProcessor
│   ├── filter/                   # FilterGraph（CFR変換・スロー再生）
│   ├── timeline/                 # TimelineController・SeekPlanner・FrameCache
│   ├── hwaccel/                  # HwAccelManager
│   └── providers/
│       ├── mac/                  # macOS: VideoToolboxProvider.cpp
│       └── win/                  # Windows: MediaFoundationProvider.cpp, WinUtils.cpp
├── platform/
│   ├── mac/                      # PlatformMac.cmake
│   └── windows/                  # PlatformWindows.cmake + build_windows.bat
├── build/
│   ├── mac/                      # macOS ビルド出力（git 管理外）
│   └── windows/                  # Windows ビルド出力（git 管理外）
├── docs/
│   ├── API_Reference.md
│   ├── DesignDocument.md
│   └── LibraryComparison.md
└── tests/
    ├── test_basic.cpp
    └── test_seek_regression.cpp
```


---

## DAW・編集エンジン機能

### フェーズ1: DAW特化型API

| 機能 | API | 説明 |
|---|---|---|
| サンプルレベルタイムライン | `getTotalSamples()` / `ptsToSample()` / `sampleToPts()` | 音声サンプル精度のタイムライン操作 |
| サンプル単位デコード | `decodeAudioAtSample()` / `seekToSample()` | 指定サンプル位置への即時アクセス |
| 同期精度制御 | `setSyncTolerance()` / `getSyncTolerance()` | AV同期許容誤差（デフォルト5ms）を可変設定 |
| スクラブ最適化 | `setPreloadAheadFrames()` / `setPreloadBehindFrames()` | 順/逆方向スクラブ向け先読みキャッシュ |
| ノンブロッキングフレーム取得 | `peekFrame()` | キャッシュヒット時ゼロレイテンシ取得 |
| WSOLAタイムストレッチ | `setAudioTimeStretch(ratio, preservePitch)` | ピッチ保持対応の可変速再生 |
| 映像オフセット補正 | `setVideoOffsetSamples()` / `getVideoOffsetSamples()` | 音声基準でサンプル精度のAV補正 |

### フェーズ2: Premiereクラス編集エンジン

| 機能 | API / クラス | 説明 |
|---|---|---|
| マルチトラック編集タイムライン | `EditTimeline` — `addTrack()` / `addClip()` / `trimClipIn()` / `splitClip()` | Track/Clip CRUD・トリム・分割 |
| CPUコンポジター | `CompositorEngine` — `composite()` / `applyTransition()` | 8種ブレンドモード / クロスフェード等トランジション |
| キーフレームアニメーション | `KeyframeEngine` — `addKeyframe()` / `evaluate()` | Linear / Bezier / Hold / EaseIn / EaseOut |
| Undo/Redo | `EditHistory` — `undo()` / `redo()` | Commandパターンによる操作履歴管理 |
| FCPXML/EDLエクスポート | `exportFcpXml()` / `exportEdl()` | FCPXML v1.10 / CMX3600 EDL形式 |
| タイムラインエクスポート | `exportTimeline()` / `exportTimelineRange()` | 複数ソースのクリップを合成して 1 本の H.264/HEVC + AAC に出力。空白は黒 |
| プロキシメディア | `registerProxyMedia()` / `setUseProxyMedia()` | 低解像度プロキシで編集応答性を向上 |

---

## ドキュメント

- [`docs/API_Reference.md`](docs/API_Reference.md) — 詳細 API リファレンス
- [`docs/DesignDocument.md`](docs/DesignDocument.md) — 設計書（詳細設計・アーキテクチャ）
- [`docs/LibraryComparison.md`](docs/LibraryComparison.md) — バックエンドライブラリ比較表

---

## 既知の制限事項

- **VP9 / AV1 等**: NativeOnly 構成では非対応
- **60ch 超の音声**: 未テスト
- **テロップ挿入**: drawtext の完全な位置合わせは未対応
- **Windows ProRes**: Media Foundation は ProRes 非対応（macOS 専用）

---

## ライセンス

本ライブラリは OS ネイティブ API のみを使用するため、FFmpeg や他のサードパーティライブラリを同梱しません。
商用製品への組み込みにあたって追加のライセンス義務は発生しません。

---

## コーデック特許について

pbVideoEngine はコーデック実装を内包せず、OS 組み込みのコーデック実装（macOS: VideoToolbox / Windows: Media Foundation）を呼び出すのみです。

| プラットフォーム | 利用するコーデック実装 | 特許ライセンス |
|------|------|------|
| macOS | Apple VideoToolbox | macOS/iOS 使用許諾に含まれる |
| Windows | Microsoft Media Foundation | Windows 使用許諾に含まれる |

H.264 / HEVC / AAC 等の特許ライセンスについては、各 OS ベンダーの使用許諾条件が適用されます。
商用製品への組み込みを検討する際は、法務部門にご確認ください。
