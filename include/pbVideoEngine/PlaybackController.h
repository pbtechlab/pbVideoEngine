/**
 * @file PlaybackController.h
 * @brief リアルタイム再生コントローラー
 *
 * 映像スレッドと音声スレッドを独立して管理し、
 * Audioマスタークロックに基づいて映像の表示タイミングを制御する。
 *
 * ## アーキテクチャ
 *   AudioThread → Demuxer から音声パケット取得 → AudioDecoder でデコード
 *               → AudioProcessor で変換 → AudioCallback → マスタークロック更新
 *   VideoThread → Demuxer から映像パケット取得 → VideoDecoder でデコード
 *               → PTSチェック → VideoCallback (タイミング合致時)
 */

#pragma once

#include "Types.h"
#include <memory>
#include <functional>

namespace pbve {

// 前方宣言
class Demuxer;
class VideoDecoder;
class AudioDecoder;
class AudioProcessor;
class TimelineController;
class FrameCache;

/// 映像フレームコールバック
using VideoFrameCallback = std::function<void(const VideoFrame&)>;

/// 音声フレームコールバック
using AudioFrameCallback = std::function<void(const AudioFrame&)>;

/**
 * @class PlaybackController
 * @brief 映像・音声の2スレッドリアルタイム再生管理クラス
 *
 * ## スレッドモデル
 *   AudioThread: Demuxerから音声パケットを読み出しデコード → コールバック呼び出し
 *                → デコード完了後にマスタークロックを更新
 *   VideoThread: Demuxerから映像パケットを読み出しデコード
 *                → マスタークロックとPTSを比較
 *                → syncTolerance 以内なら videoCallback 呼び出し
 *                → 大幅に遅れていればスキップ、先行していれば待機
 */
class PlaybackController {
public:
    /**
     * @brief コントローラーが使用するコンポーネントへの参照
     *
     * demuxer と videoDecoder は必須。
     * audioDecoder が nullptr の場合は映像のみ再生（音声なし）。
     * audioProcessor / timeline / frameCache は省略可能。
     */
    struct Components {
        Demuxer*            demuxer          = nullptr;  ///< 必須
        VideoDecoder*       videoDecoder     = nullptr;  ///< 必須
        AudioDecoder*       audioDecoder     = nullptr;  ///< 省略可（映像のみ再生）
        AudioProcessor*     audioProcessor   = nullptr;  ///< 省略可
        TimelineController* timeline         = nullptr;  ///< 省略可
        FrameCache*         frameCache       = nullptr;  ///< 省略可
    };

    PlaybackController();
    ~PlaybackController();

    PlaybackController(const PlaybackController&) = delete;
    PlaybackController& operator=(const PlaybackController&) = delete;

    // ============================================================
    // コールバック登録
    // ============================================================

    /**
     * @brief 映像フレームコールバックを登録する
     * @param cb 映像フレームが準備できたときに呼ばれるコールバック
     *           VideoThread から呼ばれるため、スレッドセーフな処理が必要
     */
    void setVideoCallback(VideoFrameCallback cb);

    /**
     * @brief 音声フレームコールバックを登録する
     * @param cb 音声フレームが準備できたときに呼ばれるコールバック
     *           AudioThread から呼ばれるため、スレッドセーフな処理が必要
     */
    void setAudioCallback(AudioFrameCallback cb);

    // ============================================================
    // 再生制御
    // ============================================================

    /**
     * @brief 再生を開始する
     * @param components 使用するデコーダー群への参照
     * @return 成功=true（demuxerとvideoDecoderが必須）
     */
    bool start(const Components& components);

    /**
     * @brief 再生を停止してスレッドを終了する
     */
    void stop();

    /**
     * @brief 再生を一時停止する
     */
    void pause();

    /**
     * @brief 一時停止から再開する
     */
    void resume();

    /**
     * @brief 再生中か否か
     */
    bool isPlaying() const;

    /**
     * @brief 一時停止中か否か
     */
    bool isPaused() const;

    /**
     * @brief 現在の再生状態を返す
     *
     * PlaybackState::Buffering は videoPacketQueue が空かつ EOS 未到達の場合。
     * @return PlaybackState
     */
    PlaybackState getState() const;

    /**
     * @brief 現在の再生状態を返す（getState() の別名）
     *
     * スレッドセーフ。atomic な状態フラグから即座に返す。
     * @return PlaybackState
     */
    PlaybackState getPlaybackState() const;

    /**
     * @brief リアルタイム再生の統計情報を返す
     *
     * droppedFrames / renderedFrames / avgDecodeTimeMs / avgLatencyMs /
     * currentFps / videoQueueSize / audioQueueSize を含む。
     * startRealtimePlayback() 後からの累積値。
     * @return RealtimeStatistics
     */
    RealtimeStatistics getStatistics() const;

    /**
     * @brief リアルタイム再生の統計情報を返す（getStatistics() の別名）
     *
     * スレッドセーフ。デバッグ・パフォーマンス監視に使用する。
     * @return RealtimeStatistics スナップショット
     */
    RealtimeStatistics getRealtimeStatistics() const;

    /**
     * @brief 統計カウンタをリセットする
     *
     * 計測区間をリセットしたい場合（例: シーク後）に呼ぶ。
     */
    void resetStatistics();

    /**
     * @brief 統計カウンタをリセットする（resetStatistics() の別名）
     *
     * 新しい再生セッション開始時などに使用する。
     */
    void resetRealtimeStatistics();

    /**
     * @brief 映像・音声パケットキューの上限を設定する（バックプレッシャ制御）
     *
     * UIが重い・コールバックが遅い場合にキューを小さくすると
     * Demuxスレッドがブロックされ、メモリ使用量を抑制できる。
     * デフォルトは映像・音声ともに 60 パケット。
     *
     * @param maxVideoPackets 映像キューの最大パケット数（1以上）
     * @param maxAudioPackets 音声キューの最大パケット数（-1 で映像と同値）
     */
    void setFrameQueueLimit(int maxVideoPackets, int maxAudioPackets = -1);

    /**
     * @brief 映像パケットキューの上限を設定する（バックプレッシャ制御）
     *
     * デフォルト: 60 パケット。
     * UIが重い場合は小さく（例: 10〜20）設定することで
     * メモリ消費を抑えてフレームを積極的にドロップさせる。
     *
     * @param maxPackets キュー上限（1以上）
     */
    void setVideoQueueLimit(int maxPackets);

    /**
     * @brief 音声パケットキューの上限を設定する（バックプレッシャ制御）
     *
     * @param maxPackets キュー上限（1以上）
     */
    void setAudioQueueLimit(int maxPackets);

    /**
     * @brief 映像パケットキューの現在の上限を返す
     */
    int getVideoQueueLimit() const;

    /**
     * @brief 音声パケットキューの現在の上限を返す
     */
    int getAudioQueueLimit() const;

    /**
     * @brief 再生速度を設定する
     * @param speed 1.0=等速、0.5=半速、2.0=2倍速
     */
    void setPlaybackSpeed(double speed);

    /**
     * @brief 現在の再生位置を秒単位で返す（Audioマスタークロック基準）
     * @return 再生位置[秒]
     */
    double getPlaybackPositionSeconds() const;

    /**
     * @brief 現在の再生位置をPTSで返す（映像タイムベース 1/90000 仮定）
     */
    int64_t getPlaybackPositionPts() const;

    /**
     * @brief A/V同期の許容誤差を設定する
     * @param toleranceSec 許容誤差[秒]（デフォルト: 0.005 = 5ms）
     */
    void setSyncTolerance(double toleranceSec);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
