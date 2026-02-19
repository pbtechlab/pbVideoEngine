/**
 * @file Demuxer.cpp
 * @brief コンテナデマルチプレクサ実装
 *
 * - avformat_open_input / avformat_find_stream_info を使用
 * - av_find_best_stream で動画・音声ストリームを自動選択
 * - av_seek_frame(AVSEEK_FLAG_BACKWARD) でキーフレームシーク
 * - VFR検出: avg_frame_rateとr_frame_rateの差異で判定
 * - 破損ファイル対応: 読み込みエラーは PbveError::IoError で返す
 */

#include "pbVideoEngine/Demuxer.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/avutil.h>
}

#include <sstream>

namespace pbve {

// ============================================================
// コーデックID → enum変換
// ============================================================

static VideoCodec avCodecIdToVideoCodec(AVCodecID id) {
    switch (id) {
        case AV_CODEC_ID_H264:       return VideoCodec::H264;
        case AV_CODEC_ID_HEVC:       return VideoCodec::HEVC;
        case AV_CODEC_ID_PRORES:     return VideoCodec::ProRes;
        case AV_CODEC_ID_VP8:        return VideoCodec::VP8;
        case AV_CODEC_ID_VP9:        return VideoCodec::VP9;
        case AV_CODEC_ID_AV1:        return VideoCodec::AV1;
        case AV_CODEC_ID_MPEG2VIDEO: return VideoCodec::MPEG2Video;
        case AV_CODEC_ID_MPEG4:      return VideoCodec::MPEG4;
        case AV_CODEC_ID_WMV3:       return VideoCodec::WMV3;
        case AV_CODEC_ID_VC1:        return VideoCodec::VC1;
        case AV_CODEC_ID_THEORA:     return VideoCodec::Theora;
        case AV_CODEC_ID_MJPEG:      return VideoCodec::MJPEG;
        default:                     return VideoCodec::None;
    }
}

static AudioCodec avCodecIdToAudioCodec(AVCodecID id) {
    switch (id) {
        case AV_CODEC_ID_PCM_S16LE: return AudioCodec::PCM_S16LE;
        case AV_CODEC_ID_PCM_S24LE: return AudioCodec::PCM_S24LE;
        case AV_CODEC_ID_PCM_S32LE: return AudioCodec::PCM_S32LE;
        case AV_CODEC_ID_PCM_F32LE: return AudioCodec::PCM_F32LE;
        case AV_CODEC_ID_PCM_F64LE: return AudioCodec::PCM_F64LE;
        case AV_CODEC_ID_AAC:       return AudioCodec::AAC;
        case AV_CODEC_ID_MP3:       return AudioCodec::MP3;
        case AV_CODEC_ID_OPUS:      return AudioCodec::Opus;
        case AV_CODEC_ID_FLAC:      return AudioCodec::FLAC;
        case AV_CODEC_ID_VORBIS:    return AudioCodec::Vorbis;
        case AV_CODEC_ID_ALAC:      return AudioCodec::ALAC;
        default:                    return AudioCodec::None;
    }
}

// ============================================================
// Demuxer::Impl
// ============================================================

struct Demuxer::Impl {
    AVFormatContext* fmtCtx = nullptr;
    StreamInfo cachedInfo;
    int defaultVideoIdx = -1;
    int defaultAudioIdx = -1;
    PbveError lastError = PbveError::None;

    ~Impl() {
        if (fmtCtx) avformat_close_input(&fmtCtx);
    }

    bool buildStreamInfo() {
        cachedInfo = StreamInfo{};
        cachedInfo.filePath = fmtCtx->url ? fmtCtx->url : "";
        cachedInfo.formatName = fmtCtx->iformat ? fmtCtx->iformat->name : "";
        cachedInfo.durationSec = (fmtCtx->duration > 0)
            ? static_cast<double>(fmtCtx->duration) / AV_TIME_BASE : 0.0;
        cachedInfo.fileSize = avio_size(fmtCtx->pb);

        for (unsigned i = 0; i < fmtCtx->nb_streams; ++i) {
            AVStream* st = fmtCtx->streams[i];
            if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                VideoStreamInfo vsi;
                vsi.streamIndex = static_cast<int>(i);
                vsi.codec = avCodecIdToVideoCodec(st->codecpar->codec_id);
                vsi.width  = st->codecpar->width;
                vsi.height = st->codecpar->height;
                vsi.timeBase = { st->time_base.num, st->time_base.den };
                vsi.frameRate = { st->avg_frame_rate.num, st->avg_frame_rate.den };
                vsi.durationPts = st->duration;
                vsi.durationSec = (st->duration > 0 && st->time_base.den > 0)
                    ? static_cast<double>(st->duration) * st->time_base.num / st->time_base.den : 0.0;
                vsi.bitrate = st->codecpar->bit_rate;

                // VFR検出: avg_frame_rate と r_frame_rate が大きく違う場合
                double avgFps = (st->avg_frame_rate.den > 0)
                    ? (double)st->avg_frame_rate.num / st->avg_frame_rate.den : 0.0;
                double rFps   = (st->r_frame_rate.den > 0)
                    ? (double)st->r_frame_rate.num / st->r_frame_rate.den : 0.0;
                vsi.isVFR = (rFps > 0 && avgFps > 0 && std::abs(rFps - avgFps) / rFps > 0.01);

                const AVCodecDescriptor* desc = avcodec_descriptor_get(st->codecpar->codec_id);
                vsi.codecName = desc ? desc->name : "";

                cachedInfo.videoStreams.push_back(vsi);
            } else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
                AudioStreamInfo asi;
                asi.streamIndex = static_cast<int>(i);
                asi.codec = avCodecIdToAudioCodec(st->codecpar->codec_id);
                asi.sampleRate = st->codecpar->sample_rate;
                asi.timeBase = { st->time_base.num, st->time_base.den };
                asi.durationPts = st->duration;
                asi.durationSec = (st->duration > 0 && st->time_base.den > 0)
                    ? static_cast<double>(st->duration) * st->time_base.num / st->time_base.den : 0.0;
                asi.bitrate = st->codecpar->bit_rate;

#if LIBAVUTIL_VERSION_MAJOR >= 58
                asi.channels = st->codecpar->ch_layout.nb_channels;
#else
                asi.channels = st->codecpar->channels;
                asi.channelLayout = st->codecpar->channel_layout;
#endif

                const AVCodecDescriptor* desc = avcodec_descriptor_get(st->codecpar->codec_id);
                asi.codecName = desc ? desc->name : "";

                cachedInfo.audioStreams.push_back(asi);
            }
        }

        // デフォルトストリーム選択（av_find_best_stream使用）
        int vIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        int aIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        cachedInfo.defaultVideoStreamIndex = vIdx >= 0 ? vIdx : -1;
        cachedInfo.defaultAudioStreamIndex = aIdx >= 0 ? aIdx : -1;
        defaultVideoIdx = cachedInfo.defaultVideoStreamIndex;
        defaultAudioIdx = cachedInfo.defaultAudioStreamIndex;

        return true;
    }
};

// ============================================================
// Demuxer 実装
// ============================================================

Demuxer::Demuxer() : m_impl(std::make_unique<Impl>()) {}
Demuxer::~Demuxer() { close(); }

bool Demuxer::open(const std::string& path) {
    auto& impl = *m_impl;

    int ret = avformat_open_input(&impl.fmtCtx, path.c_str(), nullptr, nullptr);
    if (ret < 0) {
        impl.lastError = PbveError::FileNotFound;
        return false;
    }

    // ストリーム情報取得（破損ファイルでも続行を試みる）
    ret = avformat_find_stream_info(impl.fmtCtx, nullptr);
    if (ret < 0) {
        impl.lastError = PbveError::InvalidFormat;
        avformat_close_input(&impl.fmtCtx);
        return false;
    }

    impl.buildStreamInfo();
    return true;
}

void Demuxer::close() {
    if (m_impl->fmtCtx) {
        avformat_close_input(&m_impl->fmtCtx);
    }
}

StreamInfo Demuxer::getStreamInfo() const {
    return m_impl->cachedInfo;
}

RawPacket Demuxer::readNextPacket() {
    auto& impl = *m_impl;
    if (!impl.fmtCtx) return {};

    AVPacket* pkt = av_packet_alloc();
    int ret = av_read_frame(impl.fmtCtx, pkt);
    if (ret < 0) {
        av_packet_free(&pkt);
        if (ret != AVERROR_EOF) impl.lastError = PbveError::IoError;
        return {};
    }

    RawPacket rp;
    rp.streamIndex = pkt->stream_index;
    rp.pts = pkt->pts;
    rp.dts = pkt->dts;
    rp.duration = pkt->duration;
    rp.isKeyFrame = (pkt->flags & AV_PKT_FLAG_KEY) != 0;

    // ストリームのタイムベースを設定
    if (pkt->stream_index < (int)impl.fmtCtx->nb_streams) {
        auto* st = impl.fmtCtx->streams[pkt->stream_index];
        rp.timeBase = { st->time_base.num, st->time_base.den };
    }

    // データコピー
    rp.data.assign(pkt->data, pkt->data + pkt->size);

    av_packet_free(&pkt);
    return rp;
}

bool Demuxer::seekToPts(int streamIndex, int64_t pts) {
    auto& impl = *m_impl;
    if (!impl.fmtCtx) return false;

    // AVSEEK_FLAG_BACKWARD: 指定PTS以前の最近接キーフレームにシーク
    int ret = av_seek_frame(impl.fmtCtx, streamIndex, pts, AVSEEK_FLAG_BACKWARD);
    if (ret < 0) {
        // ストリームインデックスなし (-1) でも試みる
        ret = avformat_seek_file(impl.fmtCtx, -1,
            INT64_MIN, pts, pts, AVSEEK_FLAG_BACKWARD);
        if (ret < 0) {
            impl.lastError = PbveError::SeekFailed;
            return false;
        }
    }
    return true;
}

int Demuxer::getDefaultVideoStreamIndex() const { return m_impl->defaultVideoIdx; }
int Demuxer::getDefaultAudioStreamIndex() const { return m_impl->defaultAudioIdx; }
AVFormatContext* Demuxer::getFormatContext() const { return m_impl->fmtCtx; }
PbveError Demuxer::getLastError() const { return m_impl->lastError; }

} // namespace pbve
