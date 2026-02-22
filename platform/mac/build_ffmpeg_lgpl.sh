#!/bin/bash
# ============================================================
# macOS Apple Silicon: FFmpeg LGPL安全ビルドスクリプト
# ============================================================
#
# 【重要】
# Homebrew の FFmpeg は --enable-gpl 構成でビルドされているため
# 商用利用には使用できません。
# このスクリプトは LGPL 専用の FFmpeg をビルドします。
#
# 使い方:
#   chmod +x build_ffmpeg_lgpl.sh
#   ./build_ffmpeg_lgpl.sh
#
# ビルド後のFFmpeg:
#   /opt/ffmpeg-lgpl/lib/libavformat.dylib 等
#
# pbVideoEngine のビルド時は以下を設定:
#   PKG_CONFIG_PATH=/opt/ffmpeg-lgpl/lib/pkgconfig cmake ...
#

set -e

# インストール先
INSTALL_PREFIX="/opt/ffmpeg-lgpl"
FFMPEG_VERSION="8.0.1"  # ビルド対象バージョン
FFMPEG_SRC_DIR="/tmp/ffmpeg-lgpl-src"

echo "======================================================"
echo "  FFmpeg ${FFMPEG_VERSION} LGPL安全ビルド"
echo "  インストール先: ${INSTALL_PREFIX}"
echo "======================================================"

# ============================================================
# 依存ライブラリ確認
# ============================================================
echo ""
echo "依存ライブラリ確認..."

# Homebrew で必要なものをインストール（LGPLライブラリのみ）
BREW_DEPS=(
    "nasm"          # アセンブラ
    "libvpx"        # VP8/VP9 (LGPL)
    "opus"          # Opus (BSD)
    "libvorbis"     # Vorbis (BSD)
    "flac"          # FLAC (LGPL)
    "libaom"        # AV1 libaom (LGPL)
    "libdav1d"      # AV1 dav1d decoder (BSD) - 高速デコード
)

for dep in "${BREW_DEPS[@]}"; do
    if ! brew list "$dep" &>/dev/null; then
        echo "インストール: $dep"
        brew install "$dep"
    else
        echo "✓ $dep 確認済み"
    fi
done

# ============================================================
# FFmpegソース取得
# ============================================================
mkdir -p "${FFMPEG_SRC_DIR}"
cd "${FFMPEG_SRC_DIR}"

if [ ! -d "ffmpeg" ]; then
    echo ""
    echo "FFmpegソースをダウンロード..."
    # 公式GitHubからクローン（特定バージョンのタグ）
    git clone --depth=1 --branch "n${FFMPEG_VERSION}" \
        https://github.com/FFmpeg/FFmpeg.git ffmpeg
fi

cd ffmpeg

# ============================================================
# configure
# ============================================================
echo ""
echo "configuring FFmpeg (LGPL安全構成)..."
echo ""
echo "■ 無効化するフラグ:"
echo "  --disable-gpl      ← GPL成果物の組み込み禁止"
echo "  --disable-nonfree  ← nonfree成果物の組み込み禁止"
echo ""
echo "■ 有効化するフラグ（LGPLライブラリ）:"
echo "  --enable-videotoolbox  (HWアクセラ)"
echo "  --enable-audiotoolbox  (AAC HWエンコード)"
echo "  --enable-libvpx        (VP8/VP9)"
echo "  --enable-libopus       (Opus)"
echo "  --enable-libvorbis     (Vorbis)"
echo "  --enable-libaom        (AV1)"
echo "  --enable-libdav1d      (AV1 decode - 高速)"
echo "  --enable-libflac       (FLAC)"
echo "  --disable-decoder=h264,hevc  (FFmpeg内蔵H.264/HEVCデコーダを無効化)"
echo "  --disable-encoder=h264,hevc  (FFmpeg内蔵H.264/HEVCエンコーダを無効化)"

./configure \
  --prefix="${INSTALL_PREFIX}" \
  \
  --disable-gpl \
  --disable-nonfree \
  \
  --enable-shared \
  --disable-static \
  \
  --enable-videotoolbox \
  --enable-audiotoolbox \
  --enable-coreimage \
  \
  --enable-libvpx \
  --enable-libopus \
  --enable-libvorbis \
  --enable-libaom \
  --enable-libdav1d \
  --disable-decoder=h264,hevc \
  --disable-encoder=h264,hevc \
  \
  --arch=arm64 \
  --target-os=darwin \
  --cc=clang \
  --extra-cflags="-arch arm64" \
  --extra-ldflags="-arch arm64" \
  \
  --disable-doc \
  --disable-ffplay \
  --disable-debug \
  \
  2>&1 | tee /tmp/ffmpeg_configure.log

# GPLが有効になっていないか確認
if grep -q "Enabled." /tmp/ffmpeg_configure.log; then
    if grep "gpl" /tmp/ffmpeg_configure.log | grep -q "yes"; then
        echo ""
        echo "❌ エラー: GPLが有効になっています！configureを確認してください。"
        exit 1
    fi
fi

echo ""
echo "✓ configure 完了（LGPL構成確認済み）"

# ============================================================
# ビルド
# ============================================================
echo ""
echo "Building (時間がかかります)..."
make -j"$(sysctl -n hw.logicalcpu)"

# ============================================================
# インストール
# ============================================================
echo ""
echo "Installing to ${INSTALL_PREFIX}..."
sudo make install

# ============================================================
# LGPL確認
# ============================================================
echo ""
echo "======================================================"
echo "  ビルド完了"
echo "======================================================"
echo ""
echo "FFmpegバージョン確認:"
"${INSTALL_PREFIX}/bin/ffmpeg" -version 2>&1 | head -5

echo ""
echo "pbVideoEngine ビルド時の設定:"
echo "  export PKG_CONFIG_PATH=\"${INSTALL_PREFIX}/lib/pkgconfig:\$PKG_CONFIG_PATH\""
echo "  cmake -S . -B build/mac \\"
echo "    -DCMAKE_BUILD_TYPE=Release \\"
echo "    -DPBVE_BUILD_SHARED=ON"
echo ""
echo "LGPL配布義務:"
echo "  1. ${INSTALL_PREFIX}/lib/*.dylib を同梱"
echo "  2. ${INSTALL_PREFIX}/lib/*.dylib.version の LGPLライセンス文を同梱"
echo "  3. ソースコード提供: https://github.com/FFmpeg/FFmpeg/tree/n${FFMPEG_VERSION}"
