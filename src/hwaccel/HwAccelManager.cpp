/**
 * @file HwAccelManager.cpp
 * @brief HWアクセラレーション管理実装
 *
 * macOS: VideoToolbox
 * Windows: D3D11VA → QSV → NVENC → AMF → SW フォールバック
 *
 * FFmpegのhw_device_ctxを管理する。
 * 各HWデコーダ/エンコーダ名はFFmpegのコーデック名規則に従う。
 */

#include "pbVideoEngine/HwAccelManager.h"

extern "C" {
#include <libavutil/hwcontext.h>
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

#include <unordered_map>
#include <vector>

namespace pbve {

// ============================================================
// HWデコーダ名マッピング
// （コーデック, HWアクセル） → FFmpegデコーダ名
// ============================================================

static const std::unordered_map<int, std::string> kHwDecoderNames = {
    // macOS VideoToolbox
    { (int)VideoCodec::H264  * 100 + (int)HwAccelType::VideoToolbox, "h264_videotoolbox" },
    { (int)VideoCodec::HEVC  * 100 + (int)HwAccelType::VideoToolbox, "hevc_videotoolbox" },
    { (int)VideoCodec::ProRes * 100 + (int)HwAccelType::VideoToolbox, "prores_videotoolbox" },

    // Windows D3D11VA
    { (int)VideoCodec::H264  * 100 + (int)HwAccelType::D3D11VA, "h264_d3d11va" },
    { (int)VideoCodec::HEVC  * 100 + (int)HwAccelType::D3D11VA, "hevc_d3d11va" },
    { (int)VideoCodec::VP9   * 100 + (int)HwAccelType::D3D11VA, "vp9_d3d11va" },
    { (int)VideoCodec::AV1   * 100 + (int)HwAccelType::D3D11VA, "av1_d3d11va" },
    { (int)VideoCodec::WMV3  * 100 + (int)HwAccelType::D3D11VA, "wmv3_d3d11va" },
    { (int)VideoCodec::VC1   * 100 + (int)HwAccelType::D3D11VA, "vc1_d3d11va" },
    { (int)VideoCodec::MPEG2Video * 100 + (int)HwAccelType::D3D11VA, "mpeg2_d3d11va" },

    // Intel QSV
    { (int)VideoCodec::H264  * 100 + (int)HwAccelType::QSV, "h264_qsv" },
    { (int)VideoCodec::HEVC  * 100 + (int)HwAccelType::QSV, "hevc_qsv" },
    { (int)VideoCodec::VP9   * 100 + (int)HwAccelType::QSV, "vp9_qsv" },
    { (int)VideoCodec::AV1   * 100 + (int)HwAccelType::QSV, "av1_qsv" },
    { (int)VideoCodec::MPEG2Video * 100 + (int)HwAccelType::QSV, "mpeg2_qsv" },

    // NVIDIA NVDEC
    { (int)VideoCodec::H264  * 100 + (int)HwAccelType::NVENC, "h264_cuvid" },
    { (int)VideoCodec::HEVC  * 100 + (int)HwAccelType::NVENC, "hevc_cuvid" },
    { (int)VideoCodec::VP9   * 100 + (int)HwAccelType::NVENC, "vp9_cuvid" },
    { (int)VideoCodec::AV1   * 100 + (int)HwAccelType::NVENC, "av1_cuvid" },
    { (int)VideoCodec::MPEG2Video * 100 + (int)HwAccelType::NVENC, "mpeg2_cuvid" },
};

static const std::unordered_map<int, std::string> kHwEncoderNames = {
    // macOS VideoToolbox
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::VideoToolbox, "h264_videotoolbox" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::VideoToolbox, "hevc_videotoolbox" },
    // ProResエンコードはFFmpeg native（prores_ks）を使用
    // VideoToolboxにはProResエンコーダがFFmpegにない（macOS 13以降の直接API経由は別途実装）
    { (int)VideoCodec::ProRes * 100 + (int)HwAccelType::VideoToolbox, "" },

    // Windows NVENC
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::NVENC, "h264_nvenc" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::NVENC, "hevc_nvenc" },
    { (int)VideoCodec::AV1  * 100 + (int)HwAccelType::NVENC, "av1_nvenc" },

    // Intel QSV
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::QSV, "h264_qsv" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::QSV, "hevc_qsv" },
    { (int)VideoCodec::AV1  * 100 + (int)HwAccelType::QSV, "av1_qsv" },

    // AMD AMF
    { (int)VideoCodec::H264 * 100 + (int)HwAccelType::AMF, "h264_amf" },
    { (int)VideoCodec::HEVC * 100 + (int)HwAccelType::AMF, "hevc_amf" },
    { (int)VideoCodec::AV1  * 100 + (int)HwAccelType::AMF, "av1_amf" },
};

// ============================================================
// AVHWDeviceType → pbve::HwAccelType 変換テーブル
// ============================================================

static AVHWDeviceType hwAccelToAvType(HwAccelType type) {
    switch (type) {
        case HwAccelType::VideoToolbox: return AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
        case HwAccelType::D3D11VA:      return AV_HWDEVICE_TYPE_D3D11VA;
        case HwAccelType::QSV:          return AV_HWDEVICE_TYPE_QSV;
        case HwAccelType::NVENC:        return AV_HWDEVICE_TYPE_CUDA;
        case HwAccelType::AMF:          return AV_HWDEVICE_TYPE_D3D11VA;  // AMFはD3D11経由
        default:                        return AV_HWDEVICE_TYPE_NONE;
    }
}

// ============================================================
// Impl
// ============================================================

struct HwAccelManager::Impl {
    AVBufferRef* hwDeviceCtx = nullptr;
    HwAccelType activeType = HwAccelType::None;

    ~Impl() {
        if (hwDeviceCtx) {
            av_buffer_unref(&hwDeviceCtx);
        }
    }

    /// プラットフォームに応じてデフォルト優先順リストを返す
    std::vector<HwAccelType> getPlatformDefaults() const {
#if defined(__APPLE__)
        return { HwAccelType::VideoToolbox };
#elif defined(_WIN32)
        return { HwAccelType::D3D11VA, HwAccelType::QSV, HwAccelType::NVENC, HwAccelType::AMF };
#else
        return {};
#endif
    }

    /// 指定タイプが実際に利用可能かテストする
    bool testHwDevice(HwAccelType type) {
        auto avType = hwAccelToAvType(type);
        if (avType == AV_HWDEVICE_TYPE_NONE) return false;

        AVBufferRef* testCtx = nullptr;
        int ret = av_hwdevice_ctx_create(&testCtx, avType, nullptr, nullptr, 0);
        if (ret == 0 && testCtx) {
            av_buffer_unref(&testCtx);
            return true;
        }
        return false;
    }
};

// ============================================================
// HwAccelManager実装
// ============================================================

HwAccelManager::HwAccelManager() : m_impl(std::make_unique<Impl>()) {}
HwAccelManager::~HwAccelManager() {}

std::vector<HwAccelType> HwAccelManager::getAvailable() const {
    std::vector<HwAccelType> result;
    for (auto type : m_impl->getPlatformDefaults()) {
        if (m_impl->testHwDevice(type)) {
            result.push_back(type);
        }
    }
    return result;
}

bool HwAccelManager::isAvailable(HwAccelType type) const {
    return m_impl->testHwDevice(type);
}

bool HwAccelManager::initHwDevice(HwAccelType type) {
    // 既存コンテキストを解放
    if (m_impl->hwDeviceCtx) {
        av_buffer_unref(&m_impl->hwDeviceCtx);
        m_impl->hwDeviceCtx = nullptr;
        m_impl->activeType = HwAccelType::None;
    }

    auto avType = hwAccelToAvType(type);
    if (avType == AV_HWDEVICE_TYPE_NONE) return false;

    int ret = av_hwdevice_ctx_create(&m_impl->hwDeviceCtx, avType, nullptr, nullptr, 0);
    if (ret < 0) {
        char buf[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(ret, buf, sizeof(buf));
        return false;
    }

    m_impl->activeType = type;
    return true;
}

AVBufferRef* HwAccelManager::getHwDeviceContext() const {
    return m_impl->hwDeviceCtx;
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
    if (m_impl->hwDeviceCtx) {
        av_buffer_unref(&m_impl->hwDeviceCtx);
        m_impl->hwDeviceCtx = nullptr;
    }
    m_impl->activeType = HwAccelType::None;
}

} // namespace pbve
