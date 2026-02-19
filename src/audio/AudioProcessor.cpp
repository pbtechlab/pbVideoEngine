/**
 * @file AudioProcessor.cpp
 * @brief swresampleベース音声変換プロセッサ実装
 *
 * 対応変換:
 *  - サンプルレート: 任意 (libswresample SRC利用)
 *  - チャンネル数: 1〜64ch
 *  - ビット深度: U8/S16/S32/FLT/DBL （インターリーブ・平面）
 *  - インターリーブ ⇔ 平面変換
 *
 * FFmpeg AVChannelLayout対応:
 *  FFmpeg 5.1以降はAVChannelLayoutが主流。
 *  古いAPIのchannel_layoutフィールドとの互換性に注意。
 */

#include "pbVideoEngine/AudioProcessor.h"

extern "C" {
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/frame.h>
}

#include <stdexcept>

namespace pbve {

// ============================================================
// SampleFormat 変換
// ============================================================

static AVSampleFormat pbveToAvSampleFmt(SampleFormat fmt) {
    switch (fmt) {
        case SampleFormat::U8:   return AV_SAMPLE_FMT_U8;
        case SampleFormat::S16:  return AV_SAMPLE_FMT_S16;
        case SampleFormat::S32:  return AV_SAMPLE_FMT_S32;
        case SampleFormat::FLT:  return AV_SAMPLE_FMT_FLT;
        case SampleFormat::DBL:  return AV_SAMPLE_FMT_DBL;
        case SampleFormat::U8P:  return AV_SAMPLE_FMT_U8P;
        case SampleFormat::S16P: return AV_SAMPLE_FMT_S16P;
        case SampleFormat::S32P: return AV_SAMPLE_FMT_S32P;
        case SampleFormat::FLTP: return AV_SAMPLE_FMT_FLTP;
        case SampleFormat::DBLP: return AV_SAMPLE_FMT_DBLP;
        case SampleFormat::S64:  return AV_SAMPLE_FMT_S64;
        case SampleFormat::S64P: return AV_SAMPLE_FMT_S64P;
        default:                 return AV_SAMPLE_FMT_NONE;
    }
}

// ============================================================
// AudioProcessor::Impl
// ============================================================

struct AudioProcessor::Impl {
    SwrContext* swrCtx = nullptr;
    AudioConvertParams params;
    PbveError lastError = PbveError::None;
    double masterClockSec = 0.0;

    ~Impl() {
        if (swrCtx) swr_free(&swrCtx);
    }

    bool createSwr() {
        if (swrCtx) swr_free(&swrCtx);

        swrCtx = swr_alloc();
        if (!swrCtx) { lastError = PbveError::Unknown; return false; }

        AVSampleFormat srcFmt = pbveToAvSampleFmt(params.srcFormat);
        AVSampleFormat dstFmt = pbveToAvSampleFmt(params.dstFormat);

#if LIBSWRESAMPLE_VERSION_MAJOR >= 4
        // FFmpeg 5.1+ : AVChannelLayout API を使用
        AVChannelLayout srcLayout, dstLayout;
        av_channel_layout_default(&srcLayout, params.srcChannels);
        av_channel_layout_default(&dstLayout, params.dstChannels);

        av_opt_set_chlayout(swrCtx, "in_chlayout",  &srcLayout, 0);
        av_opt_set_chlayout(swrCtx, "out_chlayout", &dstLayout, 0);

        av_channel_layout_uninit(&srcLayout);
        av_channel_layout_uninit(&dstLayout);
#else
        // FFmpeg 4.x: 旧API
        av_opt_set_int(swrCtx, "in_channel_layout",
            params.srcChannelLayout ? params.srcChannelLayout
            : av_get_default_channel_layout(params.srcChannels), 0);
        av_opt_set_int(swrCtx, "out_channel_layout",
            params.dstChannelLayout ? params.dstChannelLayout
            : av_get_default_channel_layout(params.dstChannels), 0);
#endif

        av_opt_set_int(swrCtx, "in_sample_rate",  params.srcSampleRate, 0);
        av_opt_set_int(swrCtx, "out_sample_rate", params.dstSampleRate, 0);
        av_opt_set_sample_fmt(swrCtx, "in_sample_fmt",  srcFmt, 0);
        av_opt_set_sample_fmt(swrCtx, "out_sample_fmt", dstFmt, 0);

        int ret = swr_init(swrCtx);
        if (ret < 0) {
            swr_free(&swrCtx);
            lastError = PbveError::Unknown;
            return false;
        }
        return true;
    }
};

// ============================================================
// AudioProcessor 実装
// ============================================================

AudioProcessor::AudioProcessor() : m_impl(std::make_unique<Impl>()) {}
AudioProcessor::~AudioProcessor() { close(); }

bool AudioProcessor::init(const AudioConvertParams& params) {
    m_impl->params = params;
    return m_impl->createSwr();
}

AudioFrame AudioProcessor::convert(const AudioFrame& input) {
    auto& impl = *m_impl;
    if (!impl.swrCtx) return {};

    // マスタークロック更新
    impl.masterClockSec = input.presentationTimeSec();

    // 出力サンプル数を計算
    int64_t outSamples = av_rescale_rnd(
        swr_get_delay(impl.swrCtx, impl.params.srcSampleRate) + input.numSamples,
        impl.params.dstSampleRate,
        impl.params.srcSampleRate,
        AV_ROUND_UP);

    if (outSamples <= 0) return {};

    AVSampleFormat dstFmt = pbveToAvSampleFmt(impl.params.dstFormat);
    bool isPlanar = av_sample_fmt_is_planar(dstFmt);
    int numPlanes = isPlanar ? impl.params.dstChannels : 1;
    int bytesPerSample = av_get_bytes_per_sample(
        isPlanar ? av_get_packed_sample_fmt(dstFmt) : dstFmt);
    int bytesPerPlane = static_cast<int>(outSamples) * bytesPerSample *
        (isPlanar ? 1 : impl.params.dstChannels);

    // 出力バッファ確保
    AudioFrame output;
    output.pts = input.pts;
    output.timeBase = input.timeBase;
    output.sampleRate = impl.params.dstSampleRate;
    output.channels = impl.params.dstChannels;
    output.format = impl.params.dstFormat;
    output.data.resize(numPlanes);
    for (int i = 0; i < numPlanes; ++i) {
        output.data[i].resize(bytesPerPlane);
    }

    // srcデータポインタ構築
    std::vector<const uint8_t*> srcPtrs(numPlanes);
    for (int i = 0; i < (int)input.data.size() && i < numPlanes; ++i) {
        srcPtrs[i] = input.data[i].data();
    }

    // dstデータポインタ構築
    std::vector<uint8_t*> dstPtrs(numPlanes);
    for (int i = 0; i < numPlanes; ++i) {
        dstPtrs[i] = output.data[i].data();
    }

    int convertedSamples = swr_convert(
        impl.swrCtx,
        dstPtrs.data(),
        static_cast<int>(outSamples),
        srcPtrs.data(),
        input.numSamples);

    if (convertedSamples < 0) {
        impl.lastError = PbveError::Unknown;
        return {};
    }

    output.numSamples = convertedSamples;

    // 実際のサイズにトリミング
    int actualBytesPerPlane = convertedSamples * bytesPerSample *
        (isPlanar ? 1 : impl.params.dstChannels);
    for (int i = 0; i < numPlanes; ++i) {
        output.data[i].resize(actualBytesPerPlane);
    }

    return output;
}

AudioFrame AudioProcessor::flush() {
    auto& impl = *m_impl;
    if (!impl.swrCtx) return {};

    // 残留サンプル数を取得
    int64_t delay = swr_get_delay(impl.swrCtx, impl.params.srcSampleRate);
    if (delay <= 0) return {};

    AudioFrame dummy;
    dummy.sampleRate = impl.params.srcSampleRate;
    dummy.channels = impl.params.srcChannels;
    dummy.format = impl.params.srcFormat;
    dummy.numSamples = 0;
    dummy.data.resize(av_sample_fmt_is_planar(pbveToAvSampleFmt(impl.params.srcFormat))
        ? impl.params.srcChannels : 1);

    std::vector<const uint8_t*> srcPtrs(dummy.data.size(), nullptr);
    return convert(dummy);  // 空データでフラッシュ
}

double AudioProcessor::getMasterClockSeconds() const {
    return m_impl->masterClockSec;
}

void AudioProcessor::reset() {
    if (m_impl->swrCtx) {
        swr_free(&m_impl->swrCtx);
    }
    m_impl->createSwr();
    m_impl->masterClockSec = 0.0;
}

void AudioProcessor::close() {
    if (m_impl->swrCtx) {
        swr_free(&m_impl->swrCtx);
        m_impl->swrCtx = nullptr;
    }
}

PbveError AudioProcessor::getLastError() const { return m_impl->lastError; }

} // namespace pbve
