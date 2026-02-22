#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/HwAccelManager.h"

#include <unordered_map>
#include <vector>

namespace pbve {

static const std::unordered_map<int, std::string> kHwDecoderNames = {
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::VideoToolbox, "videotoolbox_direct" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::VideoToolbox, "videotoolbox_direct" },
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::D3D11VA, "mf_transform_direct" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::D3D11VA, "mf_transform_direct" },
};

static const std::unordered_map<int, std::string> kHwEncoderNames = {
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::VideoToolbox, "videotoolbox_direct" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::VideoToolbox, "videotoolbox_direct" },
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::D3D11VA, "mf_transform_direct" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::D3D11VA, "mf_transform_direct" },
};

struct HwAccelManager::Impl {
    HwAccelType activeType = HwAccelType::None;

    std::vector<HwAccelType> getPlatformDefaults() const {
#if defined(__APPLE__)
        return { HwAccelType::VideoToolbox };
#elif defined(_WIN32)
        return { HwAccelType::D3D11VA };
#else
        return {};
#endif
    }
};

HwAccelManager::HwAccelManager() : m_impl(std::make_unique<Impl>()) {}
HwAccelManager::~HwAccelManager() {}

std::vector<HwAccelType> HwAccelManager::getAvailable() const {
    return m_impl->getPlatformDefaults();
}

bool HwAccelManager::isAvailable(HwAccelType type) const {
    for (auto t : m_impl->getPlatformDefaults()) {
        if (t == type) return true;
    }
    return false;
}

bool HwAccelManager::initHwDevice(HwAccelType type) {
    if (!isAvailable(type)) return false;
    m_impl->activeType = type;
    return true;
}

HwAccelType HwAccelManager::getActiveType() const {
    return m_impl->activeType;
}

std::string HwAccelManager::getHwDecoderName(VideoCodec codec, HwAccelType hwType) const {
    int key = (int)codec * 100 + (int)hwType;
    auto it = kHwDecoderNames.find(key);
    return (it != kHwDecoderNames.end()) ? it->second : "";
}

std::string HwAccelManager::getHwEncoderName(VideoCodec codec, HwAccelType hwType) const {
    int key = (int)codec * 100 + (int)hwType;
    auto it = kHwEncoderNames.find(key);
    return (it != kHwEncoderNames.end()) ? it->second : "";
}

void HwAccelManager::release() {
    m_impl->activeType = HwAccelType::None;
}

} // namespace pbve
