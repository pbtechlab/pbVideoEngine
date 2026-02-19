# pbVideoEngine

クロスプラットフォーム動画・音声エンコード/デコード/編集エンジン

## 対応プラットフォーム

| プラットフォーム | OS | CPU | HWアクセラ |
|---------------|----|----|-----------|
| macOS | 26+ | Apple Silicon M1+ | VideoToolbox |
| Windows | 10/11 (64bit) | x64 | D3D11VA / NVENC / QSV / AMF |

## ライセンス

**LGPL v2.1+ 安全構成（商用利用可能）**

- FFmpegを `--disable-gpl --disable-nonfree` で動的リンク
- 自社アプリはクローズドソース配布可能
- 詳細: `docs/DesignDocument.md` の「LGPL安全ビルド構成」セクション

> ⚠️ Homebrew の FFmpeg は `--enable-gpl` 構成のため商用利用不可。
> 純粋LGPL構成は `platform/mac/build_ffmpeg_lgpl.sh` でビルドしてください。

## 機能

### 動画
- デコード: H.264, HEVC, ProRes, VP8, VP9, AV1, MPEG-2, MPEG-4, WMV3, VC-1, MJPEG
- エンコード: ProRes(prores_ks), VP8/9(libvpx), AV1(libaom), H.264/HEVC(HW専用)
- HWデコード/エンコード自動選択・SWフォールバック
- 1フレーム単位の正確なカット（GOP跨ぎ対応）
- スロー再生（setpts フィルタ）
- VFR素材対応 / CFR変換
- サムネイル生成
- テロップ挿入（drawtext フィルタ）

### 音声
- PCM: 1〜64ch, 8/16/24/32bit int, 32/64bit float
- サンプルレート: 22.05kHz〜192kHz
- コーデック: AAC(native), MP3(libmp3lame), Opus, FLAC, Vorbis, ALAC
- サンプルレート変換、ビット深度変換、チャンネルリマップ（swresample）

## 設計原則

- **フレーム番号管理禁止** → 常に PTS + time_base 管理
- **Audioマスタークロック** → 動画は音声に追従
- **HW優先** → 失敗時はSW自動フォールバック

## クイックスタート

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;

// ログ設定
engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg){
    std::cout << msg << std::endl;
});

// ファイルを開く
if (!engine.open("/path/to/video.mp4")) {
    std::cerr << engine.getLastErrorMessage() << std::endl;
    return;
}

// ストリーム情報取得
auto info = engine.getStreamInfo();
std::cout << "Duration: " << info.durationSec << "s" << std::endl;

// フレームデコード
while (true) {
    auto frame = engine.decodeNextFrame();
    if (!frame.isValid()) break;
    // frame.pts, frame.data を使って描画
}

// 範囲エクスポート (0-10秒)
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;   // HWエンコード
profile.audio.codec = pbve::AudioCodec::AAC;
engine.exportRangeSeconds(0.0, 10.0, profile);

engine.close();
```

## ビルド方法

### macOS (Apple Silicon)

```bash
# 1. LGPL専用FFmpegをビルド（初回のみ）
./platform/mac/build_ffmpeg_lgpl.sh

# 2. pbVideoEngineをビルド
export PKG_CONFIG_PATH="/opt/ffmpeg-lgpl/lib/pkgconfig:$PKG_CONFIG_PATH"
./platform/mac/build_mac.sh Release
```

### Windows

```batch
# vcpkg でFFmpegをインストール（初回のみ）
vcpkg install "ffmpeg[core,avformat,avcodec,swresample,swscale,avfilter]:x64-windows"

# pbVideoEngineをビルド
platform\windows\build_windows.bat Release
```

## プロジェクト構成

```
pbVideoEngine/
├── include/pbVideoEngine/   ← 公開ヘッダ
│   ├── pbVideoEngine.h      ← メインAPI
│   ├── Types.h              ← 共通型定義
│   ├── Demuxer.h
│   ├── Decoder.h
│   ├── Encoder.h
│   ├── AudioProcessor.h
│   ├── FilterGraph.h
│   ├── FrameCache.h
│   ├── TimelineController.h
│   └── HwAccelManager.h
├── src/                     ← 実装
│   ├── core/
│   ├── codec/
│   ├── audio/
│   ├── filter/
│   ├── timeline/
│   └── hwaccel/
├── platform/
│   ├── mac/                 ← macOS CMake + ビルドスクリプト
│   └── windows/             ← Windows CMake + ビルドスクリプト
├── build/
│   ├── mac/                 ← macOS ビルド出力
│   └── windows/             ← Windows ビルド出力
├── docs/                    ← ドキュメント
│   ├── API_Reference.md
│   ├── DesignDocument.md
│   └── LibraryComparison.md
└── tests/
    └── test_basic.cpp
```

## ドキュメント

- `docs/API_Reference.md` - 詳細APIリファレンス
- `docs/DesignDocument.md` - 設計書（詳細設計・擬似コード・リスク評価）
- `docs/LibraryComparison.md` - バックエンドライブラリ比較表

## LGPL配布義務チェックリスト

配布時に以下を確認してください：

- [ ] FFmpeg共有ライブラリ（.dylib / .dll）を同梱
- [ ] About画面等に「This software uses FFmpeg (LGPLv2.1)」を表示
- [ ] FFmpegソースコードへのリンクを提供（またはソースを同梱）
- [ ] EULAにリバースエンジニアリング禁止条項を記載しない（FFmpeg部分）
- [ ] LGPL v2.1ライセンス文書を同梱
