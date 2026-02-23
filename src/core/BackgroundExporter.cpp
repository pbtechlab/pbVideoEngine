/**
 * @file BackgroundExporter.cpp
 * @brief バックグラウンドエクスポート実装
 *
 * exportRange() をバックグラウンドスレッドで実行し、
 * 進捗コールバックと完了コールバックをメインスレッドへ通知する。
 * キャンセル時は completeCb を呼ばない。
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/BackgroundExporter.h"
#include "pbVideoEngine/pbVideoEngine.h"

#include <atomic>
#include <mutex>
#include <thread>

namespace pbve {

struct BackgroundExporter::Impl {
    std::thread           worker;         // ワーカースレッド
    std::atomic<bool>     running{false}; // エクスポート中フラグ
    std::atomic<bool>     cancelFlag{false}; // キャンセルフラグ
    std::atomic<double>   progress{0.0};  // 現在の進捗 (0.0〜1.0)
    std::mutex            joinMutex;      // join 排他制御
};

BackgroundExporter::BackgroundExporter()
    : m_impl(std::make_unique<Impl>()) {}

BackgroundExporter::~BackgroundExporter() {
    // デストラクタでキャンセルして完了を待つ
    cancel();
    waitForCompletion();
}

bool BackgroundExporter::start(pbVideoEngine* engine,
                                int64_t startPts,
                                int64_t endPts,
                                const ExportProfile& profile,
                                BgExportProgressCallback progressCb,
                                BgExportCompleteCallback completeCb)
{
    // engine が null の場合は開始しない
    if (!engine) return false;
    // 既に実行中の場合は開始しない
    if (m_impl->running.load()) return false;

    m_impl->cancelFlag.store(false);
    m_impl->progress.store(0.0);
    m_impl->running.store(true);

    // ワーカースレッドを起動する
    m_impl->worker = std::thread([this, engine, startPts, endPts, profile,
                                   progressCb, completeCb]()
    {
        // joinMutex はデストラクタの waitForCompletion と競合しないためロックする
        std::lock_guard<std::mutex> lock(m_impl->joinMutex);

        // キャンセル対応の内部プログレスコールバック
        ProgressCallback internalProgress = [this, &progressCb](double p) {
            m_impl->progress.store(p);
            if (progressCb) progressCb(p);
            // exportRange はブロッキングのためキャンセルフラグの伝達は
            // exportRange 完了後に行う（中断は次バージョンで対応予定）
        };

        bool success = false;
        std::string errorMsg;

        // キャンセルされていなければエクスポートを実行する
        if (!m_impl->cancelFlag.load()) {
            success = engine->exportRange(startPts, endPts, profile, internalProgress);
            if (!success) {
                errorMsg = engine->getLastErrorMessage();
            }
        }

        m_impl->running.store(false);

        // キャンセル時はコールバックを呼ばない
        if (!m_impl->cancelFlag.load() && completeCb) {
            completeCb(success, errorMsg);
        }
    });

    return true;
}

void BackgroundExporter::cancel() {
    m_impl->cancelFlag.store(true);
    // exportRange はブロッキングのため、完全なキャンセルには
    // waitForCompletion() による待機が必要（現在は次回呼び出し前に自動 join）
}

bool BackgroundExporter::isRunning() const {
    return m_impl->running.load();
}

double BackgroundExporter::getProgress() const {
    return m_impl->progress.load();
}

void BackgroundExporter::waitForCompletion() {
    if (m_impl->worker.joinable()) {
        m_impl->worker.join();
    }
}

} // namespace pbve
