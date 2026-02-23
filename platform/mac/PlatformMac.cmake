# ============================================================
# macOS (Apple Silicon M1+) プラットフォーム設定
# ============================================================

set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "macOS architecture")
set(CMAKE_OSX_DEPLOYMENT_TARGET "26.0" CACHE STRING "Minimum macOS version")

set(PBVE_PLATFORM_LIBRARIES
    "-framework VideoToolbox"
    "-framework CoreMedia"
    "-framework CoreVideo"
    "-framework CoreFoundation"
    "-framework Foundation"
    "-framework AudioToolbox"
    "-framework AVFoundation"
    "-framework Metal"
    "-framework MetalKit"
)

add_compile_options(-arch arm64)

message(STATUS "[pbVideoEngine/mac] Platform setup complete.")
message(STATUS "[pbVideoEngine/mac] Native-only configuration (no FFmpeg linkage)")
