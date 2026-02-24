# ============================================================
# Windows 10+ プラットフォーム設定 (Native-only)
# ============================================================

set(CMAKE_SYSTEM_VERSION "10.0" CACHE STRING "Windows SDK version")

if(MINGW)
    message(STATUS "[pbVideoEngine/win] ツールチェーン: MinGW64")

    set(PBVE_PLATFORM_LIBRARIES
        d3d11
        dxgi
        ole32
        oleaut32
        mf
        mfplat
        mfuuid
        strmiids
        mfreadwrite
        wmcodecdspuuid
    )

    add_compile_definitions(WINVER=0x0A00 _WIN32_WINNT=0x0A00)
else()
    message(STATUS "[pbVideoEngine/win] ツールチェーン: MSVC")

    set(PBVE_PLATFORM_LIBRARIES
        d3d11.lib
        dxgi.lib
        dxguid.lib
        mf.lib
        mfplat.lib
        mfuuid.lib
        wmcodecdspuuid.lib
        mfreadwrite.lib
        strmiids.lib
        ole32.lib
        oleaut32.lib
        propsys.lib
    )

    add_compile_definitions(UNICODE _UNICODE)
    add_compile_definitions(WINVER=0x0A00 _WIN32_WINNT=0x0A00)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /wd4996 /utf-8")
endif()

message(STATUS "[pbVideoEngine/win] Platform setup complete.")
message(STATUS "[pbVideoEngine/win] Native-only configuration (no FFmpeg linkage)")
