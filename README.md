# pbVideoEngine

Windows 10+ / macOS Apple Silicon M1+ 対応の C++17 動画・音声エンジン。
**FFmpeg 完全非依存** — OS ネイティブ API のみで動作。

---

## 特徴

- **FFmpeg ゼロ依存**: macOS = VideoToolbox + AVFoundation + AudioToolbox、Windows = Media Foundation MFT
- **LGPL フリー構成**: 商用利用可能（サードパーティライセンス義務なし）
- **HW アクセラレーション優先**: macOS = VideoToolbox (Apple Silicon HW)、Windows = D3D11VA / MFT
- **HW 失敗時は SW 自動フォールバック**: `allowHwFallback = true` がデフォルト
- **PTS ベースタイムライン**: フレーム番号管理禁止。常に PTS + time_base で管理
- **Audio マスタークロック**: 動画は音声タイムラインに追従
- **Mac/Win 完全共通 API**: 単一ヘッダ `pbVideoEngine.h` で両プラットフォーム対応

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
| **ProRes デコード** | VideoToolbox (HW) | - |
| **ProRes エンコード** | VideoToolbox (HW) — Proxy/LT/422/HQ/4444 | - |
| **AAC デコード** | AudioToolbox | Media Foundation |
| **AAC エンコード** | AudioToolbox | Media Foundation |
| **PCM/WAV デコード** | パススルー | パススルー |
| **PCM/WAV エンコード** | パススルー | パススルー |
| **MP4 / MOV Mux** | AVAssetWriter | IMFSinkWriter |
| **PTS シーク** | 対応 | 対応 |
| **サムネイル生成** | 対応（バイリニア補間） | 対応（バイリニア補間） |
| **スロー再生** | 対応 | 対応 |
| **CFR 変換** | 対応 | 対応 |
| **テロップ挿入** | 対応（簡易版） | 対応（簡易版） |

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

### macOS 専用: ProRes HQ でエクスポート

```cpp
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mov";
profile.video.codec = pbve::VideoCodec::ProRes;
profile.video.proResProfile = pbve::ProResProfile::HQ;
profile.audio.codec = pbve::AudioCodec::PCM_S16LE;  // WAV 形式の音声
engine.exportRangeSeconds(0.0, 30.0, profile);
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
| **HW 優先・SW 自動フォールバック** | `allowHwFallback = true` がデフォルト |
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

## ドキュメント

- [`docs/API_Reference.md`](docs/API_Reference.md) — 詳細 API リファレンス
- [`docs/DesignDocument.md`](docs/DesignDocument.md) — 設計書（詳細設計・アーキテクチャ）
- [`docs/LibraryComparison.md`](docs/LibraryComparison.md) — バックエンドライブラリ比較表

---

## 既知の制限事項

- **WMV / VC-1 / VP9 等**: NativeOnly 構成では非対応
- **60ch 超の音声**: 未テスト
- **テロップ挿入**: drawtext の完全な位置合わせは未対応
- **Windows ProRes**: Media Foundation は ProRes 非対応（macOS 専用）

---

## ライセンス

本ライブラリは OS ネイティブ API のみを使用するため、FFmpeg や他のサードパーティライブラリを同梱しません。
商用製品への組み込みにあたって追加のライセンス義務は発生しません。
