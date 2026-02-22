#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/Decoder.h"

#include "providers/ProviderFactory.h"

namespace pbve {

struct VideoDecoder::Impl {
    std::unique_ptr<INativeVideoDecoder> provider;
    PbveError lastError = PbveError::None;
};

VideoDecoder::VideoDecoder() : m_impl(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() { close(); }

bool VideoDecoder::init(const VideoStreamInfo& streamInfo,
                        HwAccelManager* hwAccelMgr,
                        const std::vector<HwAccelType>& priority) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformVideoDecoderProvider();
        if (m_impl->provider && m_impl->provider->init(streamInfo, hwAccelMgr, priority)) {
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    (void)hwAccelMgr;
    (void)priority;
    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

void VideoDecoder::flush() {
    if (m_impl->provider) {
        m_impl->provider->flush();
    }
}

VideoFrame VideoDecoder::sendPacketAndReceiveFrame(const RawPacket& packet) {
    if (!m_impl->provider) return {};
    auto frame = m_impl->provider->sendPacketAndReceiveFrame(packet);
    if (!frame.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }
    return frame;
}

VideoFrame VideoDecoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

HwAccelType VideoDecoder::getActiveHwAccel() const {
    return m_impl->provider ? m_impl->provider->getActiveHwAccel() : HwAccelType::None;
}

std::string VideoDecoder::getDecoderName() const {
    return m_impl->provider ? m_impl->provider->getDecoderName() : std::string{};
}

PbveError VideoDecoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void VideoDecoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
}

struct AudioDecoder::Impl {
    std::unique_ptr<INativeAudioDecoder> provider;
    PbveError lastError = PbveError::None;
};

AudioDecoder::AudioDecoder() : m_impl(std::make_unique<Impl>()) {}
AudioDecoder::~AudioDecoder() { close(); }

bool AudioDecoder::init(const AudioStreamInfo& streamInfo) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformAudioDecoderProvider();
        if (m_impl->provider && m_impl->provider->init(streamInfo)) {
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

void AudioDecoder::flush() {
    if (m_impl->provider) {
        m_impl->provider->flush();
    }
}

AudioFrame AudioDecoder::sendPacketAndReceiveFrame(const RawPacket& packet) {
    if (!m_impl->provider) return {};
    auto frame = m_impl->provider->sendPacketAndReceiveFrame(packet);
    if (!frame.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }
    return frame;
}

AudioFrame AudioDecoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

std::string AudioDecoder::getDecoderName() const {
    return m_impl->provider ? m_impl->provider->getDecoderName() : std::string{};
}

PbveError AudioDecoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void AudioDecoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
}

} // namespace pbve
