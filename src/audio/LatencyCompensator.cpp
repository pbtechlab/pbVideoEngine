/**
 * @file LatencyCompensator.cpp
 * @brief 音声レイテンシ補正実装
 */

#include "pbVideoEngine/LatencyCompensator.h"
#include <cmath>

namespace pbve {

struct LatencyCompensator::Impl {
    int64_t latencySamples = 0;      ///< 補正量（サンプル数）
    int     sampleRate     = 44100;  ///< 音声サンプルレート [Hz]
};

LatencyCompensator::LatencyCompensator()
    : m_impl(std::make_unique<Impl>()) {}

LatencyCompensator::~LatencyCompensator() = default;

void LatencyCompensator::setAudioLatencySamples(int64_t samples) {
    m_impl->latencySamples = samples;
}

int64_t LatencyCompensator::getAudioLatencySamples() const {
    return m_impl->latencySamples;
}

void LatencyCompensator::setSampleRate(int sampleRate) {
    if (sampleRate > 0) {
        m_impl->sampleRate = sampleRate;
    }
}

double LatencyCompensator::getLatencySeconds() const {
    return static_cast<double>(m_impl->latencySamples) / m_impl->sampleRate;
}

int64_t LatencyCompensator::compensateVideoPts(int64_t videoPts,
                                                const TimeBase& videoTimeBase) const {
    if (m_impl->latencySamples == 0) return videoPts;

    // レイテンシを秒換算してからPTSオフセットを計算する
    // （1秒 = timeBase.den / timeBase.num PTS単位）
    double latencySec = getLatencySeconds();
    int64_t ptsOffset = static_cast<int64_t>(
        latencySec * videoTimeBase.den / videoTimeBase.num);
    return videoPts + ptsOffset;
}

int64_t LatencyCompensator::getAudioPts(int64_t audioPts) const {
    // 音声はマスタークロックなので補正しない
    return audioPts;
}

void LatencyCompensator::reset() {
    m_impl->latencySamples = 0;
}

} // namespace pbve
