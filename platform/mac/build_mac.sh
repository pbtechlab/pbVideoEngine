#!/bin/bash
# ============================================================
# macOS (Apple Silicon) ビルドスクリプト
# ============================================================
#
# 前提条件:
#   brew install ffmpeg cmake pkg-config
#
# 使い方:
#   chmod +x build_mac.sh
#   ./build_mac.sh [Debug|Release]
#

set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
BUILD_DIR="${PROJECT_ROOT}/build/mac"
BUILD_TYPE="${1:-Release}"

echo "======================================================"
echo "  pbVideoEngine macOS Build"
echo "  Build type: ${BUILD_TYPE}"
echo "  Output: ${BUILD_DIR}"
echo "======================================================"

# ============================================================
# FFmpeg LGPL確認
# ============================================================
if command -v ffmpeg >/dev/null 2>&1; then
    echo ""
    echo "[FFmpeg config check]"
    ffmpeg -version 2>&1 | grep -E "configuration:|ffmpeg version" | head -5

    # GPL/nonfreeが含まれていないか確認
    FFMPEG_CONFIG=$(ffmpeg -version 2>&1 | grep "configuration:")
    if echo "$FFMPEG_CONFIG" | grep -q "\-\-enable-gpl"; then
        echo ""
        echo "⚠️  警告: FFmpegがGPL構成でビルドされています！"
        echo "   商用利用には LGPL専用ビルドが必要です。"
        echo "   brew install ffmpeg でインストールしたFFmpegはLGPL+GPLの混在構成の場合があります。"
        echo "   純粋なLGPL構成が必要な場合は手動ビルドを行ってください。"
        echo ""
        echo "   LGPL安全な手動ビルド例:"
        echo "   ./configure --prefix=/opt/ffmpeg-lgpl \\"
        echo "     --disable-gpl \\"
        echo "     --disable-nonfree \\"
        echo "     --enable-shared \\"
        echo "     --disable-static \\"
        echo "     --enable-videotoolbox \\"
        echo "     --arch=arm64 \\"
        echo "     --target-os=darwin"
        echo ""
    else
        echo "✓ FFmpeg LGPL構成を確認"
    fi
fi

# ============================================================
# CMake設定・ビルド
# ============================================================
mkdir -p "${BUILD_DIR}"

cmake \
    -S "${PROJECT_ROOT}" \
    -B "${BUILD_DIR}" \
    -G "Unix Makefiles" \
    -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
    -DCMAKE_OSX_ARCHITECTURES="arm64" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="12.0" \
    -DPBVE_BUILD_SHARED=ON \
    -DPBVE_BUILD_TESTS=OFF \
    -DCMAKE_INSTALL_PREFIX="${BUILD_DIR}/install"

echo ""
echo "Building..."
cmake --build "${BUILD_DIR}" --parallel "$(sysctl -n hw.logicalcpu)"

echo ""
echo "Installing..."
cmake --install "${BUILD_DIR}"

echo ""
echo "======================================================"
echo "  ✓ ビルド完了"
echo "  ライブラリ: ${BUILD_DIR}/install/lib/libpbVideoEngine.dylib"
echo "  ヘッダ:     ${BUILD_DIR}/install/include/pbVideoEngine/"
echo "======================================================"
echo ""
echo "LGPL配布義務:"
echo "  1. libpbVideoEngine.dylib を動的リンクで配布すること"
echo "  2. FFmpegの共有ライブラリ (.dylib) を同梱すること"
echo "  3. FFmpegのソースコードへのリンクまたはソースを提供すること"
echo "  4. LGPLライセンス文を同梱すること"
