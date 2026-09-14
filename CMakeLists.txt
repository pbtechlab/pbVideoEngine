cmake_minimum_required(VERSION 3.20)
if(APPLE)
    project(pbVideoEngine VERSION 1.0.0 LANGUAGES CXX OBJCXX)
else()
    project(pbVideoEngine VERSION 1.0.0 LANGUAGES CXX)
endif()

# ============================================================
# C++17 必須
# ============================================================
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ============================================================
# ビルドオプション
# ============================================================
option(PBVE_BUILD_SHARED   "共有ライブラリとしてビルド（LGPL推奨）" ON)
option(PBVE_BUILD_TESTS    "テストをビルド" OFF)
option(PBVE_FORCE_SW       "HWアクセラを無効化してSWのみ使用" OFF)

# ============================================================
# ビルドタイプデフォルト
# ============================================================
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# ============================================================
# プラットフォーム検出
# ============================================================
if(APPLE)
    message(STATUS "[pbVideoEngine] Platform: macOS (Apple Silicon)")
    include(platform/mac/PlatformMac.cmake)
elseif(WIN32)
    message(STATUS "[pbVideoEngine] Platform: Windows")
    include(platform/windows/PlatformWindows.cmake)
else()
    message(FATAL_ERROR "pbVideoEngine は macOS と Windows のみサポートしています")
endif()

# ============================================================
# ソースファイル
# ============================================================
set(PBVE_SOURCES
    src/core/pbVideoEngine.cpp
    src/core/PlaybackController.cpp
    src/core/BackgroundExporter.cpp
    src/codec/Decoder.cpp
    src/codec/Encoder.cpp
    src/codec/NativeCodecProvider.cpp
    src/providers/ProviderFactory.cpp
    src/providers/mac/VideoToolboxProvider.cpp
    src/providers/win/MediaFoundationProvider.cpp
    src/audio/AudioProcessor.cpp
    src/audio/LatencyCompensator.cpp
    src/audio/AsyncAudioPeak.cpp
    src/audio/WSOLAProcessor.cpp
    src/filter/FilterGraph.cpp
    src/timeline/TimelineController.cpp
    src/timeline/SeekPlanner.cpp
    src/timeline/FrameCache.cpp
    src/timeline/Compositor.cpp
    src/timeline/KeyframeEngine.cpp
    src/timeline/ClipManager.cpp
    src/hwaccel/HwAccelManager.cpp
    src/utils/Utils.cpp
    src/timeline/EditHistory.cpp
    src/io/XmlEdlExporter.cpp
)

if(APPLE)
    list(APPEND PBVE_SOURCES src/core/Demuxer.mm)
    list(APPEND PBVE_SOURCES src/codec/Muxer.mm)
    # Metal GPU コンポジタ（macOS 専用）
    list(APPEND PBVE_SOURCES src/timeline/MetalCompositor.mm)
else()
    list(APPEND PBVE_SOURCES src/core/Demuxer.cpp)
    list(APPEND PBVE_SOURCES src/codec/Muxer.cpp)
    list(APPEND PBVE_SOURCES src/providers/win/WinUtils.cpp)
endif()

set(PBVE_HEADERS
    include/pbVideoEngine/pbVideoEngine.h
    include/pbVideoEngine/PlaybackController.h
    include/pbVideoEngine/BackgroundExporter.h
    include/pbVideoEngine/Types.h
    include/pbVideoEngine/Demuxer.h
    include/pbVideoEngine/Decoder.h
    include/pbVideoEngine/Encoder.h
    include/pbVideoEngine/NativeCodecProvider.h
    include/pbVideoEngine/AudioProcessor.h
    include/pbVideoEngine/LatencyCompensator.h
    include/pbVideoEngine/AsyncAudioPeak.h
    include/pbVideoEngine/FilterGraph.h
    include/pbVideoEngine/TimelineController.h
    include/pbVideoEngine/SeekPlanner.h
    include/pbVideoEngine/FrameCache.h
    include/pbVideoEngine/Timeline.h
    include/pbVideoEngine/HwAccelManager.h
    include/pbVideoEngine/WSOLAProcessor.h
    include/pbVideoEngine/EditCommand.h
    include/pbVideoEngine/XmlEdlExporter.h
    include/pbVideoEngine/Compositor.h
    include/pbVideoEngine/KeyframeEngine.h
    include/pbVideoEngine/MetalCompositor.h
)

# ============================================================
# ライブラリターゲット
# ============================================================
# Windows DLL: 全シンボルを自動エクスポート（インポートライブラリ生成のため）
if(WIN32)
    set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)
endif()
if(PBVE_BUILD_SHARED)
    add_library(pbVideoEngine SHARED ${PBVE_SOURCES} ${PBVE_HEADERS})
    # 共有ライブラリ: LGPLコンプライアンスのために動的リンクが必要
    message(STATUS "[pbVideoEngine] Building SHARED library (LGPL compliance)")
else()
    add_library(pbVideoEngine STATIC ${PBVE_SOURCES} ${PBVE_HEADERS})
    message(WARNING "[pbVideoEngine] STATIC build: LGPLコンプライアンスに注意が必要です。"
        "静的リンク時はソースコードを開示するか、オブジェクトファイルを提供する必要があります。")
endif()

# Windows SDK 10.0.26100 の guiddef.h は GUID の inline operator== を、MSVCの
# COFFシンボル表へ文字どおり "==" という外部名で出力する。CMakeの
# WINDOWS_EXPORT_ALL_SYMBOLS はそれも exports.def に収集してしまい、LINKが
# 不正なexport名として LNK2001 を起こす。SDK/WRLはこの演算子を内部でも使うため
# 無効化せず、自動生成後の.defから無効な単独行だけをリンク直前に除外する。
if(WIN32 AND PBVE_BUILD_SHARED)
    add_custom_command(TARGET pbVideoEngine PRE_LINK
        COMMAND ${CMAKE_COMMAND}
            -DDEF_FILE=${CMAKE_CURRENT_BINARY_DIR}/pbVideoEngine.dir/$<CONFIG>/exports.def
            -DOBJECTS_FILE=${CMAKE_CURRENT_BINARY_DIR}/pbVideoEngine.dir/$<CONFIG>/objects.txt
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/FilterWindowsExports.cmake
        COMMENT "Filtering invalid Windows SDK symbols from exports.def"
        VERBATIM
    )
endif()

target_include_directories(pbVideoEngine
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# プラットフォーム固有のリンク設定（各PlatformXxx.cmakeで定義）
target_link_libraries(pbVideoEngine
    PRIVATE
        ${PBVE_PLATFORM_LIBRARIES}
)

# プリプロセッサ定義
target_compile_definitions(pbVideoEngine PRIVATE
    PBVE_VERSION_MAJOR=1
    PBVE_VERSION_MINOR=0
    PBVE_VERSION_PATCH=0
)

# Windows: M_PI等の数学定数を有効化
if(WIN32)
    target_compile_definitions(pbVideoEngine PRIVATE _USE_MATH_DEFINES)
endif()

if(PBVE_FORCE_SW)
    target_compile_definitions(pbVideoEngine PRIVATE PBVE_FORCE_SW=1)
endif()

# ============================================================
# コンパイラ警告
# ============================================================
if(MSVC)
    target_compile_options(pbVideoEngine PRIVATE /W4 /WX- /utf-8)
else()
    target_compile_options(pbVideoEngine PRIVATE
        -Wall -Wextra -Wpedantic -Wno-unused-parameter
    )
endif()

# ============================================================
# インストール設定
# ============================================================
include(GNUInstallDirs)

install(TARGETS pbVideoEngine
    EXPORT  pbVideoEngineTargets
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(DIRECTORY include/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

# ============================================================
# FFmpeg 非混入 ポストビルド検証（macOS のみ）
# ============================================================
if(APPLE)
    # FFmpeg ライブラリが混入していないことをビルド後に検証する
    # シェルスクリプト内でパイプや条件分岐を使うため外部スクリプトに委譲する
    add_custom_command(TARGET pbVideoEngine POST_BUILD
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/platform/mac/check_no_ffmpeg.sh
                $<TARGET_FILE:pbVideoEngine>
        COMMENT "FFmpeg 非混入を検証中..."
    )
endif()

# ============================================================
# テスト
# ============================================================
if(PBVE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
