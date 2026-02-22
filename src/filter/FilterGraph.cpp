#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/FilterGraph.h"

#include <deque>
#include <cmath>
#include <optional>
#include <sstream>

namespace pbve {

struct FilterGraph::Impl {
    FilterConfig config;
    PbveError lastError = PbveError::None;
    std::deque<VideoFrame> queue;
    double slowRatio = 1.0;
    TimeBase cfrFps = {0, 1};
    bool hasCfr = false;
    std::optional<int64_t> lastCfrIndex;
    std::optional<VideoFrame> lastCfrFrame;
};

FilterGraph::FilterGraph() : m_impl(std::make_unique<Impl>()) {}
FilterGraph::~FilterGraph() { close(); }

bool FilterGraph::init(const FilterConfig& config) {
    m_impl->config = config;
    m_impl->queue.clear();
    m_impl->lastCfrIndex.reset();
    m_impl->lastCfrFrame.reset();
    m_impl->lastError = PbveError::None;
    return true;
}

bool FilterGraph::pushFrame(const VideoFrame& frame) {
    if (!frame.isValid()) return false;

    VideoFrame out = frame;

    // スロー再生: PTS を比率で割ることで再生時間を延ばす
    if (m_impl->slowRatio > 0.0 && std::abs(m_impl->slowRatio - 1.0) > 1e-9) {
        const double sec = frame.presentationTimeSec();
        out.pts = secondsToPts(sec / m_impl->slowRatio, frame.timeBase);
    }

    if (m_impl->hasCfr && m_impl->cfrFps.num > 0 && m_impl->cfrFps.den > 0) {
        const double targetFps = static_cast<double>(m_impl->cfrFps.num) / m_impl->cfrFps.den;
        if (targetFps > 0.0) {
            const double sec = out.presentationTimeSec();
            const int64_t idx = static_cast<int64_t>(std::llround(sec * targetFps));

            if (!m_impl->lastCfrIndex.has_value()) {
                out.pts = secondsToPts(static_cast<double>(idx) / targetFps, out.timeBase);
                m_impl->queue.push_back(out);
                m_impl->lastCfrIndex = idx;
                m_impl->lastCfrFrame = out;
                return true;
            }

            const int64_t prev = *m_impl->lastCfrIndex;
            if (idx <= prev) {
                // 同一グリッドまたは逆行は破棄（VFR 由来の重複フレーム）
                return true;
            }

            // ギャップ分を直前フレームで補間（ドロップフレーム穴埋め）
            for (int64_t fill = prev + 1; fill < idx; ++fill) {
                if (!m_impl->lastCfrFrame.has_value()) break;
                auto dup = *m_impl->lastCfrFrame;
                dup.pts = secondsToPts(static_cast<double>(fill) / targetFps, dup.timeBase);
                m_impl->queue.push_back(dup);
            }

            out.pts = secondsToPts(static_cast<double>(idx) / targetFps, out.timeBase);
            m_impl->queue.push_back(out);
            m_impl->lastCfrIndex = idx;
            m_impl->lastCfrFrame = out;
            return true;
        }
    }

    // パススルーモード: フィルタ設定なしの場合はそのままキューに追加
    m_impl->queue.push_back(out);
    return true;
}

VideoFrame FilterGraph::pullFrame() {
    if (m_impl->queue.empty()) return {};
    auto frame = m_impl->queue.front();
    m_impl->queue.pop_front();
    return frame;
}

VideoFrame FilterGraph::drain() {
    return pullFrame();
}

void FilterGraph::reset() {
    m_impl->queue.clear();
    m_impl->lastCfrIndex.reset();
    m_impl->lastCfrFrame.reset();
}

void FilterGraph::close() {
    m_impl->queue.clear();
    m_impl->lastCfrIndex.reset();
    m_impl->lastCfrFrame.reset();
}

PbveError FilterGraph::getLastError() const { return m_impl->lastError; }

void FilterGraph::setSlowPlayback(double ratio) {
    m_impl->slowRatio = ratio;
}

void FilterGraph::setCfrConversion(TimeBase fps) {
    m_impl->hasCfr = true;
    m_impl->cfrFps = fps;
}

std::string FilterGraph::buildDrawtextFilter(
    const std::string& text,
    const std::string& fontFile,
    int fontSize,
    uint32_t colorRGBA,
    int x, int y,
    double startSec, double endSec)
{
    std::ostringstream oss;
    oss << "drawtext=";
    if (!fontFile.empty()) oss << "fontfile='" << fontFile << "':";
    oss << "text='" << text << "'";
    oss << ":fontsize=" << fontSize;
    oss << ":fontcolor=0x" << std::hex << colorRGBA << std::dec;
    oss << ":x=" << x << ":y=" << y;
    if (startSec > 0.0 || endSec > 0.0) {
        oss << ":enable='between(t," << startSec << "," << endSec << ")'";
    }
    return oss.str();
}

} // namespace pbve
