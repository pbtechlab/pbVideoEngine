/**
 * @file Decoder.cpp
 * @brief 動画・音声デコーダ実装
 *
 * HW優先デコード戦略:
 *  1. 優先順位リストの先頭HWアクセルでデコーダ名を取得
 *  2. avcodec_find_decoder_by_name() で試みる
 *  3. 失敗（デコーダ不存在 or HWデバイス初期化失敗）ならSWデコーダにフォールバック
 *
 * HWフレーム転送:
 *  HWデコーダがAVFrame::formatとしてAV_PIX_FMT_VIDEOTOOLBOX等を返した場合、
 *  av_hwframe_transfer_data() でSWフレームにコピーしてから返す。
 *  HWフレームをそのまま使うパスも将来対応予定（isHwFrame=trueで保持）。
 */

#include "pbVideoEngine/Decoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
}

#include <vector>
#include <string>

namespace pbve {

// ============================================================
// ピクセルフォーマット変換
// ============================================================

static PixelFormat avPixFmtToPbve(AVPixelFormat fmt) {
    switch (fmt) {
        case AV_PIX_FMT_YUV420P:    return PixelFormat::YUV420P;
        case AV_PIX_FMT_YUV422P:    return PixelFormat::YUV422P;
        case AV_PIX_FMT_YUV444P:    return PixelFormat::YUV444P;
        case AV_PIX_FMT_YUV420P10LE: return PixelFormat::YUV420P10LE;
        case AV_PIX_FMT_YUV422P10LE: return PixelFormat::YUV422P10LE;
        case AV_PIX_FMT_NV12:       return PixelFormat::NV12;
        case AV_PIX_FMT_NV21:       return PixelFormat::NV21;
        case AV_PIX_FMT_P010LE:     return PixelFormat::P010LE;
        case AV_PIX_FMT_BGRA:       return PixelFormat::BGRA;
        case AV_PIX_FMT_RGBA:       return PixelFormat::RGBA;
        case AV_PIX_FMT_VIDEOTOOLBOX: return PixelFormat::VIDEOTOOLBOX;
        case AV_PIX_FMT_D3D11:      return PixelFormat::D3D11;
        case AV_PIX_FMT_CUDA:       return PixelFormat::CUDA;
        default:                    return PixelFormat::None;
    }
}

static SampleFormat avSampleFmtToPbve(AVSampleFormat fmt) {
    switch (fmt) {
        case AV_SAMPLE_FMT_U8:   return SampleFormat::U8;
        case AV_SAMPLE_FMT_S16:  return SampleFormat::S16;
        case AV_SAMPLE_FMT_S32:  return SampleFormat::S32;
        case AV_SAMPLE_FMT_FLT:  return SampleFormat::FLT;
        case AV_SAMPLE_FMT_DBL:  return SampleFormat::DBL;
        case AV_SAMPLE_FMT_U8P:  return SampleFormat::U8P;
        case AV_SAMPLE_FMT_S16P: return SampleFormat::S16P;
        case AV_SAMPLE_FMT_S32P: return SampleFormat::S32P;
        case AV_SAMPLE_FMT_FLTP: return SampleFormat::FLTP;
        case AV_SAMPLE_FMT_DBLP: return SampleFormat::DBLP;
        case AV_SAMPLE_FMT_S64:  return SampleFormat::S64;
        case AV_SAMPLE_FMT_S64P: return SampleFormat::S64P;
        default:                 return SampleFormat::None;
    }
}

// ============================================================
// VideoDecoder::Impl
// ============================================================

struct VideoDecoder::Impl {
    AVCodecContext* codecCtx = nullptr;
    AVFrame* hwFrame = nullptr;   ///< HW転送用一時フレーム
    AVFrame* swFrame = nullptr;   ///< SW出力フレーム
    AVFrame* decFrame = nullptr;  ///< デコード出力フレーム
    HwAccelType activeHwAccel = HwAccelType::None;
    std::string decoderName;
    PbveError lastError = PbveError::None;
    TimeBase streamTimeBase;

    ~Impl() {
        if (swFrame)  av_frame_free(&swFrame);
        if (hwFrame)  av_frame_free(&hwFrame);
        if (decFrame) av_frame_free(&decFrame);
        if (codecCtx) avcodec_free_context(&codecCtx);
    }

    /// デコードしたAVFrameをVideoFrameに変換する
    VideoFrame avFrameToVideoFrame(AVFrame* frame) {
        VideoFrame vf;
        vf.pts = frame->pts;
        vf.timeBase = streamTimeBase;
        vf.width = frame->width;
        vf.height = frame->height;
        vf.format = avPixFmtToPbve((AVPixelFormat)frame->format);

        // HWフレームの場合はSWへ転送
        if (frame->format == AV_PIX_FMT_VIDEOTOOLBOX ||
            frame->format == AV_PIX_FMT_D3D11 ||
            frame->format == AV_PIX_FMT_CUDA)
        {
            if (!swFrame) swFrame = av_frame_alloc();
            swFrame->format = AV_PIX_FMT_NV12;  // VideoToolboxはNV12を推奨

            int ret = av_hwframe_transfer_data(swFrame, frame, 0);
            if (ret < 0) {
                lastError = PbveError::HwAccelFailed;
                return {};
            }
            av_frame_copy_props(swFrame, frame);
            frame = swFrame;
            vf.format = avPixFmtToPbve((AVPixelFormat)frame->format);
        }

        // データ平面をコピー
        vf.width  = frame->width;
        vf.height = frame->height;
        int numPlanes = av_pix_fmt_count_planes((AVPixelFormat)frame->format);
        vf.data.resize(numPlanes);
        vf.linesize.resize(numPlanes);
        for (int i = 0; i < numPlanes; ++i) {
            vf.data[i]     = frame->data[i];
            vf.linesize[i] = frame->linesize[i];
        }
        // 注意: dataはframe内のポインタをそのまま返している。
        // 呼び出し元がフレームを保持するためにはコピーが必要。
        // 本実装では簡略化のためポインタ共有とし、
        // 本番実装ではAVFrameをshared_ptrで管理することを推奨。

        return vf;
    }
};

// ============================================================
// VideoDecoder 実装
// ============================================================

VideoDecoder::VideoDecoder() : m_impl(std::make_unique<Impl>()) {}
VideoDecoder::~VideoDecoder() { close(); }

bool VideoDecoder::init(AVStream* stream, HwAccelManager* hwAccelMgr,
                        const std::vector<HwAccelType>& priority)
{
    auto& impl = *m_impl;

    // ストリームのタイムベースを保存
    impl.streamTimeBase = { stream->time_base.num, stream->time_base.den };

    const AVCodec* codec = nullptr;
    bool useHw = false;

    // HWデコーダ試行
    if (hwAccelMgr && !priority.empty()) {
        for (auto hwType : priority) {
            if (!hwAccelMgr->isAvailable(hwType)) continue;

            // コーデック種別を特定（codecpar->codec_idから）
            VideoCodec vcType = VideoCodec::None;
            switch (stream->codecpar->codec_id) {
                case AV_CODEC_ID_H264:        vcType = VideoCodec::H264; break;
                case AV_CODEC_ID_HEVC:        vcType = VideoCodec::HEVC; break;
                case AV_CODEC_ID_PRORES:      vcType = VideoCodec::ProRes; break;
                case AV_CODEC_ID_VP9:         vcType = VideoCodec::VP9; break;
                case AV_CODEC_ID_AV1:         vcType = VideoCodec::AV1; break;
                case AV_CODEC_ID_WMV3:        vcType = VideoCodec::WMV3; break;
                case AV_CODEC_ID_MPEG2VIDEO:  vcType = VideoCodec::MPEG2Video; break;
                default: break;
            }
            if (vcType == VideoCodec::None) break;

            std::string hwDecName = hwAccelMgr->getHwDecoderName(vcType, hwType);
            if (hwDecName.empty()) continue;

            codec = avcodec_find_decoder_by_name(hwDecName.c_str());
            if (codec) {
                // HWデバイス初期化
                if (hwAccelMgr->initHwDevice(hwType)) {
                    impl.activeHwAccel = hwType;
                    impl.decoderName = hwDecName;
                    useHw = true;
                    break;
                }
                codec = nullptr;
            }
        }
    }

    // SWフォールバック
    if (!codec) {
        codec = avcodec_find_decoder(stream->codecpar->codec_id);
        if (!codec) {
            impl.lastError = PbveError::CodecNotFound;
            return false;
        }
        impl.activeHwAccel = HwAccelType::None;
        impl.decoderName = codec->name;
    }

    // AVCodecContextを開く
    impl.codecCtx = avcodec_alloc_context3(codec);
    if (!impl.codecCtx) {
        impl.lastError = PbveError::CodecNotFound;
        return false;
    }

    int ret = avcodec_parameters_to_context(impl.codecCtx, stream->codecpar);
    if (ret < 0) {
        impl.lastError = PbveError::CodecNotFound;
        return false;
    }

    // HWデバイスコンテキスト設定
    if (useHw && hwAccelMgr && hwAccelMgr->getHwDeviceContext()) {
        impl.codecCtx->hw_device_ctx = av_buffer_ref(hwAccelMgr->getHwDeviceContext());
    }

    // マルチスレッドデコード
    impl.codecCtx->thread_count = 0;  // 0=自動（CPUコア数に応じて設定）
    impl.codecCtx->thread_type  = FF_THREAD_FRAME | FF_THREAD_SLICE;

    ret = avcodec_open2(impl.codecCtx, codec, nullptr);
    if (ret < 0) {
        // HWで失敗 → SWリトライ
        if (useHw) {
            avcodec_free_context(&impl.codecCtx);
            impl.activeHwAccel = HwAccelType::None;

            codec = avcodec_find_decoder(stream->codecpar->codec_id);
            if (!codec) { impl.lastError = PbveError::CodecNotFound; return false; }

            impl.codecCtx = avcodec_alloc_context3(codec);
            avcodec_parameters_to_context(impl.codecCtx, stream->codecpar);
            impl.codecCtx->thread_count = 0;

            ret = avcodec_open2(impl.codecCtx, codec, nullptr);
            if (ret < 0) { impl.lastError = PbveError::CodecNotFound; return false; }
            impl.decoderName = std::string(codec->name) + " (SW fallback)";
        } else {
            impl.lastError = PbveError::CodecNotFound;
            return false;
        }
    }

    impl.decFrame = av_frame_alloc();
    return true;
}

void VideoDecoder::flush() {
    if (m_impl->codecCtx) {
        avcodec_flush_buffers(m_impl->codecCtx);
    }
    if (m_impl->swFrame) {
        av_frame_unref(m_impl->swFrame);
    }
}

VideoFrame VideoDecoder::sendPacketAndReceiveFrame(const RawPacket& pkt) {
    auto& impl = *m_impl;
    if (!impl.codecCtx || !impl.decFrame) return {};

    // パケットを構築してデコーダに送る
    AVPacket* avPkt = av_packet_alloc();
    avPkt->data = const_cast<uint8_t*>(pkt.data.data());
    avPkt->size = static_cast<int>(pkt.data.size());
    avPkt->pts  = pkt.pts;
    avPkt->dts  = pkt.dts;
    avPkt->duration = pkt.duration;

    int ret = avcodec_send_packet(impl.codecCtx, avPkt);
    av_packet_free(&avPkt);

    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        impl.lastError = PbveError::DecodeFailed;
        return {};
    }

    ret = avcodec_receive_frame(impl.codecCtx, impl.decFrame);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        return {};
    }
    if (ret < 0) {
        impl.lastError = PbveError::DecodeFailed;
        return {};
    }

    auto vf = impl.avFrameToVideoFrame(impl.decFrame);
    av_frame_unref(impl.decFrame);
    return vf;
}

VideoFrame VideoDecoder::drain() {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};

    // EOS通知
    avcodec_send_packet(impl.codecCtx, nullptr);

    int ret = avcodec_receive_frame(impl.codecCtx, impl.decFrame);
    if (ret != 0) return {};

    auto vf = impl.avFrameToVideoFrame(impl.decFrame);
    av_frame_unref(impl.decFrame);
    return vf;
}

HwAccelType VideoDecoder::getActiveHwAccel() const { return m_impl->activeHwAccel; }
std::string VideoDecoder::getDecoderName() const { return m_impl->decoderName; }
PbveError VideoDecoder::getLastError() const { return m_impl->lastError; }

void VideoDecoder::close() {
    if (m_impl->codecCtx) {
        avcodec_free_context(&m_impl->codecCtx);
    }
    if (m_impl->swFrame)  av_frame_free(&m_impl->swFrame);
    if (m_impl->hwFrame)  av_frame_free(&m_impl->hwFrame);
    if (m_impl->decFrame) av_frame_free(&m_impl->decFrame);
    m_impl->swFrame = m_impl->hwFrame = m_impl->decFrame = nullptr;
    m_impl->codecCtx = nullptr;
}

// ============================================================
// AudioDecoder::Impl
// ============================================================

struct AudioDecoder::Impl {
    AVCodecContext* codecCtx = nullptr;
    AVFrame* frame = nullptr;
    PbveError lastError = PbveError::None;
    std::string decoderName;
    TimeBase streamTimeBase;

    ~Impl() {
        if (frame)    av_frame_free(&frame);
        if (codecCtx) avcodec_free_context(&codecCtx);
    }

    AudioFrame avFrameToAudioFrame(AVFrame* f) {
        AudioFrame af;
        af.pts = f->pts;
        af.timeBase = streamTimeBase;
        af.sampleRate = f->sample_rate;
        af.numSamples = f->nb_samples;
        af.format = avSampleFmtToPbve((AVSampleFormat)f->format);

#if LIBAVUTIL_VERSION_MAJOR >= 58
        af.channels = f->ch_layout.nb_channels;
        af.channelLayout = 0; // ch_layout は AV_CH_LAYOUT_* とは別構造体のため要変換
#else
        af.channels = f->channels;
        af.channelLayout = f->channel_layout;
#endif

        int numPlanes = av_sample_fmt_is_planar((AVSampleFormat)f->format) ? af.channels : 1;
        int bytesPerPlane = f->nb_samples *
            av_get_bytes_per_sample((AVSampleFormat)f->format) *
            (av_sample_fmt_is_planar((AVSampleFormat)f->format) ? 1 : af.channels);

        af.data.resize(numPlanes);
        for (int i = 0; i < numPlanes; ++i) {
            af.data[i].assign(f->data[i], f->data[i] + bytesPerPlane);
        }
        return af;
    }
};

// ============================================================
// AudioDecoder 実装
// ============================================================

AudioDecoder::AudioDecoder() : m_impl(std::make_unique<Impl>()) {}
AudioDecoder::~AudioDecoder() { close(); }

bool AudioDecoder::init(AVStream* stream) {
    auto& impl = *m_impl;
    impl.streamTimeBase = { stream->time_base.num, stream->time_base.den };

    const AVCodec* codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) { impl.lastError = PbveError::CodecNotFound; return false; }

    impl.codecCtx = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(impl.codecCtx, stream->codecpar);

    int ret = avcodec_open2(impl.codecCtx, codec, nullptr);
    if (ret < 0) { impl.lastError = PbveError::CodecNotFound; return false; }

    impl.decoderName = codec->name;
    impl.frame = av_frame_alloc();
    return true;
}

void AudioDecoder::flush() {
    if (m_impl->codecCtx) avcodec_flush_buffers(m_impl->codecCtx);
}

AudioFrame AudioDecoder::sendPacketAndReceiveFrame(const RawPacket& pkt) {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};

    AVPacket* avPkt = av_packet_alloc();
    avPkt->data = const_cast<uint8_t*>(pkt.data.data());
    avPkt->size = static_cast<int>(pkt.data.size());
    avPkt->pts  = pkt.pts;
    avPkt->dts  = pkt.dts;

    int ret = avcodec_send_packet(impl.codecCtx, avPkt);
    av_packet_free(&avPkt);

    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        impl.lastError = PbveError::DecodeFailed;
        return {};
    }

    ret = avcodec_receive_frame(impl.codecCtx, impl.frame);
    if (ret != 0) return {};

    auto af = impl.avFrameToAudioFrame(impl.frame);
    av_frame_unref(impl.frame);
    return af;
}

AudioFrame AudioDecoder::drain() {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};

    avcodec_send_packet(impl.codecCtx, nullptr);
    int ret = avcodec_receive_frame(impl.codecCtx, impl.frame);
    if (ret != 0) return {};

    auto af = impl.avFrameToAudioFrame(impl.frame);
    av_frame_unref(impl.frame);
    return af;
}

std::string AudioDecoder::getDecoderName() const { return m_impl->decoderName; }
PbveError AudioDecoder::getLastError() const { return m_impl->lastError; }

void AudioDecoder::close() {
    if (m_impl->frame)    av_frame_free(&m_impl->frame);
    if (m_impl->codecCtx) avcodec_free_context(&m_impl->codecCtx);
    m_impl->frame = nullptr;
    m_impl->codecCtx = nullptr;
}

} // namespace pbve
