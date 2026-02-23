/**
 * @file BackgroundExporter.h
 * @brief バックグラウンドエクスポート（非同期エンコード書き出し）
 *
 * exportRange() をバックグラウンドスレッドで実行し、
 * 進捗をコールバックで通知する。
 * メインスレッドをブロックしないため、UIを維持しながら書き出しができる。
 */

#pragma once

#include "Types.h"
#include <memory>
#include <functional>
#include <string>

namespace pbve {

// 前方宣言
class pbVideoEngine;

/// バックグラウンドエクスポート進捗コールバック (0.0〜1.0)
using BgExportProgressCallback = std::function<void(double progress)>;

/// バックグラウンドエクスポート完了コールバック
using BgExportCompleteCallback = std::function<void(bool success, const std::string& errorMsg)>;

/**
 * @class BackgroundExporter
 * @brief バックグラウンドスレッドでのエクスポート管理クラス
 *
 * ## 使用例
 * ```cpp
 * BackgroundExporter exporter;
 *
 * ExportProfile profile;
 * profile.outputPath   = "/output/final.mp4";
 * profile.videoCodec   = VideoCodec::H264;
 * profile.audioBitrate = 192000;
 *
 * exporter.start(&engine, 0, 90000 * 60, profile,
 *     [](double p){ std::cout << (p*100) << "%\n"; },
 *     [](bool ok, const std::string& err){
 *         if (ok) std::cout << "完了\n";
 *         else    std::cerr << "失敗: " << err << "\n";
 *     });
 *
 * // UIは引き続き操作可能
 * // ...
 *
 * // キャンセルしたい場合
 * exporter.cancel();
 * ```
 */
class BackgroundExporter {
public:
    BackgroundExporter();
    ~BackgroundExporter();

    BackgroundExporter(const BackgroundExporter&) = delete;
    BackgroundExporter& operator=(const BackgroundExporter&) = delete;

    // ============================================================
    // エクスポート制御
    // ============================================================

    /**
     * @brief バックグラウンドエクスポートを開始する
     *
     * @param engine      エクスポート元エンジン（非nullであること）
     * @param startPts    開始PTS（動画タイムベース基準）
     * @param endPts      終了PTS（動画タイムベース基準）
     * @param profile     エクスポートプロファイル
     * @param progressCb  進捗コールバック（0.0〜1.0）
     * @param completeCb  完了コールバック（成功/失敗）
     * @return 開始成功=true（既に実行中の場合はfalse）
     */
    bool start(pbVideoEngine* engine,
               int64_t startPts,
               int64_t endPts,
               const ExportProfile& profile,
               BgExportProgressCallback progressCb  = nullptr,
               BgExportCompleteCallback completeCb  = nullptr);

    /**
     * @brief エクスポートをキャンセルする
     * キャンセル後 completeCb は呼ばれない。
     */
    void cancel();

    /**
     * @brief エクスポート中か否か
     */
    bool isRunning() const;

    /**
     * @brief 現在の進捗（0.0〜1.0）を返す
     */
    double getProgress() const;

    /**
     * @brief エクスポートの完了を待つ（ブロッキング）
     */
    void waitForCompletion();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
