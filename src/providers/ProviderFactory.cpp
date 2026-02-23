#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "providers/ProviderFactory.h"

#include <atomic>
namespace pbve {

namespace {

std::atomic<int> g_backendPolicy{static_cast<int>(BackendPolicy::Auto)};

} // namespace

#if defined(__APPLE__)
std::unique_ptr<INativeVideoDecoder> createMacVideoDecoderProvider();
std::unique_ptr<INativeVideoEncoder> createMacVideoEncoderProvider();
std::unique_ptr<INativeAudioDecoder> createMacAudioDecoderProvider();
std::unique_ptr<INativeAudioEncoder> createMacAudioEncoderProvider();
#elif defined(_WIN32)
std::unique_ptr<INativeVideoDecoder> createWinVideoDecoderProvider();
std::unique_ptr<INativeVideoEncoder> createWinVideoEncoderProvider();
std::unique_ptr<INativeAudioDecoder> createWinAudioDecoderProvider();
std::unique_ptr<INativeAudioEncoder> createWinAudioEncoderProvider();
#endif

std::unique_ptr<INativeVideoDecoder> createPlatformVideoDecoderProvider() {
#if defined(__APPLE__)
    return createMacVideoDecoderProvider();
#elif defined(_WIN32)
    return createWinVideoDecoderProvider();
#else
    return nullptr;
#endif
}

std::unique_ptr<INativeVideoEncoder> createPlatformVideoEncoderProvider() {
#if defined(__APPLE__)
    return createMacVideoEncoderProvider();
#elif defined(_WIN32)
    return createWinVideoEncoderProvider();
#else
    return nullptr;
#endif
}

std::unique_ptr<INativeAudioDecoder> createPlatformAudioDecoderProvider() {
#if defined(__APPLE__)
    return createMacAudioDecoderProvider();
#elif defined(_WIN32)
    return createWinAudioDecoderProvider();
#else
    return nullptr;
#endif
}

std::unique_ptr<INativeAudioEncoder> createPlatformAudioEncoderProvider() {
#if defined(__APPLE__)
    return createMacAudioEncoderProvider();
#elif defined(_WIN32)
    return createWinAudioEncoderProvider();
#else
    return nullptr;
#endif
}

void setProviderBackendPolicy(BackendPolicy policy) {
    g_backendPolicy.store(static_cast<int>(policy));
}

BackendPolicy getProviderBackendPolicy() {
    return static_cast<BackendPolicy>(g_backendPolicy.load());
}

bool shouldTryPlatformProvider() {
    // FfmpegOnly は deprecated だが、内部判定では参照が必要なため警告を抑制する
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
    return getProviderBackendPolicy() != BackendPolicy::FfmpegOnly;
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
}

} // namespace pbve
