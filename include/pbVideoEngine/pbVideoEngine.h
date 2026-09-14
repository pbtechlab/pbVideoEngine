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
#include "Timeline.h"
#include "EditCommand.h"
#include "Compositor.h"
#include "KeyframeEngine.h"
#include "XmlEdlExporter.h"
#include "LatencyCompensator.h"
#include "PlaybackController.h"
#include "AsyncAudioPeak.h"
#include "BackgroundExporter.h"
#include <memory>
#include <string>
#include <vector>
#include <optional>
#include <map>
#include <functional>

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
     * @brief フレームキャッシュを全クリアする
     *
     * シーク後や編集操作後に古いキャッシュを無効化したい場合に使用する。
     * スレッドセーフ。
     */
    void invalidateFrameCache();

    /**
     * @brief フレームキャッシュのヒット率を返す（0.0〜1.0）
     *
     * パフォーマンスチューニングに使用する。
     * @return キャッシュヒット率（0.0〜1.0）
     */
    double getFrameCacheHitRate() const;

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

    /**
     * @brief 最後のエクスポートで使用したビデオエンコーダ名を取得する
     * @return "videotoolbox_hw" / "videotoolbox_sw" 等（エクスポート前は空文字）
     */
    std::string getLastVideoEncoderName() const;

    // ============================================================
    // 動画デコード
    // ============================================================

    /**
     * @brief 次のビデオフレームをデコードする
     * @return デコード済みVideoFrame（EOSまたはエラー時はisValid()==false）
     */
    VideoFrame decodeNextFrame();

    /**
     * @brief 指定PTSに最も近いキーフレームにシークし、フレームを返す（高速・不正確）
     *
     * 最近傍のキーフレームにシークするため高速だが、
     * 目標PTSより前のフレームが返る場合がある（GOP境界に依存）。
     * 正確なフレームが必要な場合は seekToPtsAccurate() を使用すること。
     *
     * @param pts シーク先PTS
     * @return 指定PTSに最も近いキーフレームのVideoFrame（目標より前のフレームになる場合あり）
     * @note GOP跨ぎの場合は自動的に前のキーフレームからデコードする
     */
    VideoFrame seekToPts(int64_t pts);

    /**
     * @brief 指定秒数にシークしてフレームを返す
     * @param seconds シーク先（秒）
     */
    VideoFrame seekToSeconds(double seconds);

    /**
     * @brief 指定PTSに正確にシークする（低速・正確、編集用途向け）
     *
     * キーフレームから目的PTSまで GOP 内を順次デコードして進め、
     * 目標フレームを正確に返す。seekToPts() より低速だが、
     * 任意フレームを誤差なく取得できる。
     * 編集プレビューやサムネイル生成など正確さが求められる用途で使用すること。
     *
     * @param pts  目的PTS（動画タイムベース基準）
     * @return 指定PTSのVideoFrame（誤差=1フレーム以内）
     */
    VideoFrame seekToPtsAccurate(int64_t pts);

    /**
     * @brief 秒数で正確シークする
     * @param seconds シーク先（秒）
     * @return 指定秒数に最も近いVideoFrame（誤差=1フレーム以内）
     */
    VideoFrame seekToSecondsAccurate(double seconds);

    /**
     * @brief 精度・性能オプション付き正確フレームシーク
     *
     * seekToPtsAccurate() と同じ動作だが、SeekOptions で以下を制御できる:
     * - maxDecodeFrames: 最大デコードフレーム数（CPU負荷制限）
     * - maxDecodeSeconds: タイムアウト秒数
     * - requireExactMatch: 不一致時に無効フレームを返す（エクスポート精度確認用）
     *
     * @param pts 取得したいフレームの PTS
     * @param options 精度・性能制御オプション
     * @return VideoFrame（requireExactMatch=true で一致なしの場合は isValid()==false）
     */
    VideoFrame seekToPtsAccurate(int64_t pts, const SeekOptions& options);

    /**
     * @brief 精度・性能オプション付き正確フレームシーク（秒指定）
     *
     * @param seconds 取得したいフレームの再生位置 [秒]
     * @param options 精度・性能制御オプション
     * @return VideoFrame（requireExactMatch=true で一致なしの場合は isValid()==false）
     */
    VideoFrame seekToSecondsAccurate(double seconds, const SeekOptions& options);

    // ============================================================
    // 色空間変換
    // ============================================================

    /**
     * @brief 出力色空間変換モードを設定する
     * @param mode 変換モード（デフォルト: ColorSpaceConversion::Auto）
     * @param params トーンマッピングパラメータ（HDRtoSDR系モード時に有効）
     * @note open() の前後どちらでも設定可能。次フレームデコード時から適用される。
     */
    void setColorSpaceConversion(ColorSpaceConversion mode,
                                  const ToneMappingParams& params = ToneMappingParams{});

    /**
     * @brief 現在の色空間変換モードを返す
     */
    ColorSpaceConversion getColorSpaceConversion() const;

    /**
     * @brief ソース映像が HDR かどうかを返す
     * @return HDR なら true（open() 後に呼ぶこと）
     */
    bool isSourceHDR() const;

    /**
     * @brief ソース映像の色空間情報を返す（ColorPrimaries + TransferCharacteristics）
     * @return {ColorPrimaries::Unspecified, TransferCharacteristics::Unspecified} は open() 前
     */
    std::pair<ColorPrimaries, TransferCharacteristics> getSourceColorInfo() const;

    /**
     * @brief ソース映像のピクセルフォーマットを返す
     *
     * VideoStreamInfo に記録されたフォーマット情報を返す。
     * open() 前は PixelFormat::None を返す。
     * デコーダーが HW フォーマット（VIDEOTOOLBOX 等）を返す場合は
     * そのフォーマット値になることがある。
     *
     * @return open() 後の動画ストリームのピクセルフォーマット
     */
    PixelFormat getSourcePixelFormat() const;

    /**
     * @brief ソース映像が 10bit 以上かどうかを返す
     *
     * P010LE (P010) / YUV420P10LE / YUV422P10LE の場合に true を返す。
     * open() 前は false を返す。
     *
     * @return 10bit フォーマットなら true
     */
    bool isSource10bit() const;

    // ============================================================
    // プレビュー品質・高負荷対策
    // ============================================================

    /**
     * @brief プレビュー品質モードを設定する
     *
     * 高負荷（4K多トラック等）時に解像度を下げてプレビューを維持する。
     * decodeNextFrame() / seekToPts() 等で返す VideoFrame の解像度に影響する。
     * exportRange() / exportTimeline() には影響しない（常にフル解像度でエンコード）。
     *
     * @param quality 品質モード（デフォルト: PreviewQuality::Full）
     */
    void setPreviewQuality(PreviewQuality quality);

    /**
     * @brief 現在のプレビュー品質モードを返す
     */
    PreviewQuality getPreviewQuality() const;

    /**
     * @brief プレビュー解像度スケールを数値で設定する（0.125〜1.0）
     *
     * setPreviewQuality() の代替。より細かい制御が必要な場合に使用。
     * 0.5 → 1/2 解像度、0.25 → 1/4 解像度
     * エクスポート時は常に 1.0 が使用される。
     *
     * @param scale スケール (0.125〜1.0)
     */
    void setPreviewScale(float scale);

    /**
     * @brief 現在のプレビュースケールを返す（0.125〜1.0）
     */
    float getPreviewScale() const;

    /**
     * @brief 合成間引き間隔を設定する（CPUコンポジタ用）
     *
     * N を指定すると N フレームに 1 フレームの割合でコンポジットを実行し、
     * 残りはキャッシュフレームを使い回す。
     * 1 = 間引きなし（デフォルト）, 2 = 2 フレームに 1 回, 4 = 4 フレームに 1 回
     *
     * @param interval 間引き間隔（1〜8）
     */
    void setCompositorFrameInterval(int interval);

    /**
     * @brief 現在の合成間引き間隔を返す
     */
    int getCompositorFrameInterval() const;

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

    // ============================================================
    // フレーム番号API（CFR素材向け）
    // ============================================================

    /**
     * @brief 総フレーム数を返す（CFR前提）
     * @return フレーム数（不明時は0）
     */
    int64_t getTotalFrameCount() const;

    /**
     * @brief フレーム番号指定でデコード（CFR専用）
     * @param frameNumber 0始まりのフレーム番号
     * @return 対応するVideoFrame
     */
    VideoFrame decodeFrameAt(int64_t frameNumber);

    // ============================================================
    // タイムコードAPI（SMPTE）
    // ============================================================

    /**
     * @brief PTSをSMPTEタイムコードに変換する
     * @param pts 変換対象のPTS（動画タイムベース基準）
     * @return Timecode構造体
     */
    Timecode ptsToTimecode(int64_t pts) const;

    /**
     * @brief タイムコード文字列を解析してシークする
     * @param tc SMPTEタイムコード（例: "01:00:00:00"）
     * @return シーク先のVideoFrame
     */
    VideoFrame seekToTimecode(const Timecode& tc);

    // ============================================================
    // 音声波形ピーク取得（DAW波形表示用）
    // ============================================================

    /**
     * @brief 指定範囲の音声ピーク/RMSデータを取得する
     *
     * DAWの波形表示（WaveformView）に必要なデータを計算して返す。
     * 処理はブロッキング（全範囲をデコードする）。
     *
     * @param startSec  解析開始時刻[秒]
     * @param endSec    解析終了時刻[秒]（0=ファイル末まで）
     * @param numBands  時間軸の分割数（バンド数、デフォルト512）
     * @return AudioPeakData（ピーク・RMS値）
     * @warning この関数はブロッキング処理です。UI スレッドから直接呼ぶと
     *          フリーズの原因になります。UI からは getAudioPeaksAsync() の使用を推奨します。
     */
    AudioPeakData getAudioPeaks(double startSec, double endSec, int numBands = 512);

    // ============================================================
    // マルチストリーム音声選択
    // ============================================================

    /**
     * @brief デコードに使う音声ストリームインデックスを設定する
     * @param streamIdx 音声ストリームインデックス（-1=デフォルト）
     */
    void setActiveAudioStreamIndex(int streamIdx);

    /**
     * @brief 現在アクティブな音声ストリームインデックスを取得する
     */
    int getActiveAudioStreamIndex() const;

    // ============================================================
    // メタデータ
    // ============================================================

    /**
     * @brief コンテナメタデータ（タグ）を取得する
     * @return キーと値のマップ（例: {"title": "...", "artist": "..."}）
     */
    std::map<std::string, std::string> getMetadata() const;

    // ============================================================
    // フェーズ1: DAW特化型 - タスク1: サンプルレベルタイムライン
    // ============================================================

    /**
     * @brief 音声サンプル総数を返す（ファイル全体）
     * @return サンプル総数（ファイル未オープン時は0）
     */
    int64_t getTotalSamples() const;

    /**
     * @brief PTSを音声サンプルインデックスに変換する
     * @param pts 変換元PTS（動画タイムベース基準）
     * @return サンプルインデックス
     */
    int64_t ptsToSample(int64_t pts) const;

    /**
     * @brief 音声サンプルインデックスをPTSに変換する
     * @param sampleIndex サンプルインデックス
     * @return PTS（動画タイムベース基準）
     */
    int64_t sampleToPts(int64_t sampleIndex) const;

    /**
     * @brief 指定サンプルインデックスの音声フレームをデコードする
     * @param sampleIndex サンプルインデックス
     * @return AudioFrame
     */
    AudioFrame decodeAudioAtSample(int64_t sampleIndex);

    /**
     * @brief 指定サンプルインデックスにシークする
     * @param sampleIndex サンプルインデックス
     * @return 成功=true
     */
    bool seekToSample(int64_t sampleIndex);

    // ============================================================
    // フェーズ1: DAW特化型 - タスク2: 同期精度制御
    // ============================================================

    /**
     * @brief 映像・音声同期の許容誤差を設定する（デフォルト: 40ms）
     * @param seconds 許容誤差[秒]（最小: 1ms）
     */
    void setSyncTolerance(double seconds);

    /**
     * @brief 現在の同期許容誤差を取得する
     * @return 同期許容誤差[秒]
     */
    double getSyncTolerance() const;

    /**
     * @brief 遅延フレームを破棄する閾値を設定する
     *
     * リアルタイム再生中、映像フレームがこの時間より遅延している場合に
     * 破棄してスキップする（映像が音声に追いつくまでフレームを飛ばす）。
     *
     * setSyncTolerance() との違い:
     * - setSyncTolerance(): 映像が「表示してよい」範囲（早すぎ/遅すぎの許容誤差）
     * - setLateFrameDropThreshold(): 映像が「遅れすぎて破棄すべき」閾値
     *
     * デフォルト: 200ms（PlaybackController内のハードコード値と一致させること）
     *
     * @param seconds 閾値（秒）。0より大きい値。推奨: 0.1〜0.5秒
     */
    void setLateFrameDropThreshold(double seconds);

    /**
     * @brief 遅延フレーム破棄閾値を返す
     */
    double getLateFrameDropThreshold() const;

    // ============================================================
    // フェーズ1: DAW特化型 - タスク3: スクラブ最適化
    // ============================================================

    /**
     * @brief 先読みフレーム数を設定する（プリロード最適化）
     * @param n 先読みフレーム数（デフォルト: 5）
     */
    void setPreloadAheadFrames(int n);

    /**
     * @brief 後読みフレーム数を設定する（逆スクラブ最適化）
     * @param n 後読みフレーム数（デフォルト: 2）
     */
    void setPreloadBehindFrames(int n);

    /**
     * @brief 指定PTSのフレームをキャッシュから取得する（ノンブロッキング）
     * @param pts 取得したいPTS
     * @return キャッシュヒット時はVideoFrame、ミス時はisValid()==false
     */
    VideoFrame peekFrame(int64_t pts);

    // ============================================================
    // フェーズ1: DAW特化型 - タスク4: 音声タイムストレッチ (WSOLA)
    // ============================================================

    /**
     * @brief 音声タイムストレッチを設定する
     * @param ratio         1.0=等速、0.5=半速、2.0=2倍速
     * @param preservePitch true=ピッチ保持(WSOLA)、false=単純リサンプル
     */
    void setAudioTimeStretch(double ratio, bool preservePitch = true);

    // ============================================================
    // フェーズ1: DAW特化型 - タスク5: 映像オフセット補正
    // ============================================================

    /**
     * @brief 映像のサンプル単位オフセットを設定する
     *
     * 音声に対して映像の表示タイミングをサンプル単位でずらす。
     * 正の値 = 映像を遅らせる（音声が先行）
     * 負の値 = 映像を早める（映像が先行）
     *
     * @param offsetSamples オフセット量（サンプル数）
     */
    void setVideoOffsetSamples(int64_t offsetSamples);

    /**
     * @brief 現在の映像オフセット（サンプル数）を取得する
     */
    int64_t getVideoOffsetSamples() const;

    // ============================================================
    // フェーズ2: Premiereクラス - タスク6-7: クリップ/マルチトラック
    // ============================================================

    /**
     * @brief 編集タイムラインへの参照を返す（マルチトラック編集用）
     *
     * EditTimeline はトラック・クリップの追加/削除/移動/トリムなど
     * 非線形編集に必要な操作を提供する。
     */
    EditTimeline& getEditTimeline();
    const EditTimeline& getEditTimeline() const;

    // ============================================================
    // フェーズ2: Premiereクラス - タスク8: コンポジター
    // ============================================================

    /**
     * @brief CPUコンポジターへの参照を返す
     *
     * CompositorEngine は複数VideoFrameのブレンド、トランジション、
     * 変形（スケール/回転/クロップ）を提供する。
     */
    CompositorEngine& getCompositor();

    /**
     * @brief GPU コンポジタ（macOS: Metal / Windows: D3D11）を有効化する
     *
     * Metal が利用可能な macOS 環境では以降のコンポジット処理が GPU で実行される。
     * 非対応環境や初期化失敗時は false を返し、CPU フォールバックのまま継続する。
     *
     * @return 成功=true（Metal 有効化）、失敗=false（CPU フォールバック継続）
     */
    bool enableGpuCompositor();

    /**
     * @brief 現在使用中のコンポジタ Tier を返す
     * @return CompositorTier::CpuFallback / GpuMetal / GpuD3D11
     */
    CompositorTier getActiveCompositorTier() const;

    // ============================================================
    // フェーズ2: Premiereクラス - タスク9: キーフレームアニメーション
    // ============================================================

    /**
     * @brief キーフレームエンジンへの参照を返す
     *
     * KeyframeEngine は各クリッププロパティ（不透明度/位置/スケール等）の
     * キーフレームアニメーション補間を提供する。
     */
    KeyframeEngine& getKeyframeEngine();

    // ============================================================
    // フェーズ2: Premiereクラス - タスク14: Undo/Redo
    // ============================================================

    /**
     * @brief 編集履歴（Undo/Redo）への参照を返す
     */
    EditHistory& getEditHistory();

    /**
     * @brief コマンドを実行してUndo履歴に記録する
     * @param cmd 実行するEditCommandのunique_ptr
     */
    void executeCommand(std::unique_ptr<EditCommand> cmd);

    // ============================================================
    // フェーズ2: Premiereクラス - タスク15: XML/EDLエクスポート
    // ============================================================

    /**
     * @brief タイムラインをFCPXML形式でエクスポートする
     * @param timeline エクスポートするEditTimeline
     * @param outputPath 出力ファイルパス
     * @param projectName プロジェクト名（デフォルト: "Untitled"）
     * @return 成功=true
     */
    bool exportFcpXml(const EditTimeline& timeline,
                      const std::string& outputPath,
                      const std::string& projectName = "Untitled");

    /**
     * @brief タイムラインをCMX3600 EDL形式でエクスポートする
     * @param timeline エクスポートするEditTimeline
     * @param outputPath 出力ファイルパス
     * @param title EDLタイトル（デフォルト: "UNTITLED"）
     * @return 成功=true
     */
    bool exportEdl(const EditTimeline& timeline,
                   const std::string& outputPath,
                   const std::string& title = "UNTITLED");

    /**
     * @brief タイムラインをエンコード/エクスポートする
     * @param timeline エクスポートするEditTimeline
     * @param profile  エクスポートプロファイル
     * @param progressCb 進捗コールバック（省略可）
     * @return 成功=true
     */
    bool exportTimeline(const EditTimeline& timeline,
                        const ExportProfile& profile,
                        ProgressCallback progressCb = nullptr);

    /**
     * @brief タイムラインの指定区間を合成して 1 本の動画にエクスポートする
     *
     * [startPts, endPts)（timeline.getTimeBase() 基準）を出力フレームレートで走査し、
     * 各時刻で最前面（zOrder 最大）の映像クリップのソースフレームを配置する。
     * 複数のソースファイルを跨いでよく、クリップが無い時刻は黒フレームになる。
     * クリップの不透明度（Clip::opacity、ClipProperty::Opacity キーフレームがあれば
     * その時刻の値）は黒背景に対して適用するため、0→1 のキーフレームで黒からの
     * フェードイン、1→0 で黒へのフェードアウトになる。
     * 本エンジンでファイルを開いておく必要はない（ソースは内部で個別に開く）。
     *
     * - 出力解像度: profile.video.width/height。0 なら最初の映像クリップのソース寸法。
     *   寸法の異なるソースはアスペクト比を保って縮小/拡大し、余白は黒。
     * - 出力フレームレート: profile.video.frameRate。未指定なら最初の映像クリップのソース。
     * - 音声: profile.externalAudioData を区間先頭=0秒として mux する（空なら音声なし）。
     *
     * @return 成功=true。キャンセル時は false で getLastError()==ExportCancelled。
     */
    bool exportTimelineRange(const EditTimeline& timeline,
                             int64_t startPts,
                             int64_t endPts,
                             const ExportProfile& profile,
                             ProgressCallback progressCb = nullptr);

    // ============================================================
    // フェーズ2: Premiereクラス - タスク12: プロキシメディア
    // ============================================================

    /**
     * @brief プロキシメディアを登録する
     *
     * 低解像度のプロキシファイルを登録することで、編集時は
     * プロキシを使用し、エクスポート時は元ファイルを参照できる。
     *
     * @param originalPath 元ファイルパス
     * @param proxyPath    プロキシファイルパス
     * @return 成功=true
     */
    bool registerProxyMedia(const std::string& originalPath,
                            const std::string& proxyPath);

    /**
     * @brief プロキシメディアモードを切り替える
     * @param useProxy true=プロキシ使用、false=元ファイル使用
     */
    void setUseProxyMedia(bool useProxy);

    /**
     * @brief 現在プロキシモードか否かを返す
     */
    bool isUsingProxyMedia() const;

    // ============================================================
    // Round2: 音声レイテンシ補正
    // ============================================================

    /**
     * @brief 音声出力レイテンシをサンプル数で設定する
     * @param samples レイテンシ量（サンプル数）
     *        正の値 = 映像を遅らせる（音声が先に出る）
     */
    void setAudioLatencyCompensation(int64_t samples);

    /**
     * @brief 現在設定されている音声レイテンシ（サンプル数）を取得する
     */
    int64_t getAudioLatencyCompensation() const;

    /**
     * @brief レイテンシを秒単位で取得する
     */
    double getAudioLatencySeconds() const;

    // ============================================================
    // Round2: リアルタイム再生
    // ============================================================

    /**
     * @brief 映像フレームコールバックを登録する
     * @param cb 映像フレーム準備完了時に呼ばれるコールバック（VideoThreadから呼ばれる）
     */
    void setVideoCallback(VideoFrameCallback cb);

    /**
     * @brief 音声フレームコールバックを登録する
     * @param cb 音声フレーム準備完了時に呼ばれるコールバック（AudioThreadから呼ばれる）
     */
    void setAudioCallback(AudioFrameCallback cb);

    /**
     * @brief リアルタイム再生を開始する（3スレッド: Demux/Video/Audio）
     * @return 成功=true（先にopen()が必要）
     */
    bool startRealtimePlayback();

    /**
     * @brief リアルタイム再生を停止してスレッドを終了する
     */
    void stopRealtimePlayback();

    /**
     * @brief 再生を一時停止する
     */
    void pausePlayback();

    /**
     * @brief 一時停止から再開する
     */
    void resumePlayback();

    /**
     * @brief 再生中か否かを返す
     */
    bool isPlaying() const;

    /**
     * @brief 一時停止中か否かを返す
     */
    bool isPaused() const;

    /**
     * @brief 現在の再生状態を返す
     *
     * リアルタイム統合やUIのボタン状態管理に使用する。
     * startRealtimePlayback() 前は PlaybackState::Idle を返す。
     *
     * @return PlaybackState (Idle / Playing / Paused / Buffering / EndOfStream / Error)
     */
    PlaybackState getPlaybackState() const;

    /**
     * @brief リアルタイム再生の統計情報を返す
     *
     * startRealtimePlayback() 後からの累積統計。
     * droppedFrames・avgDecodeTimeMs・avgLatencyMs・currentFps など。
     * 停止中は全フィールド 0 のデフォルト値を返す。
     *
     * @return RealtimeStatistics
     */
    RealtimeStatistics getRealtimeStatistics() const;

    /**
     * @brief リアルタイム再生統計カウンタをリセットする
     *
     * シーク後など計測区間をリセットしたい場合に呼ぶ。
     */
    void resetRealtimeStatistics();

    /**
     * @brief リアルタイム再生のパケットキュー上限を設定する（バックプレッシャ制御）
     *
     * UIスレッドが重い・コールバックが遅い場合にキューを小さくすると、
     * Demuxスレッドが自動的にブロックされてメモリ過多を防ぐ。
     *
     * デフォルトは映像・音声ともに 60 パケット。
     * 大きくするとバッファリング余裕が増えるが、メモリを多く使用する。
     *
     * @param maxVideoPackets 映像キューの最大パケット数（1以上）
     * @param maxAudioPackets 音声キューの最大パケット数（-1 で映像と同値）
     */
    void setRealtimeQueueLimit(int maxVideoPackets, int maxAudioPackets = -1);

    /**
     * @brief 映像パケットキュー上限を設定する（バックプレッシャ制御）
     *
     * デフォルト: 60。UIが重い場合は小さく（10〜20）設定して
     * メモリ消費とフレームドロップのバランスを取る。
     *
     * @param maxPackets キュー上限（1以上）
     */
    void setVideoQueueLimit(int maxPackets);

    /**
     * @brief 音声パケットキュー上限を設定する（バックプレッシャ制御）
     *
     * @param maxPackets キュー上限（1以上）
     */
    void setAudioQueueLimit(int maxPackets);

    /**
     * @brief 再生速度を設定する（1.0=等速、0.5=半速、2.0=2倍速）
     */
    void setPlaybackSpeed(double speed);

    /**
     * @brief 現在の再生位置を秒単位で返す（Audioマスタークロック基準）
     */
    double getPlaybackPositionSeconds() const;

    // ============================================================
    // Round2: 非同期音声ピーク解析
    // ============================================================

    /**
     * @brief 音声ピーク解析をバックグラウンドで非同期実行する
     *
     * getAudioPeaks()のノンブロッキング版。完了時にcbが呼ばれる。
     * キャッシュヒット時は即時（同スレッド）でcbを呼ぶ。
     *
     * @param startSec  解析開始時刻[秒]
     * @param endSec    解析終了時刻[秒]（0=ファイル末尾まで）
     * @param numBands  時間軸分割数（デフォルト: 512）
     * @param cb        解析完了コールバック
     */
    void getAudioPeaksAsync(double startSec,
                             double endSec,
                             int numBands,
                             AudioPeakCallback cb);

    /**
     * @brief 進行中の非同期ピーク解析をキャンセルする
     */
    void cancelAudioPeakAnalysis();

    /**
     * @brief 非同期ピーク解析が実行中か否かを返す
     */
    bool isAudioPeakAnalysisRunning() const;

    /**
     * @brief 非同期ピーク解析の進捗（0.0〜1.0）を返す
     */
    double getAudioPeakAnalysisProgress() const;

    /**
     * @brief キャッシュから音声ピークデータをノンブロッキングで取得する
     * @return キャッシュヒット時はAudioPeakData、ミス時はnullopt
     */
    std::optional<AudioPeakData> getCachedAudioPeaks(double startSec,
                                                      double endSec,
                                                      int numBands) const;

    // ============================================================
    // Round2: バックグラウンドエクスポート
    // ============================================================

    /**
     * @brief バックグラウンドスレッドでエクスポートを開始する
     *
     * UIをブロックしないエクスポート。進捗と完了をコールバックで通知。
     * 既に実行中の場合はfalseを返す。
     *
     * @param startPts    開始PTS（動画タイムベース基準）
     * @param endPts      終了PTS（動画タイムベース基準）
     * @param profile     エクスポートプロファイル
     * @param progressCb  進捗コールバック（0.0〜1.0）
     * @param completeCb  完了コールバック（成功/失敗）
     * @return 開始成功=true
     */
    bool startBackgroundExport(int64_t startPts,
                                int64_t endPts,
                                const ExportProfile& profile,
                                BgExportProgressCallback progressCb = nullptr,
                                BgExportCompleteCallback completeCb = nullptr);

    /**
     * @brief バックグラウンドエクスポートをキャンセルする
     */
    void cancelBackgroundExport();

    /**
     * @brief バックグラウンドエクスポートが実行中か否かを返す
     */
    bool isBackgroundExportRunning() const;

    /**
     * @brief バックグラウンドエクスポートの進捗（0.0〜1.0）を返す
     */
    double getBackgroundExportProgress() const;

    /**
     * @brief バックグラウンドエクスポートの完了を待つ（ブロッキング）
     */
    void waitForBackgroundExport();

    // ============================================================
    // Round2: プリフェッチスレッド制御
    // ============================================================

    /**
     * @brief バックグラウンドプリフェッチスレッドを有効/無効にする
     *
     * 有効化時は先行デコードスレッドを起動してフレームキャッシュを先読みする。
     * setPreloadAheadFrames() / setPreloadBehindFrames() で設定した枚数分をデコードする。
     *
     * @param enable true=有効化、false=停止
     */
    void enablePrefetch(bool enable);

    /**
     * @brief 指定PTSを中心としたプリフェッチをリクエストする
     *
     * プリフェッチスレッドが起動中の場合、このPTSを中心に
     * 前後フレームを先行デコードするよう要求する。
     *
     * @param pts プリフェッチ中心PTS
     */
    void requestPrefetch(int64_t pts);

    // ============================================================
    // マルチトラック音声ミキサー
    // ============================================================

    /**
     * @brief 指定トラックのミックス設定を行う
     *
     * trackIndex で対象トラックを指定する。open() 後に呼ぶこと。
     * 設定は close() や resetAllAudioTrackMixSettings() を呼ぶまで保持される。
     *
     * @param settings ミックス設定（trackIndex で対象トラックを指定）
     * @note trackIndex がファイルに存在しない場合、mixAudioTracksAtPts() 呼び出し時に無視される。
     */
    void setAudioTrackMixSettings(const AudioTrackMixSettings& settings);

    /**
     * @brief 指定トラックのミックス設定を取得する
     *
     * @param trackIndex トラックインデックス（0始まり）
     * @return 登録済み設定。未登録の場合はデフォルト値（volume=1.0, pan=0.0）を返す。
     */
    AudioTrackMixSettings getAudioTrackMixSettings(int trackIndex) const;

    /**
     * @brief 全トラックのミックス設定をリセットし、マスターボリュームを 1.0 に戻す
     */
    void resetAllAudioTrackMixSettings();

    /**
     * @brief 全音声トラックをミックスして AudioFrame を返す
     *
     * open() で開いたファイルの全音声トラックを指定 PTS でデコードし、
     * setAudioTrackMixSettings() の volume / pan / mute / solo 設定を適用して
     * 全トラックを加算合成した AudioFrame を返す。
     *
     * - solo が 1 つでもあればソロトラックのみ出力
     * - muted なトラックは加算しない
     * - 最終段でマスターボリュームを適用し、-1.0〜+1.0 にクランプする
     *
     * 出力フォーマットは FLTP（32bit float 平面形式）固定。
     * 出力チャンネル数はファイル第0音声ストリームのチャンネル数に従う。
     *
     * @param pts 取得したい PTS（動画タイムベース基準）
     * @return ミックス済み AudioFrame。トラックが存在しないか全てミュートの場合は isValid()==false
     */
    AudioFrame mixAudioTracksAtPts(int64_t pts);

    /**
     * @brief マスターボリュームを設定する（全トラック合算後に適用）
     * @param vol ボリューム倍率 (0.0〜4.0、デフォルト 1.0)
     *            内部で std::clamp(vol, 0.0f, 4.0f) される。
     */
    void setMasterVolume(float vol);

    /**
     * @brief 現在のマスターボリュームを取得する
     * @return マスターボリューム倍率
     */
    float getMasterVolume() const;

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
