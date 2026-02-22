#pragma once

#include "pbVideoEngine/NativeCodecProvider.h"

#include <memory>

namespace pbve {

std::unique_ptr<INativeVideoDecoder> createPlatformVideoDecoderProvider();
std::unique_ptr<INativeVideoEncoder> createPlatformVideoEncoderProvider();
std::unique_ptr<INativeAudioDecoder> createPlatformAudioDecoderProvider();
std::unique_ptr<INativeAudioEncoder> createPlatformAudioEncoderProvider();

void setProviderBackendPolicy(BackendPolicy policy);
BackendPolicy getProviderBackendPolicy();
bool shouldTryPlatformProvider();

} // namespace pbve
