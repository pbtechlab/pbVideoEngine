#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/Encoder.h"

#include "providers/ProviderFactory.h"

namespace pbve {

struct VideoEncoder::Impl {
    std::unique_ptr<INativeVideoEncoder> provider;
    PbveError lastError = PbveError::None;
};

VideoEncoder::VideoEncoder() : m_impl(std::make_unique<Impl>()) {}
VideoEncoder::~VideoEncoder() { close(); }

bool VideoEncoder::init(const VideoEncodeSettings& settings,
                        HwAccelManager* hwAccelMgr) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformVideoEncoderProvider();
        if (m_impl->provider && m_impl->provider->init(settings, hwAccelMgr)) {
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    (void)settings;
    (void)hwAccelMgr;
    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

EncodedPacket VideoEncoder::encode(const VideoFrame& frame) {
    if (!m_impl->provider) return {};
    auto pkt = m_impl->provider->encode(frame);
    if (!pkt.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }
    return pkt;
}

EncodedPacket VideoEncoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

HwAccelType VideoEncoder::getActiveHwAccel() const {
    return m_impl->provider ? m_impl->provider->getActiveHwAccel() : HwAccelType::None;
}

std::string VideoEncoder::getEncoderName() const {
    return m_impl->provider ? m_impl->provider->getEncoderName() : std::string{};
}

PbveError VideoEncoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void VideoEncoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
}

struct AudioEncoder::Impl {
    std::unique_ptr<INativeAudioEncoder> provider;
    PbveError lastError = PbveError::None;
};

AudioEncoder::AudioEncoder() : m_impl(std::make_unique<Impl>()) {}
AudioEncoder::~AudioEncoder() { close(); }

bool AudioEncoder::init(const AudioEncodeSettings& settings) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformAudioEncoderProvider();
        if (m_impl->provider && m_impl->provider->init(settings)) {
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    (void)settings;
    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

EncodedPacket AudioEncoder::encode(const AudioFrame& frame) {
    if (!m_impl->provider) return {};
    auto pkt = m_impl->provider->encode(frame);
    if (!pkt.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }
    return pkt;
}

EncodedPacket AudioEncoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

std::string AudioEncoder::getEncoderName() const {
    return m_impl->provider ? m_impl->provider->getEncoderName() : std::string{};
}

PbveError AudioEncoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void AudioEncoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
}

} // namespace pbve
