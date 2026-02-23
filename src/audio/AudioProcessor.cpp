#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/AudioProcessor.h"
#include "pbVideoEngine/WSOLAProcessor.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

namespace pbve {
namespace {

bool isPlanarFmt(SampleFormat f) {
    switch (f) {
        case SampleFormat::U8P:
        case SampleFormat::S16P:
        case SampleFormat::S32P:
        case SampleFormat::FLTP:
        case SampleFormat::DBLP:
        case SampleFormat::S64P:
            return true;
        default:
            return false;
    }
}

int bytesPerSample(SampleFormat f) {
    switch (f) {
        case SampleFormat::U8:
        case SampleFormat::U8P:
            return 1;
        case SampleFormat::S16:
        case SampleFormat::S16P:
            return 2;
        case SampleFormat::S32:
        case SampleFormat::S32P:
        case SampleFormat::FLT:
        case SampleFormat::FLTP:
            return 4;
        case SampleFormat::DBL:
        case SampleFormat::DBLP:
        case SampleFormat::S64:
        case SampleFormat::S64P:
            return 8;
        default:
            return 0;
    }
}

bool isSupportedFmt(SampleFormat f) {
    switch (f) {
        case SampleFormat::U8:
        case SampleFormat::U8P:
        case SampleFormat::S16:
        case SampleFormat::S16P:
        case SampleFormat::S32:
        case SampleFormat::S32P:
        case SampleFormat::FLT:
        case SampleFormat::FLTP:
        case SampleFormat::DBL:
        case SampleFormat::DBLP:
        // S64/S64P も変換対象としてサポートする（64bit int のクランプ処理を含む）
        case SampleFormat::S64:
        case SampleFormat::S64P:
            return true;
        default:
            return false;
    }
}

template <typename T>
T clampCast(double v);

template <>
uint8_t clampCast<uint8_t>(double v) {
    const double s = std::clamp(v, 0.0, 1.0) * 255.0;
    return static_cast<uint8_t>(std::lround(s));
}

template <>
int16_t clampCast<int16_t>(double v) {
    const double s = std::clamp(v, -1.0, 1.0) * 32767.0;
    return static_cast<int16_t>(std::lround(s));
}

template <>
int32_t clampCast<int32_t>(double v) {
    const double s = std::clamp(v, -1.0, 1.0) * 2147483647.0;
    return static_cast<int32_t>(std::llround(s));
}

template <>
int64_t clampCast<int64_t>(double v) {
    // double の精度限界（53bit）に収まる最大整数値でクランプする
    const double maxVal = 9223372036854774784.0; // 2^63 - 1 を double で近似
    const double s = std::clamp(v, -1.0, 1.0) * maxVal;
    return static_cast<int64_t>(std::llround(s));
}

double readSampleAsNorm(const uint8_t* p, SampleFormat f) {
    switch (f) {
        case SampleFormat::U8:
        case SampleFormat::U8P:
            return (*p) / 255.0;
        case SampleFormat::S16:
        case SampleFormat::S16P:
            return std::clamp(static_cast<double>(*reinterpret_cast<const int16_t*>(p)) / 32768.0, -1.0, 1.0);
        case SampleFormat::S32:
        case SampleFormat::S32P:
            return std::clamp(static_cast<double>(*reinterpret_cast<const int32_t*>(p)) / 2147483648.0, -1.0, 1.0);
        case SampleFormat::FLT:
        case SampleFormat::FLTP:
            return std::clamp(static_cast<double>(*reinterpret_cast<const float*>(p)), -1.0, 1.0);
        case SampleFormat::DBL:
        case SampleFormat::DBLP:
            return std::clamp(*reinterpret_cast<const double*>(p), -1.0, 1.0);
        case SampleFormat::S64:
        case SampleFormat::S64P: {
            // 64bit 整数は double に変換すると精度が落ちるが、音声処理上は許容範囲内
            const double maxVal = 9223372036854774784.0; // 2^63 近似
            const int64_t raw = *reinterpret_cast<const int64_t*>(p);
            return std::clamp(static_cast<double>(raw) / maxVal, -1.0, 1.0);
        }
        default:
            return 0.0;
    }
}

void writeSampleFromNorm(uint8_t* p, SampleFormat f, double v) {
    switch (f) {
        case SampleFormat::U8:
        case SampleFormat::U8P:
            *p = clampCast<uint8_t>(v);
            break;
        case SampleFormat::S16:
        case SampleFormat::S16P:
            *reinterpret_cast<int16_t*>(p) = clampCast<int16_t>(v);
            break;
        case SampleFormat::S32:
        case SampleFormat::S32P:
            *reinterpret_cast<int32_t*>(p) = clampCast<int32_t>(v);
            break;
        case SampleFormat::FLT:
        case SampleFormat::FLTP:
            *reinterpret_cast<float*>(p) = static_cast<float>(std::clamp(v, -1.0, 1.0));
            break;
        case SampleFormat::DBL:
        case SampleFormat::DBLP:
            *reinterpret_cast<double*>(p) = std::clamp(v, -1.0, 1.0);
            break;
        case SampleFormat::S64:
        case SampleFormat::S64P:
            // 64bit 整数への書き込み（clampCast<int64_t> で範囲制限）
            *reinterpret_cast<int64_t*>(p) = clampCast<int64_t>(v);
            break;
        default:
            break;
    }
}

SampleFormat chooseFormat(SampleFormat preferred, SampleFormat fallback) {
    return preferred != SampleFormat::None ? preferred : fallback;
}

int chooseInt(int preferred, int fallback) {
    return preferred > 0 ? preferred : fallback;
}

} // namespace

struct AudioProcessor::Impl {
    AudioConvertParams params;
    PbveError lastError = PbveError::None;
    double masterClockSec = 0.0;
    bool initialized = false;

    // タイムストレッチ用（WSOLA）
    std::unique_ptr<WSOLAProcessor> wsola;
    double stretchRatio = 1.0;
    bool   stretchPreservePitch = true;
};

AudioProcessor::AudioProcessor() : m_impl(std::make_unique<Impl>()) {}
AudioProcessor::~AudioProcessor() { close(); }

bool AudioProcessor::init(const AudioConvertParams& params) {
    m_impl->params = params;
    m_impl->initialized = true;
    m_impl->lastError = PbveError::None;
    return true;
}

AudioFrame AudioProcessor::convert(const AudioFrame& input) {
    if (!m_impl->initialized || !input.isValid()) return {};

    m_impl->masterClockSec = input.presentationTimeSec();
    m_impl->lastError = PbveError::None;

    const int srcRate = chooseInt(m_impl->params.srcSampleRate, input.sampleRate);
    const int dstRate = chooseInt(m_impl->params.dstSampleRate, srcRate);
    const int srcCh = chooseInt(m_impl->params.srcChannels, input.channels);
    const int dstCh = chooseInt(m_impl->params.dstChannels, srcCh);
    const SampleFormat srcFmt = chooseFormat(m_impl->params.srcFormat, input.format);
    const SampleFormat dstFmt = chooseFormat(m_impl->params.dstFormat, srcFmt);

    if (srcRate <= 0 || dstRate <= 0 || srcCh <= 0 || dstCh <= 0 || input.numSamples <= 0) {
        m_impl->lastError = PbveError::InvalidArgument;
        return {};
    }
    if (!isSupportedFmt(srcFmt) || !isSupportedFmt(dstFmt)) {
        m_impl->lastError = PbveError::InvalidArgument;
        return {};
    }

    const bool srcPlanar = isPlanarFmt(srcFmt);
    const int srcBps = bytesPerSample(srcFmt);
    if (srcBps <= 0) {
        m_impl->lastError = PbveError::InvalidArgument;
        return {};
    }
    if (input.data.empty()) {
        m_impl->lastError = PbveError::InvalidArgument;
        return {};
    }

    std::vector<std::vector<double>> src(srcCh, std::vector<double>(input.numSamples, 0.0));
    for (int c = 0; c < srcCh; ++c) {
        for (int n = 0; n < input.numSamples; ++n) {
            const uint8_t* ptr = nullptr;
            if (srcPlanar) {
                if (c >= static_cast<int>(input.data.size())) continue;
                const auto& plane = input.data[c];
                const size_t off = static_cast<size_t>(n) * srcBps;
                if (off + srcBps > plane.size()) continue;
                ptr = plane.data() + off;
            } else {
                const auto& plane = input.data[0];
                const size_t off = (static_cast<size_t>(n) * srcCh + c) * srcBps;
                if (off + srcBps > plane.size()) continue;
                ptr = plane.data() + off;
            }
            src[c][n] = ptr ? readSampleAsNorm(ptr, srcFmt) : 0.0;
        }
    }

    std::vector<std::vector<double>> mixed(dstCh, std::vector<double>(input.numSamples, 0.0));
    if (srcCh == dstCh) {
        mixed = src;
    } else if (srcCh == 1 && dstCh >= 1) {
        for (int c = 0; c < dstCh; ++c) mixed[c] = src[0];
    } else if (srcCh >= 2 && dstCh == 1) {
        for (int n = 0; n < input.numSamples; ++n) {
            double sum = 0.0;
            for (int c = 0; c < srcCh; ++c) sum += src[c][n];
            mixed[0][n] = sum / srcCh;
        }
    } else {
        const int common = std::min(srcCh, dstCh);
        for (int c = 0; c < common; ++c) mixed[c] = src[c];
    }

    int outSamples = static_cast<int>(std::llround(static_cast<long double>(input.numSamples) * dstRate / srcRate));
    outSamples = std::max(1, outSamples);
    std::vector<std::vector<double>> resampled(dstCh, std::vector<double>(outSamples, 0.0));

    if (srcRate == dstRate || input.numSamples == 1) {
        for (int c = 0; c < dstCh; ++c) {
            if (outSamples == input.numSamples) {
                resampled[c] = mixed[c];
            } else {
                for (int n = 0; n < outSamples; ++n) {
                    const int idx = std::min(input.numSamples - 1, static_cast<int>((static_cast<long long>(n) * input.numSamples) / outSamples));
                    resampled[c][n] = mixed[c][idx];
                }
            }
        }
    } else {
        for (int c = 0; c < dstCh; ++c) {
            for (int n = 0; n < outSamples; ++n) {
                const long double srcPos = static_cast<long double>(n) * srcRate / dstRate;
                const int i0 = std::clamp(static_cast<int>(std::floor(srcPos)), 0, input.numSamples - 1);
                const int i1 = std::clamp(i0 + 1, 0, input.numSamples - 1);
                const long double frac = srcPos - i0;
                resampled[c][n] = static_cast<double>((1.0L - frac) * mixed[c][i0] + frac * mixed[c][i1]);
            }
        }
    }

    AudioFrame output;
    output.pts = input.pts;
    output.timeBase = input.timeBase;
    output.sampleRate = dstRate;
    output.channels = dstCh;
    output.numSamples = outSamples;
    output.format = dstFmt;
    output.channelLayout = m_impl->params.dstChannelLayout ? m_impl->params.dstChannelLayout : input.channelLayout;

    const bool dstPlanar = isPlanarFmt(dstFmt);
    const int dstBps = bytesPerSample(dstFmt);
    if (dstPlanar) {
        output.data.resize(dstCh);
        for (int c = 0; c < dstCh; ++c) {
            output.data[c].resize(static_cast<size_t>(outSamples) * dstBps);
            for (int n = 0; n < outSamples; ++n) {
                writeSampleFromNorm(output.data[c].data() + static_cast<size_t>(n) * dstBps, dstFmt, resampled[c][n]);
            }
        }
    } else {
        output.data.resize(1);
        output.data[0].resize(static_cast<size_t>(outSamples) * dstCh * dstBps);
        for (int n = 0; n < outSamples; ++n) {
            for (int c = 0; c < dstCh; ++c) {
                writeSampleFromNorm(
                    output.data[0].data() + (static_cast<size_t>(n) * dstCh + c) * dstBps,
                    dstFmt,
                    resampled[c][n]);
            }
        }
    }

    return output;
}

AudioFrame AudioProcessor::flush() {
    return {};
}

double AudioProcessor::getMasterClockSeconds() const {
    return m_impl->masterClockSec;
}

void AudioProcessor::reset() {
    m_impl->masterClockSec = 0.0;
    m_impl->lastError = PbveError::None;
    // WSOLA もリセットする
    if (m_impl->wsola) {
        m_impl->wsola->reset();
    }
}

void AudioProcessor::close() {
    m_impl->initialized = false;
    m_impl->wsola.reset();
}

PbveError AudioProcessor::getLastError() const { return m_impl->lastError; }

// ============================================================
// タイムストレッチ実装
// ============================================================

void AudioProcessor::setTimeStretch(double ratio, bool preservePitch) {
    m_impl->stretchRatio = ratio;
    m_impl->stretchPreservePitch = preservePitch;

    if (std::abs(ratio - 1.0) > 0.001) {
        // 1.0 から外れている場合は WSOLA プロセッサを初期化する
        if (!m_impl->wsola) {
            m_impl->wsola = std::make_unique<WSOLAProcessor>();
            // 変換後のサンプルレートとチャンネル数で初期化する
            const int sr  = m_impl->params.dstSampleRate  > 0
                            ? m_impl->params.dstSampleRate  : 44100;
            const int ch  = m_impl->params.dstChannels    > 0
                            ? m_impl->params.dstChannels    : 2;
            m_impl->wsola->init(sr, ch);
        }
        m_impl->wsola->setRatio(ratio, preservePitch);
    } else {
        // 等速に戻った場合は WSOLA プロセッサを解放する
        m_impl->wsola.reset();
    }
}

AudioFrame AudioProcessor::convertWithStretch(const AudioFrame& input) {
    // まず通常のフォーマット変換を行う
    AudioFrame converted = convert(input);
    if (!converted.isValid()) return {};

    // WSOLA プロセッサが有効でかつ等速でない場合のみストレッチを適用する
    if (m_impl->wsola && std::abs(m_impl->stretchRatio - 1.0) > 0.001) {
        return m_impl->wsola->process(converted);
    }

    return converted;
}

} // namespace pbve
