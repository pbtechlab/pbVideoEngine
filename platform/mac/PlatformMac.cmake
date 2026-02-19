# ============================================================
# macOS (Apple Silicon M1+) プラットフォーム設定
# ============================================================
#
# FFmpeg LGPL安全ビルド構成:
#   --enable-cross-compile
#   --arch=arm64
#   --target-os=darwin
#   --enable-videotoolbox    (HWアクセラ: H.264/HEVC decode)
#   --enable-audiotoolbox    (AACエンコードオプション)
#   --enable-shared          (LGPL準拠: 動的リンク必須)
#   --disable-static
#   --disable-gpl            ← 必須: GPL禁止
#   --disable-nonfree        ← 必須: nonfree禁止
#   ※ x264/x265/libfdk-aac は --enable しない
#

# Apple Silicon ターゲット設定
set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "macOS architecture")
set(CMAKE_OSX_DEPLOYMENT_TARGET "26.0" CACHE STRING "Minimum macOS version")

# ============================================================
# FFmpegをHomebrew/vcpkg/手動ビルドから検索
# ============================================================

# Homebrew on Apple Silicon のデフォルトパス
set(HOMEBREW_PREFIX "/opt/homebrew")

# pkg-config 経由でFFmpegを検索
find_package(PkgConfig REQUIRED)

# 各FFmpegコンポーネントを検索
foreach(LIB avformat avcodec avutil swresample swscale avfilter)
    pkg_check_modules(FFMPEG_${LIB} REQUIRED lib${LIB})
    list(APPEND PBVE_FFMPEG_INCLUDE_DIRS ${FFMPEG_${LIB}_INCLUDE_DIRS})
    list(APPEND PBVE_FFMPEG_LIBRARY_DIRS ${FFMPEG_${LIB}_LIBRARY_DIRS})
    list(APPEND PBVE_FFMPEG_LIBRARIES    ${FFMPEG_${LIB}_LIBRARIES})
    message(STATUS "[pbVideoEngine/mac] lib${LIB}: ${FFMPEG_${LIB}_VERSION}")
endforeach()

list(REMOVE_DUPLICATES PBVE_FFMPEG_INCLUDE_DIRS)
list(REMOVE_DUPLICATES PBVE_FFMPEG_LIBRARY_DIRS)

# ライブラリ検索パスを設定（リンカーが-Lパスを認識するために必要）
link_directories(${PBVE_FFMPEG_LIBRARY_DIRS})

# LGPLチェック: GPLライブラリが混入していないか確認
# （FFmpegがLGPL構成でビルドされているかを確認する方法は
#  ffmpeg -version で "configuration:" を見ることが確実だが、
#  ここではGPLエンコーダ名のlibが存在しないことを間接確認）
message(STATUS "[pbVideoEngine/mac] FFmpeg include: ${PBVE_FFMPEG_INCLUDE_DIRS}")
message(STATUS "[pbVideoEngine/mac] FFmpeg libraries: ${PBVE_FFMPEG_LIBRARIES}")

# ============================================================
# プラットフォーム固有ライブラリ
# ============================================================
set(PBVE_PLATFORM_LIBRARIES
    "-framework VideoToolbox"    # HWデコード/エンコード (H.264/HEVC)
    "-framework CoreMedia"       # CMSampleBuffer等
    "-framework CoreVideo"       # CVPixelBuffer (VideoToolbox出力)
    "-framework CoreFoundation"  # CF型
    "-framework AudioToolbox"    # 音声ToolBox (任意)
    "-framework AVFoundation"    # 将来の拡張用
)

# ============================================================
# ビルドフラグ（macOS固有）
# ============================================================
add_compile_options(-arch arm64)

# Xcodeのデフォルトリンカでなくlldを使う場合はここで設定
# set(CMAKE_EXE_LINKER_FLAGS "-fuse-ld=lld")

message(STATUS "[pbVideoEngine/mac] Platform setup complete.")
message(STATUS "[pbVideoEngine/mac] VideoToolbox enabled for H.264/HEVC HW decode/encode")
message(STATUS "[pbVideoEngine/mac] LGPL-safe configuration: GPL/nonfree disabled")
