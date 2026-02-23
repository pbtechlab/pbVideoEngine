#!/bin/sh
# FFmpeg ライブラリが dylib に混入していないことを検証するスクリプト
# 使用法: check_no_ffmpeg.sh <dylib_path>

DYLIB="$1"
if [ -z "$DYLIB" ]; then
    echo "[ERROR] dylib パスが指定されていません"
    exit 1
fi

echo "=== FFmpeg 依存チェック: $DYLIB ==="
if otool -L "$DYLIB" | grep -qE 'libav|libffmpeg|libswscale|libswresample'; then
    echo "[ERROR] FFmpeg ライブラリが検出されました！"
    otool -L "$DYLIB" | grep -E 'libav|libffmpeg|libswscale|libswresample'
    exit 1
else
    echo "[OK] FFmpeg 依存なし"
fi
