cmake_minimum_required(VERSION 3.20)
project(pbVideoEngine VERSION 1.0.0 LANGUAGES CXX)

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
    src/core/Demuxer.cpp
    src/codec/Decoder.cpp
    src/codec/Encoder.cpp
    src/audio/AudioProcessor.cpp
    src/filter/FilterGraph.cpp
    src/timeline/TimelineController.cpp
    src/timeline/FrameCache.cpp
    src/hwaccel/HwAccelManager.cpp
    src/utils/Utils.cpp
)

set(PBVE_HEADERS
    include/pbVideoEngine/pbVideoEngine.h
    include/pbVideoEngine/Types.h
    include/pbVideoEngine/Demuxer.h
    include/pbVideoEngine/Decoder.h
    include/pbVideoEngine/Encoder.h
    include/pbVideoEngine/AudioProcessor.h
    include/pbVideoEngine/FilterGraph.h
    include/pbVideoEngine/TimelineController.h
    include/pbVideoEngine/FrameCache.h
    include/pbVideoEngine/HwAccelManager.h
)

# ============================================================
# ライブラリターゲット
# ============================================================
if(PBVE_BUILD_SHARED)
    add_library(pbVideoEngine SHARED ${PBVE_SOURCES} ${PBVE_HEADERS})
    # 共有ライブラリ: LGPLコンプライアンスのために動的リンクが必要
    message(STATUS "[pbVideoEngine] Building SHARED library (LGPL compliance)")
else()
    add_library(pbVideoEngine STATIC ${PBVE_SOURCES} ${PBVE_HEADERS})
    message(WARNING "[pbVideoEngine] STATIC build: LGPLコンプライアンスに注意が必要です。"
        "静的リンク時はソースコードを開示するか、オブジェクトファイルを提供する必要があります。")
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
        ${PBVE_FFMPEG_LIBRARIES}
        ${PBVE_PLATFORM_LIBRARIES}
)

target_include_directories(pbVideoEngine
    PRIVATE
        ${PBVE_FFMPEG_INCLUDE_DIRS}
)

# プリプロセッサ定義
target_compile_definitions(pbVideoEngine PRIVATE
    PBVE_VERSION_MAJOR=1
    PBVE_VERSION_MINOR=0
    PBVE_VERSION_PATCH=0
)

if(PBVE_FORCE_SW)
    target_compile_definitions(pbVideoEngine PRIVATE PBVE_FORCE_SW=1)
endif()

# ============================================================
# コンパイラ警告
# ============================================================
if(MSVC)
    target_compile_options(pbVideoEngine PRIVATE /W4 /WX-)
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
# テスト
# ============================================================
if(PBVE_BUILD_TESTS)
    add_subdirectory(tests)
endif()
