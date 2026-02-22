/**
 * @file pbVideoEngine.h
 * @brief pbVideoEngine メインパブリックAPI
 *
 * クロスプラットフォーム（Windows 10+ / macOS Apple Silicon M1+）
 * 動画・音声エンコード/デコード/編集エンジン
 *
 * ライセンス: LGPL安全構成（商用利用可能）
 *
 * 設計原則:
 *  - フレーム番号管理禁止 → 常にPTS + time_base管理
 *  - Audioをマスタークロックとする
 *  - HW優先、失敗時はSW自動フォールバック
 */

#pragma once

#include "Types.h"
#include "NativeCodecProvider.h"
#include <memory>
#include <string>
#include <vector>
#include <optional>

namespace pbve {

// 前方宣言
class Demuxer;
class Decoder;
class Encoder;
class AudioProcessor;
class FilterGraph;
class TimelineController;
class FrameCache;
class HwAccelManager;

// ============================================================
// pbVideoEngine メインクラス
// ============================================================

/**
 * @class pbVideoEngine
 * @brief 動画・音声ファイルのデコード・編集・エクスポートを行うメインクラス
 *
 * ## 基本的な使い方
 * @code
 * pbve::pbVideoEngine engine;
 * engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg){
 *     std::cout << msg << std::endl;
 * });
 * if (!engine.open("/path/to/video.mp4")) {
 *     // エラー処理
 * }
 *
 * // ストリーム情報取得
 * auto info = engine.getStreamInfo();
 *
 * // フレームデコード
 * while (true) {
 *     auto frame = engine.decodeNextFrame();
 *     if (!frame.isValid()) break;
 *     // frame.pts, frame.data を使って描画等
 * }
 * engine.close();
 * @endcode
 */
class pbVideoEngine {
public:
    pbVideoEngine();
    ~pbVideoEngine();

    // コピー禁止（ムーブのみ）
    pbVideoEngine(const pbVideoEngine&) = delete;
    pbVideoEngine& operator=(const pbVideoEngine&) = delete;
    pbVideoEngine(pbVideoEngine&&) noexcept;
    pbVideoEngine& operator=(pbVideoEngine&&) noexcept;

    // ============================================================
    // 初期化・設定
    // ============================================================

    /**
     * @brief ログコールバックを設定する
     * @param cb ログを受け取るコールバック関数
     */
    void setLogCallback(LogCallback cb);

    /**
     * @brief HWアクセラレーションの優先順位を設定する
     *        デフォルトはプラットフォーム自動選択
     * @param types 優先順位順のHWアクセル種別リスト（先頭が最優先）
     */
    void setHwAccelPriority(const std::vector<HwAccelType>& types);

    /**
     * @brief フレームキャッシュサイズを設定する（デフォルト: 30フレーム）
     * @param maxFrames キャッシュする最大フレーム数
     */
    void setFrameCacheSize(int maxFrames);

    /**
     * @brief 実装バックエンドの選択ポリシーを設定する
     * @param policy Auto / NativeOnly / FfmpegOnly
     */
    void setBackendPolicy(BackendPolicy policy);

    /**
     * @brief 現在のバックエンド選択ポリシーを取得する
     */
    BackendPolicy getBackendPolicy() const;

    // ============================================================
    // ファイル操作
    // ============================================================

    /**
     * @brief ファイルを開く
     * @param path 入力ファイルパス
     * @return 成功=true, 失敗=false（詳細はgetLastError()）
     */
    bool open(const std::string& path);

    /**
     * @brief ファイルを閉じてリソースを解放する
     */
    void close();

    /**
     * @brief ファイルが開かれているか
     */
    bool isOpen() const;

    /**
     * @brief 最後に発生したエラーを取得する
     */
    PbveError getLastError() const;

    /**
     * @brief 最後に発生したエラーメッセージを取得する
     */
    std::string getLastErrorMessage() const;

    // ============================================================
    // ストリーム情報
    // ============================================================

    /**
     * @brief ストリーム情報（コーデック・フォーマット等）を取得する
     * @return StreamInfo構造体
     */
    StreamInfo getStreamInfo() const;

    /**
     * @brief 使用中のHWアクセラレーション種別を取得する
     * @return 現在アクティブなHWアクセル（None=SW処理中）
     */
    HwAccelType getActiveHwAccel() const;

    // ============================================================
    // 動画デコード
    // ============================================================

    /**
     * @brief 次のビデオフレームをデコードする
     * @return デコード済みVideoFrame（EOSまたはエラー時はisValid()==false）
     */
    VideoFrame decodeNextFrame();

    /**
     * @brief 指定PTSに最も近いキーフレームにシークし、フレームを返す
     * @param pts シーク先PTS
     * @return 指定PTSのVideoFrame
     * @note GOP跨ぎの場合は自動的に前のキーフレームからデコードする
     */
    VideoFrame seekToPts(int64_t pts);

    /**
     * @brief 指定秒数にシークしてフレームを返す
     * @param seconds シーク先（秒）
     */
    VideoFrame seekToSeconds(double seconds);

    // ============================================================
    // 音声デコード
    // ============================================================

    /**
     * @brief 次のオーディオフレームをデコードする
     * @return デコード済みAudioFrame（EOSまたはエラー時はisValid()==false）
     */
    AudioFrame decodeNextAudio();

    /**
     * @brief 音声を指定PTSにシークする
     * @param pts シーク先PTS
     */
    AudioFrame seekAudioToPts(int64_t pts);

    // ============================================================
    // エクスポート
    // ============================================================

    /**
     * @brief 指定範囲を別ファイルにエクスポート（エンコード）する
     * @param startPts 開始PTS（動画タイムベース基準）
     * @param endPts   終了PTS（動画タイムベース基準）
     * @param profile  エクスポートプロファイル
     * @param progressCb 進捗コールバック（省略可）
     * @return 成功=true
     */
    bool exportRange(
        int64_t startPts,
        int64_t endPts,
        const ExportProfile& profile,
        ProgressCallback progressCb = nullptr);

    /**
     * @brief 指定秒数範囲でエクスポートする（exportRangeのseconds版）
     */
    bool exportRangeSeconds(
        double startSec,
        double endSec,
        const ExportProfile& profile,
        ProgressCallback progressCb = nullptr);

    // ============================================================
    // サムネイル生成
    // ============================================================

    /**
     * @brief 指定PTSのサムネイル画像を生成する
     * @param pts サムネイルを取得したいPTS
     * @param width  出力幅（0=動画と同じ）
     * @param height 出力高さ（0=動画と同じ）
     * @return RGBA 8bit サムネイルデータ
     */
    Thumbnail generateThumbnail(int64_t pts, int width = 0, int height = 0);

    /**
     * @brief 指定秒数のサムネイルを生成する
     */
    Thumbnail generateThumbnailAtSeconds(double seconds, int width = 0, int height = 0);

    // ============================================================
    // テキスト挿入（簡易テロップ）
    // ============================================================

    /// テロップ設定
    struct TitleOverlay {
        std::string text;          ///< テキスト内容
        std::string fontFile;      ///< フォントファイルパス（空=デフォルト）
        int fontSize = 24;         ///< フォントサイズ[px]
        uint32_t colorRGBA = 0xFFFFFFFF;  ///< テキスト色
        int x = 0;                 ///< 左端X座標
        int y = 0;                 ///< 上端Y座標
        double startSec = 0.0;     ///< 表示開始時刻[秒]
        double endSec = 0.0;       ///< 表示終了時刻[秒]（0=ファイル末まで）
    };

    /**
     * @brief テロップオーバーレイを追加する（exportRange実行時に適用）
     * @param overlay テロップ設定
     */
    void addTitleOverlay(const TitleOverlay& overlay);

    /**
     * @brief 全テロップをクリアする
     */
    void clearTitleOverlays();

    // ============================================================
    // CFR変換
    // ============================================================

    /**
     * @brief デコード出力をCFR（一定フレームレート）に変換するよう設定する
     * @param targetFps 目標FPS（例: 30000/1001 = 29.97fps は TimeBase{30000,1001}）
     * @param enabled trueで有効化
     */
    void setCfrConversion(bool enabled, TimeBase targetFps = {30, 1});

    // ============================================================
    // スロー再生用フレームレート変換
    // ============================================================

    /**
     * @brief スロー再生用PTSスケールを設定する
     * @param ratio スロー比率（例: 0.5 = 0.5倍速）
     */
    void setSlowPlaybackRatio(double ratio);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

// ============================================================
// グローバルユーティリティ
// ============================================================

/**
 * @brief pbVideoEngine ライブラリのバージョン文字列を返す
 */
const char* getVersion();

/**
 * @brief ライブラリのバックエンド情報を返す
 */
const char* getBackendInfo();

/**
 * @brief 指定プラットフォームで利用可能なHWアクセル一覧を返す
 */
std::vector<HwAccelType> getAvailableHwAccels();

/**
 * @brief 指定コンテナ形式で利用可能な動画コーデックを返す
 */
std::vector<VideoCodec> getSupportedVideoCodecs(const std::string& containerFormat = "");

/**
 * @brief 指定コンテナ形式で利用可能な音声コーデックを返す
 */
std::vector<AudioCodec> getSupportedAudioCodecs(const std::string& containerFormat = "");

} // namespace pbve
