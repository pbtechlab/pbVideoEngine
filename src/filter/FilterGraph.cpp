/**
 * @file FilterGraph.cpp
 * @brief libavfilterベースのフィルタグラフ実装
 *
 * 主なフィルタ:
 *  - fps=30: CFR変換
 *  - setpts=2.0*PTS: スロー再生（例: 0.5倍速）
 *  - scale=W:H: スケール変換
 *  - drawtext: テロップ挿入
 *
 * フィルタチェーン構造:
 *  buffer → [フィルタ群] → buffersink
 */

#include "pbVideoEngine/FilterGraph.h"

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/opt.h>
#include <libavutil/pixfmt.h>
}

#include <sstream>
#include <cmath>

namespace pbve {

// ============================================================
// PixelFormat変換
// ============================================================

static AVPixelFormat pbveToAvPixFmt(PixelFormat fmt) {
    switch (fmt) {
        case PixelFormat::YUV420P:    return AV_PIX_FMT_YUV420P;
        case PixelFormat::YUV422P:    return AV_PIX_FMT_YUV422P;
        case PixelFormat::YUV444P:    return AV_PIX_FMT_YUV444P;
        case PixelFormat::YUV420P10LE: return AV_PIX_FMT_YUV420P10LE;
        case PixelFormat::NV12:       return AV_PIX_FMT_NV12;
        case PixelFormat::BGRA:       return AV_PIX_FMT_BGRA;
        case PixelFormat::RGBA:       return AV_PIX_FMT_RGBA;
        default:                      return AV_PIX_FMT_YUV420P;
    }
}

// ============================================================
// FilterGraph::Impl
// ============================================================

struct FilterGraph::Impl {
    AVFilterGraph* graph = nullptr;
    AVFilterContext* bufSrcCtx = nullptr;
    AVFilterContext* bufSinkCtx = nullptr;
    FilterConfig config;
    PbveError lastError = PbveError::None;
    AVFrame* filtFrame = nullptr;

    // フィルタ設定
    double slowRatio = 1.0;
    TimeBase cfrFps = {0, 1};
    bool hasCfr = false;

    ~Impl() {
        if (filtFrame) av_frame_free(&filtFrame);
        if (graph) avfilter_graph_free(&graph);
    }

    bool build(const std::string& filterStr) {
        if (graph) avfilter_graph_free(&graph);
        graph = avfilter_graph_alloc();
        if (!graph) { lastError = PbveError::FilterFailed; return false; }

        // buffer ソース設定文字列を構築
        AVPixelFormat srcFmt = pbveToAvPixFmt(config.srcFormat);
        std::ostringstream bufSrcArgs;
        bufSrcArgs << "video_size=" << config.srcWidth << "x" << config.srcHeight
                   << ":pix_fmt=" << (int)srcFmt
                   << ":time_base=" << config.srcTimeBase.num << "/" << config.srcTimeBase.den
                   << ":frame_rate=" << config.srcFrameRate.num << "/" << config.srcFrameRate.den;

        const AVFilter* bufSrc  = avfilter_get_by_name("buffer");
        const AVFilter* bufSink = avfilter_get_by_name("buffersink");
        if (!bufSrc || !bufSink) { lastError = PbveError::FilterFailed; return false; }

        int ret = avfilter_graph_create_filter(&bufSrcCtx, bufSrc, "in",
            bufSrcArgs.str().c_str(), nullptr, graph);
        if (ret < 0) { lastError = PbveError::FilterFailed; return false; }

        ret = avfilter_graph_create_filter(&bufSinkCtx, bufSink, "out",
            nullptr, nullptr, graph);
        if (ret < 0) { lastError = PbveError::FilterFailed; return false; }

        // フィルタが空の場合はbuffer→buffersinkを直結
        if (filterStr.empty()) {
            ret = avfilter_link(bufSrcCtx, 0, bufSinkCtx, 0);
            if (ret < 0) { lastError = PbveError::FilterFailed; return false; }
        } else {
            // フィルタチェーンを解析して接続
            AVFilterInOut* outputs = avfilter_inout_alloc();
            AVFilterInOut* inputs  = avfilter_inout_alloc();

            outputs->name       = av_strdup("in");
            outputs->filter_ctx = bufSrcCtx;
            outputs->pad_idx    = 0;
            outputs->next       = nullptr;

            inputs->name       = av_strdup("out");
            inputs->filter_ctx = bufSinkCtx;
            inputs->pad_idx    = 0;
            inputs->next       = nullptr;

            ret = avfilter_graph_parse_ptr(graph, filterStr.c_str(),
                &inputs, &outputs, nullptr);
            avfilter_inout_free(&inputs);
            avfilter_inout_free(&outputs);

            if (ret < 0) { lastError = PbveError::FilterFailed; return false; }
        }

        ret = avfilter_graph_config(graph, nullptr);
        if (ret < 0) { lastError = PbveError::FilterFailed; return false; }

        if (!filtFrame) filtFrame = av_frame_alloc();
        return true;
    }
};

// ============================================================
// FilterGraph 実装
// ============================================================

FilterGraph::FilterGraph() : m_impl(std::make_unique<Impl>()) {}
FilterGraph::~FilterGraph() { close(); }

bool FilterGraph::init(const FilterConfig& config) {
    m_impl->config = config;
    return m_impl->build(config.filterString);
}

bool FilterGraph::pushFrame(const VideoFrame& frame) {
    if (!m_impl->bufSrcCtx) return false;

    AVFrame* avf = av_frame_alloc();
    avf->format = (int)pbveToAvPixFmt(frame.format);
    avf->width  = frame.width;
    avf->height = frame.height;
    avf->pts    = frame.pts;

    for (int i = 0; i < (int)frame.data.size() && i < AV_NUM_DATA_POINTERS; ++i) {
        avf->data[i]     = frame.data[i];
        avf->linesize[i] = frame.linesize[i];
    }

    int ret = av_buffersrc_add_frame_flags(m_impl->bufSrcCtx, avf,
        AV_BUFFERSRC_FLAG_KEEP_REF);
    av_frame_free(&avf);
    return ret >= 0;
}

VideoFrame FilterGraph::pullFrame() {
    if (!m_impl->bufSinkCtx || !m_impl->filtFrame) return {};

    int ret = av_buffersink_get_frame(m_impl->bufSinkCtx, m_impl->filtFrame);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) return {};
    if (ret < 0) { m_impl->lastError = PbveError::FilterFailed; return {}; }

    VideoFrame vf;
    vf.pts = m_impl->filtFrame->pts;
    vf.timeBase = m_impl->config.srcTimeBase;
    vf.width  = m_impl->filtFrame->width;
    vf.height = m_impl->filtFrame->height;

    // PixelFormat変換（逆引き）
    // 簡略化: YUV420Pとして扱う
    vf.format = PixelFormat::YUV420P;

    int numPlanes = 3;  // YUV420P
    vf.data.resize(numPlanes);
    vf.linesize.resize(numPlanes);
    for (int i = 0; i < numPlanes; ++i) {
        vf.data[i]     = m_impl->filtFrame->data[i];
        vf.linesize[i] = m_impl->filtFrame->linesize[i];
    }

    av_frame_unref(m_impl->filtFrame);
    return vf;
}

VideoFrame FilterGraph::drain() {
    if (!m_impl->bufSrcCtx) return {};
    // nullptrを送ってEOSをシグナル。エラーは無視（残フレーム取り出し継続）
    int drainRet = av_buffersrc_add_frame_flags(m_impl->bufSrcCtx, nullptr, 0);
    if (drainRet < 0 && drainRet != AVERROR_EOF) {
        m_impl->lastError = PbveError::FilterFailed;
    }
    return pullFrame();
}

void FilterGraph::reset() {
    auto config = m_impl->config;
    m_impl->build(config.filterString);
}

void FilterGraph::close() {
    if (m_impl->filtFrame) av_frame_free(&m_impl->filtFrame);
    if (m_impl->graph)     avfilter_graph_free(&m_impl->graph);
    m_impl->filtFrame = nullptr;
    m_impl->graph = nullptr;
    m_impl->bufSrcCtx = nullptr;
    m_impl->bufSinkCtx = nullptr;
}

PbveError FilterGraph::getLastError() const { return m_impl->lastError; }

// ============================================================
// ビルダーメソッド
// ============================================================

void FilterGraph::setSlowPlayback(double ratio) {
    m_impl->slowRatio = ratio;
    if (std::abs(ratio - 1.0) > 1e-6) {
        // setpts=PTS/ratio でスロー再生
        std::ostringstream oss;
        oss << "setpts=" << (1.0 / ratio) << "*PTS";
        m_impl->config.filterString = oss.str();
        m_impl->build(m_impl->config.filterString);
    }
}

void FilterGraph::setCfrConversion(TimeBase fps) {
    m_impl->hasCfr = true;
    m_impl->cfrFps = fps;
    std::ostringstream oss;
    oss << "fps=" << fps.num << "/" << fps.den;
    m_impl->config.filterString = oss.str();
    m_impl->build(m_impl->config.filterString);
}

std::string FilterGraph::buildDrawtextFilter(
    const std::string& text,
    const std::string& fontFile,
    int fontSize,
    uint32_t colorRGBA,
    int x, int y,
    double startSec, double endSec)
{
    // 色をFFmpeg形式に変換 (RRGGBBAA → 0xRRGGBBAA)
    char colorStr[32];
    snprintf(colorStr, sizeof(colorStr), "0x%08X", colorRGBA);

    std::ostringstream oss;
    oss << "drawtext=";
    if (!fontFile.empty()) oss << "fontfile='" << fontFile << "':";
    oss << "text='" << text << "'";
    oss << ":fontsize=" << fontSize;
    oss << ":fontcolor=" << colorStr;
    oss << ":x=" << x << ":y=" << y;

    // 表示時間範囲
    if (startSec > 0.0 || endSec > 0.0) {
        oss << ":enable='between(t," << startSec << "," << endSec << ")'";
    }

    return oss.str();
}

} // namespace pbve
