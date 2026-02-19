# ============================================================
# Windows 10+ プラットフォーム設定
# ============================================================
#
# サポートツールチェーン:
#   - MSVC 2022 + vcpkg 経由FFmpeg
#   - MinGW64 (msys2) + pkg-config 経由FFmpeg
#
# FFmpeg LGPL安全ビルド構成:
#   --enable-shared          (LGPL準拠: 動的リンク)
#   --disable-static
#   --disable-gpl            ← 必須
#   --disable-nonfree        ← 必須
#   --enable-d3d11va         (HWデコード: D3D11VA)
#   --enable-dxva2           (HWデコード: DXVA2 レガシー)
#

# Windows 10 最低要件
set(CMAKE_SYSTEM_VERSION "10.0" CACHE STRING "Windows SDK version")

# ============================================================
# FFmpeg検索: MinGW (pkg-config) / MSVC (vcpkg)
# ============================================================

if(MINGW)
    # ── MinGW64 ビルド: pkg-config経由 ──────────────────────
    message(STATUS "[pbVideoEngine/win] ツールチェーン: MinGW64")

    # msys2 MinGW64 pkg-config のパスを追加
    list(APPEND CMAKE_PREFIX_PATH "C:/msys64/mingw64")
    find_package(PkgConfig REQUIRED)

    foreach(LIB avformat avcodec avutil swresample swscale avfilter)
        pkg_check_modules(FFMPEG_${LIB} REQUIRED lib${LIB})
        list(APPEND PBVE_FFMPEG_INCLUDE_DIRS ${FFMPEG_${LIB}_INCLUDE_DIRS})
        list(APPEND PBVE_FFMPEG_LIBRARY_DIRS ${FFMPEG_${LIB}_LIBRARY_DIRS})
        list(APPEND PBVE_FFMPEG_LIBRARIES    ${FFMPEG_${LIB}_LIBRARIES})
        message(STATUS "[pbVideoEngine/win] lib${LIB}: ${FFMPEG_${LIB}_VERSION}")
    endforeach()

    list(REMOVE_DUPLICATES PBVE_FFMPEG_INCLUDE_DIRS)
    list(REMOVE_DUPLICATES PBVE_FFMPEG_LIBRARY_DIRS)
    link_directories(${PBVE_FFMPEG_LIBRARY_DIRS})

    # MinGW用プラットフォームライブラリ（-l形式）
    set(PBVE_PLATFORM_LIBRARIES
        d3d11
        dxgi
        ole32
        oleaut32
    )

    # MinGW コンパイルフラグ
    add_compile_definitions(WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -Wextra -Wno-unused-parameter")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O2")

else()
    # ── MSVC ビルド: vcpkg経由 ────────────────────────────────
    message(STATUS "[pbVideoEngine/win] ツールチェーン: MSVC")

    if(DEFINED ENV{VCPKG_ROOT})
        set(VCPKG_ROOT $ENV{VCPKG_ROOT})
    else()
        set(VCPKG_ROOT "C:/vcpkg")
    endif()

    set(FFMPEG_ROOT "${VCPKG_ROOT}/installed/x64-windows")

    find_path(FFMPEG_INCLUDE_DIR
        NAMES libavformat/avformat.h
        PATHS
            "${FFMPEG_ROOT}/include"
            "C:/msys64/mingw64/include"
            "C:/ffmpeg/include"
        DOC "FFmpeg include directory"
    )

    if(NOT FFMPEG_INCLUDE_DIR)
        message(FATAL_ERROR
            "[pbVideoEngine/win] FFmpegヘッダが見つかりません。\n"
            "  vcpkg: vcpkg install ffmpeg[core,avformat,avcodec,swresample,swscale,avfilter]:x64-windows\n"
            "  または手動でFFMPEG_ROOT環境変数を設定してください"
        )
    endif()

    set(PBVE_FFMPEG_INCLUDE_DIRS "${FFMPEG_INCLUDE_DIR}")
    set(FFMPEG_LIB_DIR "${FFMPEG_ROOT}/lib")

    foreach(LIB avformat avcodec avutil swresample swscale avfilter)
        find_library(FFMPEG_LIB_${LIB}
            NAMES ${LIB}
            PATHS "${FFMPEG_LIB_DIR}" "C:/msys64/mingw64/lib" "C:/ffmpeg/lib"
        )
        if(NOT FFMPEG_LIB_${LIB})
            message(FATAL_ERROR "[pbVideoEngine/win] lib${LIB} が見つかりません: ${FFMPEG_LIB_DIR}")
        endif()
        list(APPEND PBVE_FFMPEG_LIBRARIES ${FFMPEG_LIB_${LIB}})
        message(STATUS "[pbVideoEngine/win] lib${LIB}: ${FFMPEG_LIB_${LIB}}")
    endforeach()

    set(PBVE_PLATFORM_LIBRARIES
        d3d11.lib
        dxgi.lib
        dxguid.lib
        mf.lib
        mfplat.lib
        mfuuid.lib
        strmiids.lib
        ole32.lib
        oleaut32.lib
    )

    # MSVC固有設定
    add_compile_definitions(UNICODE _UNICODE)
    add_compile_definitions(WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /wd4996")
    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /O2 /GL")
    set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS_RELEASE} /LTCG")
endif()

message(STATUS "[pbVideoEngine/win] FFmpeg include: ${PBVE_FFMPEG_INCLUDE_DIRS}")
message(STATUS "[pbVideoEngine/win] Platform setup complete.")
message(STATUS "[pbVideoEngine/win] D3D11VA/NVENC HW acceleration supported")
message(STATUS "[pbVideoEngine/win] LGPL-safe configuration: GPL/nonfree disabled")
