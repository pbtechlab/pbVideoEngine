/**
 * @file Encoder.cpp
 * @brief 動画・音声エンコーダ + Muxer実装
 *
 * HWエンコード戦略:
 *  macOS:   h264_videotoolbox / hevc_videotoolbox → SWフォールバック
 *  Windows: h264_nvenc / h264_qsv / h264_amf → SWフォールバック（libx264は禁止）
 *
 * SWエンコーダ（LGPL安全）:
 *  H.264:  libx264はGPLのため禁止 → HWエンコード専用（HW非対応時はエラー通知）
 *  HEVC:   libx265はGPLのため禁止 → HWエンコード専用
 *  ProRes: prores_ks (FFmpeg native, LGPL) ← VideoToolboxのFFmpegエンコーダは存在しない
 *  VP8/9:  libvpx (LGPL)
 *  AV1:    libaom-av1 (Apache 2.0 = LGPL v3互換) / libsvtav1 (BSD)
 *  AAC:    aac (FFmpeg native) ← libfdk-aacはnonfreeで禁止
 *  MP3:    libmp3lame は LGPL → 利用可能（特許失効済み2017）
 *  Opus:   libopus (BSD)
 *  FLAC:   flac (LGPL)
 *  ALAC:   alac (FFmpeg native, LGPL) ← 32bit入力は24bitへ変換される点に注意
 */

#include "pbVideoEngine/Encoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libavutil/hwcontext.h>
#include <libavutil/frame.h>
}

#include <sstream>

namespace pbve {

// ============================================================
// VideoCodec → SWエンコーダ名マッピング（LGPL安全）
// ============================================================

static std::string getSwEncoderName(VideoCodec codec) {
    switch (codec) {
        // H.264のSWエンコーダ:
        // libx264はGPLのため禁止。
        // FFmpeg内蔵 "libx264" なしの場合は h264_videotoolbox (mac) 等のHW専用
        // ここではフォールバックとしてFFmpeg nativeのMJPEGやProResを使うか空を返す
        case VideoCodec::H264:       return "";        // HW必須（SWはlibx264=GPL禁止）
        case VideoCodec::HEVC:       return "";        // HW必須（SWはlibx265=GPL禁止）
        case VideoCodec::ProRes:     return "prores_ks";  // FFmpeg native (LGPL)
        case VideoCodec::VP8:        return "libvpx";     // libvpx (LGPL)
        case VideoCodec::VP9:        return "libvpx-vp9"; // libvpx (LGPL)
        case VideoCodec::AV1:        return "libaom-av1"; // libaom (LGPL)
        case VideoCodec::MPEG2Video: return "mpeg2video";  // FFmpeg native
        case VideoCodec::MPEG4:      return "mpeg4";       // FFmpeg native
        case VideoCodec::WMV3:       return "wmv2";        // FFmpeg native
        case VideoCodec::MJPEG:      return "mjpeg";       // FFmpeg native
        default: return "";
    }
}

// ============================================================
// VideoEncoder::Impl
// ============================================================

struct VideoEncoder::Impl {
    AVCodecContext* codecCtx = nullptr;
    AVFrame* hwFrame = nullptr;   ///< HWアップロード用フレーム
    HwAccelType activeHwAccel = HwAccelType::None;
    std::string encoderName;
    PbveError lastError = PbveError::None;
    int streamIndex = -1;
    TimeBase streamTimeBase;

    ~Impl() {
        if (hwFrame)  av_frame_free(&hwFrame);
        if (codecCtx) avcodec_free_context(&codecCtx);
    }

    bool initContext(const AVCodec* codec,
                     const VideoEncodeSettings& settings,
                     AVFormatContext* outFmtCtx)
    {
        codecCtx = avcodec_alloc_context3(codec);
        if (!codecCtx) return false;

        // 基本パラメータ
        codecCtx->width   = settings.width;
        codecCtx->height  = settings.height;
        codecCtx->bit_rate = settings.bitrate;
        codecCtx->gop_size = 12;

        // タイムベース・フレームレート設定
        if (settings.frameRate.num > 0 && settings.frameRate.den > 0) {
            codecCtx->time_base = { settings.frameRate.den, settings.frameRate.num };
            codecCtx->framerate = { settings.frameRate.num, settings.frameRate.den };
        } else {
            codecCtx->time_base = { 1, 25 };
            codecCtx->framerate = { 25, 1 };
        }

        // ピクセルフォーマット
        if (settings.pixelFormat != PixelFormat::None) {
            // PixelFormat → AVPixelFormat変換（簡略）
            codecCtx->pix_fmt = AV_PIX_FMT_YUV420P;
        } else {
            codecCtx->pix_fmt = AV_PIX_FMT_YUV420P;
        }

        // コーデック別設定
        if (settings.codec == VideoCodec::H264 ||
            settings.codec == VideoCodec::HEVC)
        {
            // HWエンコーダの場合はCRF設定できない（HW固有オプション使用）
            if (activeHwAccel == HwAccelType::None) {
                av_opt_set_int(codecCtx->priv_data, "crf", settings.crf, 0);
            } else {
                // NVENC: rc=vbr_hq, cq=23
                av_opt_set_int(codecCtx->priv_data, "rc", 0, 0);
            }
        }
        if (settings.codec == VideoCodec::ProRes) {
            // ProRes profile設定
            av_opt_set_int(codecCtx->priv_data, "profile",
                (int)settings.proResProfile, 0);
            codecCtx->pix_fmt = AV_PIX_FMT_YUV422P10LE;  // ProRes標準
        }

        // MP4コンテナ向け: グローバルヘッダ
        if (outFmtCtx && outFmtCtx->oformat &&
            (outFmtCtx->oformat->flags & AVFMT_GLOBALHEADER))
        {
            codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        }

        // ストリーム追加
        AVStream* st = avformat_new_stream(outFmtCtx, nullptr);
        if (!st) return false;
        streamIndex = st->index;

        int ret = avcodec_open2(codecCtx, codec, nullptr);
        if (ret < 0) return false;

        avcodec_parameters_from_context(st->codecpar, codecCtx);
        st->time_base = codecCtx->time_base;
        streamTimeBase = { codecCtx->time_base.num, codecCtx->time_base.den };

        return true;
    }
};

// ============================================================
// VideoEncoder 実装
// ============================================================

VideoEncoder::VideoEncoder() : m_impl(std::make_unique<Impl>()) {}
VideoEncoder::~VideoEncoder() { close(); }

bool VideoEncoder::init(const VideoEncodeSettings& settings,
                        HwAccelManager* hwAccelMgr,
                        AVFormatContext* outFmtCtx)
{
    auto& impl = *m_impl;

    const AVCodec* codec = nullptr;

    // HWエンコーダ試行
    if (hwAccelMgr && settings.preferredHwAccel != HwAccelType::None) {
        std::string hwEncName = hwAccelMgr->getHwEncoderName(
            settings.codec, settings.preferredHwAccel);
        if (!hwEncName.empty()) {
            codec = avcodec_find_encoder_by_name(hwEncName.c_str());
            if (codec && hwAccelMgr->initHwDevice(settings.preferredHwAccel)) {
                impl.activeHwAccel = settings.preferredHwAccel;
                impl.encoderName = hwEncName;
            } else {
                codec = nullptr;
            }
        }
    }

    // プラットフォーム自動HW選択
    if (!codec && hwAccelMgr && settings.allowHwFallback) {
        auto available = hwAccelMgr->getAvailable();
        for (auto hwType : available) {
            std::string hwEncName = hwAccelMgr->getHwEncoderName(settings.codec, hwType);
            if (hwEncName.empty()) continue;
            codec = avcodec_find_encoder_by_name(hwEncName.c_str());
            if (codec && hwAccelMgr->initHwDevice(hwType)) {
                impl.activeHwAccel = hwType;
                impl.encoderName = hwEncName;
                break;
            }
            codec = nullptr;
        }
    }

    // SWフォールバック
    if (!codec) {
        std::string swName = getSwEncoderName(settings.codec);
        if (swName.empty()) {
            // SWエンコーダなし（H.264/HEVCはHW必須）
            impl.lastError = PbveError::CodecNotFound;
            return false;
        }
        codec = avcodec_find_encoder_by_name(swName.c_str());
        if (!codec) {
            // エンコーダ名でも検索失敗ならAVCodecIDで試みる
            AVCodecID codecId = AV_CODEC_ID_NONE;
            switch (settings.codec) {
                case VideoCodec::VP8:  codecId = AV_CODEC_ID_VP8; break;
                case VideoCodec::VP9:  codecId = AV_CODEC_ID_VP9; break;
                case VideoCodec::AV1:  codecId = AV_CODEC_ID_AV1; break;
                case VideoCodec::ProRes: codecId = AV_CODEC_ID_PRORES; break;
                case VideoCodec::MPEG2Video: codecId = AV_CODEC_ID_MPEG2VIDEO; break;
                default: break;
            }
            if (codecId != AV_CODEC_ID_NONE) {
                codec = avcodec_find_encoder(codecId);
            }
        }
        if (!codec) {
            impl.lastError = PbveError::CodecNotFound;
            return false;
        }
        impl.activeHwAccel = HwAccelType::None;
        impl.encoderName = codec->name;
    }

    return impl.initContext(codec, settings, outFmtCtx);
}

EncodedPacket VideoEncoder::encode(const VideoFrame& frame) {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};

    AVFrame* avf = av_frame_alloc();
    avf->format = impl.codecCtx->pix_fmt;
    avf->width  = impl.codecCtx->width;
    avf->height = impl.codecCtx->height;
    avf->pts    = frame.pts;

    for (int i = 0; i < (int)frame.data.size() && i < AV_NUM_DATA_POINTERS; ++i) {
        avf->data[i]     = frame.data[i];
        avf->linesize[i] = frame.linesize[i];
    }

    int ret = avcodec_send_frame(impl.codecCtx, avf);
    av_frame_free(&avf);

    if (ret < 0 && ret != AVERROR(EAGAIN)) {
        impl.lastError = PbveError::EncodeFailed;
        return {};
    }

    AVPacket* pkt = av_packet_alloc();
    ret = avcodec_receive_packet(impl.codecCtx, pkt);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
        av_packet_free(&pkt);
        return {};
    }
    if (ret < 0) {
        av_packet_free(&pkt);
        impl.lastError = PbveError::EncodeFailed;
        return {};
    }

    EncodedPacket ep;
    ep.streamIndex = impl.streamIndex;
    ep.pts = pkt->pts;
    ep.dts = pkt->dts;
    ep.duration = pkt->duration;
    ep.timeBase = impl.streamTimeBase;
    ep.isKeyFrame = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
    ep.data.assign(pkt->data, pkt->data + pkt->size);
    av_packet_free(&pkt);
    return ep;
}

EncodedPacket VideoEncoder::drain() {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};
    avcodec_send_frame(impl.codecCtx, nullptr);

    AVPacket* pkt = av_packet_alloc();
    int ret = avcodec_receive_packet(impl.codecCtx, pkt);
    if (ret != 0) { av_packet_free(&pkt); return {}; }

    EncodedPacket ep;
    ep.streamIndex = impl.streamIndex;
    ep.pts = pkt->pts;
    ep.dts = pkt->dts;
    ep.duration = pkt->duration;
    ep.timeBase = impl.streamTimeBase;
    ep.isKeyFrame = (pkt->flags & AV_PKT_FLAG_KEY) != 0;
    ep.data.assign(pkt->data, pkt->data + pkt->size);
    av_packet_free(&pkt);
    return ep;
}

HwAccelType VideoEncoder::getActiveHwAccel() const { return m_impl->activeHwAccel; }
std::string VideoEncoder::getEncoderName() const { return m_impl->encoderName; }
PbveError VideoEncoder::getLastError() const { return m_impl->lastError; }

void VideoEncoder::close() {
    if (m_impl->hwFrame)  av_frame_free(&m_impl->hwFrame);
    if (m_impl->codecCtx) avcodec_free_context(&m_impl->codecCtx);
    m_impl->hwFrame = nullptr;
    m_impl->codecCtx = nullptr;
}

// ============================================================
// AudioEncoder::Impl
// ============================================================

static std::string getAudioEncoderName(AudioCodec codec) {
    switch (codec) {
        case AudioCodec::AAC:    return "aac";          // FFmpeg native (LGPL)
        case AudioCodec::MP3:    return "libmp3lame";   // LGPL (libmp3lame)
        case AudioCodec::Opus:   return "libopus";      // BSD
        case AudioCodec::FLAC:   return "flac";         // LGPL
        case AudioCodec::Vorbis: return "libvorbis";    // BSD
        case AudioCodec::ALAC:   return "alac";         // FFmpeg native
        case AudioCodec::PCM_S16LE: return "pcm_s16le";
        case AudioCodec::PCM_S24LE: return "pcm_s24le";
        case AudioCodec::PCM_S32LE: return "pcm_s32le";
        case AudioCodec::PCM_F32LE: return "pcm_f32le";
        case AudioCodec::PCM_F64LE: return "pcm_f64le";
        default: return "";
    }
}

struct AudioEncoder::Impl {
    AVCodecContext* codecCtx = nullptr;
    PbveError lastError = PbveError::None;
    std::string encoderName;
    int streamIndex = -1;
    TimeBase streamTimeBase;

    ~Impl() {
        if (codecCtx) avcodec_free_context(&codecCtx);
    }
};

AudioEncoder::AudioEncoder() : m_impl(std::make_unique<Impl>()) {}
AudioEncoder::~AudioEncoder() { close(); }

bool AudioEncoder::init(const AudioEncodeSettings& settings,
                        AVFormatContext* outFmtCtx)
{
    auto& impl = *m_impl;
    std::string encName = getAudioEncoderName(settings.codec);
    if (encName.empty()) { impl.lastError = PbveError::CodecNotFound; return false; }

    const AVCodec* codec = avcodec_find_encoder_by_name(encName.c_str());
    if (!codec) {
        // libmp3lameが利用できない場合はmp3_mfにフォールバック（Windows）
        if (settings.codec == AudioCodec::MP3) {
            codec = avcodec_find_encoder(AV_CODEC_ID_MP3);
        }
        if (!codec) { impl.lastError = PbveError::CodecNotFound; return false; }
    }

    impl.codecCtx = avcodec_alloc_context3(codec);
    impl.codecCtx->bit_rate   = settings.bitrate;
    impl.codecCtx->sample_rate = settings.sampleRate > 0 ? settings.sampleRate : 44100;
    impl.codecCtx->time_base = { 1, impl.codecCtx->sample_rate };

#if LIBAVUTIL_VERSION_MAJOR >= 58
    av_channel_layout_default(&impl.codecCtx->ch_layout,
        settings.channels > 0 ? settings.channels : 2);
#else
    impl.codecCtx->channels = settings.channels > 0 ? settings.channels : 2;
    impl.codecCtx->channel_layout = settings.channelLayout
        ? settings.channelLayout
        : av_get_default_channel_layout(impl.codecCtx->channels);
#endif

    // サンプルフォーマット選択（コーデックがサポートする最初のフォーマット）
    // FFmpeg 7.0+ (libavcodec 61+): avcodec_get_supported_config で新APIを使用
    {
        const AVSampleFormat* fmts = nullptr;
        int nfmts = 0;
        int cfgRet = avcodec_get_supported_config(
            nullptr, codec,
            AV_CODEC_CONFIG_SAMPLE_FORMAT, 0,
            (const void**)&fmts, &nfmts);
        if (cfgRet == 0 && nfmts > 0 && fmts != nullptr) {
            impl.codecCtx->sample_fmt = fmts[0];
        } else {
            impl.codecCtx->sample_fmt = AV_SAMPLE_FMT_FLTP;
        }
    }

    if (outFmtCtx && outFmtCtx->oformat &&
        (outFmtCtx->oformat->flags & AVFMT_GLOBALHEADER))
    {
        impl.codecCtx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVStream* st = avformat_new_stream(outFmtCtx, nullptr);
    if (!st) { impl.lastError = PbveError::Unknown; return false; }
    impl.streamIndex = st->index;

    int ret = avcodec_open2(impl.codecCtx, codec, nullptr);
    if (ret < 0) { impl.lastError = PbveError::CodecNotFound; return false; }

    avcodec_parameters_from_context(st->codecpar, impl.codecCtx);
    st->time_base = impl.codecCtx->time_base;
    impl.streamTimeBase = { impl.codecCtx->time_base.num, impl.codecCtx->time_base.den };
    impl.encoderName = codec->name;
    return true;
}

EncodedPacket AudioEncoder::encode(const AudioFrame& frame) {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};

    AVFrame* avf = av_frame_alloc();
    avf->format      = impl.codecCtx->sample_fmt;
    avf->nb_samples  = frame.numSamples;
    avf->pts         = frame.pts;
#if LIBAVUTIL_VERSION_MAJOR >= 58
    av_channel_layout_copy(&avf->ch_layout, &impl.codecCtx->ch_layout);
#else
    avf->channels       = impl.codecCtx->channels;
    avf->channel_layout = impl.codecCtx->channel_layout;
#endif
    avf->sample_rate = impl.codecCtx->sample_rate;

    for (int i = 0; i < (int)frame.data.size() && i < AV_NUM_DATA_POINTERS; ++i) {
        avf->data[i] = const_cast<uint8_t*>(frame.data[i].data());
    }

    avcodec_send_frame(impl.codecCtx, avf);
    av_frame_free(&avf);

    AVPacket* pkt = av_packet_alloc();
    int ret = avcodec_receive_packet(impl.codecCtx, pkt);
    if (ret != 0) { av_packet_free(&pkt); return {}; }

    EncodedPacket ep;
    ep.streamIndex = impl.streamIndex;
    ep.pts = pkt->pts;
    ep.dts = pkt->dts;
    ep.duration = pkt->duration;
    ep.timeBase = impl.streamTimeBase;
    ep.data.assign(pkt->data, pkt->data + pkt->size);
    av_packet_free(&pkt);
    return ep;
}

EncodedPacket AudioEncoder::drain() {
    auto& impl = *m_impl;
    if (!impl.codecCtx) return {};
    avcodec_send_frame(impl.codecCtx, nullptr);

    AVPacket* pkt = av_packet_alloc();
    int ret = avcodec_receive_packet(impl.codecCtx, pkt);
    if (ret != 0) { av_packet_free(&pkt); return {}; }

    EncodedPacket ep;
    ep.streamIndex = impl.streamIndex;
    ep.pts = pkt->pts;
    ep.dts = pkt->dts;
    ep.timeBase = impl.streamTimeBase;
    ep.data.assign(pkt->data, pkt->data + pkt->size);
    av_packet_free(&pkt);
    return ep;
}

std::string AudioEncoder::getEncoderName() const { return m_impl->encoderName; }
PbveError AudioEncoder::getLastError() const { return m_impl->lastError; }

void AudioEncoder::close() {
    if (m_impl->codecCtx) avcodec_free_context(&m_impl->codecCtx);
    m_impl->codecCtx = nullptr;
}

// ============================================================
// Muxer::Impl
// ============================================================

struct Muxer::Impl {
    AVFormatContext* fmtCtx = nullptr;
    PbveError lastError = PbveError::None;
    bool headerWritten = false;

    ~Impl() {
        if (fmtCtx && !(fmtCtx->oformat->flags & AVFMT_NOFILE)) {
            avio_closep(&fmtCtx->pb);
        }
        if (fmtCtx) avformat_free_context(fmtCtx);
    }
};

Muxer::Muxer() : m_impl(std::make_unique<Impl>()) {}
Muxer::~Muxer() { close(); }

bool Muxer::open(const std::string& outputPath, const std::string& formatName) {
    auto& impl = *m_impl;
    const char* fmt = formatName.empty() ? nullptr : formatName.c_str();

    int ret = avformat_alloc_output_context2(&impl.fmtCtx, nullptr, fmt, outputPath.c_str());
    if (ret < 0 || !impl.fmtCtx) {
        impl.lastError = PbveError::IoError;
        return false;
    }

    // ファイルを開く
    if (!(impl.fmtCtx->oformat->flags & AVFMT_NOFILE)) {
        ret = avio_open(&impl.fmtCtx->pb, outputPath.c_str(), AVIO_FLAG_WRITE);
        if (ret < 0) {
            impl.lastError = PbveError::IoError;
            return false;
        }
    }

    // MP4 faststart: moov atomを先頭に配置
    av_dict_set(&impl.fmtCtx->metadata, "movflags", "+faststart", 0);

    return true;
}

bool Muxer::writeHeader() {
    auto& impl = *m_impl;
    if (!impl.fmtCtx) return false;

    AVDictionary* opts = nullptr;
    // MP4 faststart
    av_dict_set(&opts, "movflags", "+faststart", 0);

    int ret = avformat_write_header(impl.fmtCtx, &opts);
    av_dict_free(&opts);

    if (ret < 0) { impl.lastError = PbveError::IoError; return false; }
    impl.headerWritten = true;
    return true;
}

bool Muxer::writePacket(const EncodedPacket& ep) {
    auto& impl = *m_impl;
    if (!impl.fmtCtx || !impl.headerWritten) return false;

    AVPacket* pkt = av_packet_alloc();
    pkt->stream_index = ep.streamIndex;
    pkt->pts = ep.pts;
    pkt->dts = ep.dts;
    pkt->duration = ep.duration;
    if (ep.isKeyFrame) pkt->flags |= AV_PKT_FLAG_KEY;

    // データをコピー（av_interleaved_write_frameはパケットを参照するため）
    pkt->data = const_cast<uint8_t*>(ep.data.data());
    pkt->size = static_cast<int>(ep.data.size());

    // タイムベース変換はMuxer側で行う
    // （簡略化: 既に正しいタイムベースで入力されていることを前提）

    int ret = av_interleaved_write_frame(impl.fmtCtx, pkt);
    av_packet_free(&pkt);
    return ret >= 0;
}

bool Muxer::finalize() {
    auto& impl = *m_impl;
    if (!impl.fmtCtx || !impl.headerWritten) return false;

    int ret = av_write_trailer(impl.fmtCtx);
    return ret >= 0;
}

AVFormatContext* Muxer::getFormatContext() const { return m_impl->fmtCtx; }
PbveError Muxer::getLastError() const { return m_impl->lastError; }

void Muxer::close() {
    if (m_impl->fmtCtx) {
        if (!(m_impl->fmtCtx->oformat->flags & AVFMT_NOFILE)) {
            avio_closep(&m_impl->fmtCtx->pb);
        }
        avformat_free_context(m_impl->fmtCtx);
        m_impl->fmtCtx = nullptr;
    }
}

} // namespace pbve
