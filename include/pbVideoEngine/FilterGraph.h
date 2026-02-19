/**
 * @file FilterGraph.h
 * @brief FFmpeg libavfilter ベースのフィルタグラフ
 *
 * 責務:
 *  - フィルタチェーンの構築・管理（avfilter_graph_alloc等）
 *  - スロー再生（setpts=PTS/0.5等）
 *  - CFR変換（fps=30等）
 *  - スケール変換（scale=1920:1080等）
 *  - テロップ挿入（drawtext フィルタ）
 *  - VFR→CFR変換
 *  - フィルタグラフへのフレーム入出力
 */

#pragma once

#include "Types.h"
#include <memory>
#include <string>
#include <vector>

struct AVFilterGraph;
struct AVFilterContext;

namespace pbve {

/**
 * @struct FilterConfig
 * @brief フィルタグラフの設定
 */
struct FilterConfig {
    int srcWidth = 0;
    int srcHeight = 0;
    PixelFormat srcFormat = PixelFormat::YUV420P;
    TimeBase srcTimeBase;
    TimeBase srcFrameRate;

    int dstWidth = 0;        ///< 0=srcと同じ
    int dstHeight = 0;       ///< 0=srcと同じ
    PixelFormat dstFormat = PixelFormat::None;  ///< None=srcと同じ

    /// 追加フィルタ文字列（FFmpeg filter_complex書式）
    /// 例: "setpts=2.0*PTS,fps=30"
    std::string filterString;

    /// テロップオーバーレイリスト（drawtext文字列をfilterStringで直接指定する設計）
    /// buildDrawtextFilter()で生成した文字列をfilterStringに渡す
};

/**
 * @class FilterGraph
 * @brief libavfilterベースのビデオフィルタグラフ
 */
class FilterGraph {
public:
    FilterGraph();
    ~FilterGraph();

    FilterGraph(const FilterGraph&) = delete;
    FilterGraph& operator=(const FilterGraph&) = delete;

    /**
     * @brief フィルタグラフを初期化する
     * @param config フィルタ設定
     * @return 成功=true
     */
    bool init(const FilterConfig& config);

    /**
     * @brief フレームをフィルタグラフに送る
     * @param frame 入力VideoFrame
     * @return 成功=true
     */
    bool pushFrame(const VideoFrame& frame);

    /**
     * @brief フィルタ処理済みフレームを取り出す
     * @return 処理済みVideoFrame（まだなければisValid()==false）
     */
    VideoFrame pullFrame();

    /**
     * @brief ドレイン（EOS後に残フレームを取り出す）
     */
    VideoFrame drain();

    /**
     * @brief フィルタグラフをリセットする（シーク後）
     */
    void reset();

    void close();
    PbveError getLastError() const;

    // ============================================================
    // 便利ビルダーメソッド
    // ============================================================

    /**
     * @brief スロー再生フィルタを設定する
     * @param ratio スロー比率（0.5=0.5倍速）
     */
    void setSlowPlayback(double ratio);

    /**
     * @brief CFR変換フィルタを設定する
     * @param fps 目標FPS
     */
    void setCfrConversion(TimeBase fps);

    /**
     * @brief drawtext フィルタ文字列を生成する（内部使用）
     */
    static std::string buildDrawtextFilter(
        const std::string& text,
        const std::string& fontFile,
        int fontSize,
        uint32_t colorRGBA,
        int x, int y,
        double startSec, double endSec);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
