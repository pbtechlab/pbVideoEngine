/**
 * @file Timeline.h
 * @brief クリップ・トラック・編集タイムライン
 *
 * マルチトラック編集タイムラインのデータモデルを定義する。
 * クリップ変形・ブレンド・トランジション・キーフレームアニメーションを含む。
 */
#pragma once
#include "Types.h"
#include <vector>
#include <string>
#include <functional>
#include <map>
#include <memory>
#include <optional>

namespace pbve {

// ============================================================
// クリップ変形・ブレンド
// ============================================================

/// ブレンドモード
enum class BlendMode {
    Normal = 0,  ///< 通常合成
    Add,         ///< 加算
    Multiply,    ///< 乗算
    Screen,      ///< スクリーン
    Overlay,     ///< オーバーレイ
    Darken,      ///< 暗く
    Lighten,     ///< 明るく
    Difference,  ///< 差の絶対値
};

/// クリップ変形パラメータ
struct TransformParams {
    float x = 0.0f;          ///< X 位置オフセット [px]
    float y = 0.0f;          ///< Y 位置オフセット [px]
    float scaleX = 1.0f;     ///< X スケール
    float scaleY = 1.0f;     ///< Y スケール
    float rotation = 0.0f;   ///< 回転角度 [deg]
    float anchorX = 0.5f;    ///< アンカー X (0.0〜1.0)
    float anchorY = 0.5f;    ///< アンカー Y (0.0〜1.0)
    int cropLeft = 0;         ///< クロップ左 [px]
    int cropRight = 0;        ///< クロップ右 [px]
    int cropTop = 0;          ///< クロップ上 [px]
    int cropBottom = 0;       ///< クロップ下 [px]
};

/// キーフレーム補間タイプ
enum class InterpolationType {
    Linear = 0,   ///< 線形補間
    Bezier,       ///< ベジェ補間
    Hold,         ///< ステップ（前値保持）
    EaseIn,       ///< イーズイン
    EaseOut,      ///< イーズアウト
};

/// キーフレーム点
struct KeyframePoint {
    int64_t timePts = 0;                              ///< タイムライン上のPTS
    float value = 0.0f;                               ///< 値
    InterpolationType interp = InterpolationType::Linear;
    float handleInX = 0.0f, handleInY = 0.0f;        ///< ベジェ制御点（in）
    float handleOutX = 0.0f, handleOutY = 0.0f;      ///< ベジェ制御点（out）
};

/// アニメーションプロパティID
enum class ClipProperty {
    Opacity = 0,  ///< 不透明度
    PosX,         ///< X位置
    PosY,         ///< Y位置
    ScaleX,       ///< Xスケール
    ScaleY,       ///< Yスケール
    Rotation,     ///< 回転
    Volume,       ///< 音量
    CropLeft,     ///< クロップ左
    CropRight,    ///< クロップ右
    CropTop,      ///< クロップ上
    CropBottom,   ///< クロップ下
};

// ============================================================
// トランジション
// ============================================================

/// トランジション種別
enum class TransitionType {
    None = 0,     ///< なし
    Crossfade,    ///< クロスフェード（アルファ）
    Dissolve,     ///< ディゾルブ（輝度ベース）
    WipeLeft,     ///< ワイプ左→右
    WipeRight,    ///< ワイプ右→左
    WipeUp,       ///< ワイプ上→下
    WipeDown,     ///< ワイプ下→上
};

/// クリップ間トランジション
struct Transition {
    TransitionType type = TransitionType::None;
    int64_t durationPts = 0;   ///< トランジション期間 [PTS]
};

// ============================================================
// クリップ
// ============================================================

/// メディアソース参照
struct MediaSource {
    std::string filePath;             ///< ファイルパス
    int videoStreamIndex = -1;        ///< 動画ストリームインデックス（-1=なし）
    int audioStreamIndex = -1;        ///< 音声ストリームインデックス（-1=なし）
};

/// クリップID型
using ClipId = int;
/// 無効なクリップIDを表す定数
constexpr ClipId kInvalidClipId = -1;

/**
 * @struct Clip
 * @brief タイムライン上の1クリップ
 *
 * ソースファイルの一部範囲をタイムライン上の指定位置に配置する単位。
 * タイムライン座標と、ソース内のin/out点を独立して管理する。
 */
struct Clip {
    ClipId id = kInvalidClipId;   ///< クリップ固有ID
    MediaSource source;           ///< ソースメディア参照

    // タイムライン配置
    int64_t timelineStartPts = 0;    ///< タイムライン上の開始PTS
    int64_t sourceInPts = 0;         ///< ソース内の開始PTS（in点）
    int64_t sourceOutPts = 0;        ///< ソース内の終了PTS（out点）
    TimeBase timeBase;               ///< PTS タイムベース

    // 表示設定
    float opacity = 1.0f;            ///< 不透明度 [0.0〜1.0]
    TransformParams transform;        ///< 変形パラメータ
    BlendMode blendMode = BlendMode::Normal;  ///< ブレンドモード

    // トランジション（次クリップとの繋ぎ）
    Transition transitionOut;  ///< 出力側トランジション

    // アニメーションカーブ [ClipProperty → KeyframePoints]
    std::map<ClipProperty, std::vector<KeyframePoint>> keyframes;  ///< キーフレームマップ

    /// クリップのタイムライン上の尺（PTS単位）を返す
    int64_t timelineDurationPts() const { return sourceOutPts - sourceInPts; }

    /// クリップのタイムライン上の終了PTSを返す
    int64_t timelineEndPts() const { return timelineStartPts + timelineDurationPts(); }

    /// クリップが有効かどうかを返す
    bool isValid() const { return id != kInvalidClipId && !source.filePath.empty(); }
};

// ============================================================
// トラック
// ============================================================

/// トラックID型
using TrackId = int;
/// 無効なトラックIDを表す定数
constexpr TrackId kInvalidTrackId = -1;

/**
 * @struct Track
 * @brief 複数クリップを時系列に並べるトラック
 *
 * 動画・音声クリップを格納するコンテナ。
 * ミュート・ソロ・ロック・zOrder等のトラックレベル属性を持つ。
 */
struct Track {
    TrackId id = kInvalidTrackId;   ///< トラック固有ID
    std::string name;               ///< トラック名
    std::vector<Clip> clips;        ///< このトラックに配置されたクリップ列

    bool mute = false;      ///< ミュート（音声・映像を無効化）
    bool solo = false;      ///< ソロ（このトラックのみ出力）
    bool locked = false;    ///< ロック（編集禁止）
    float volume = 1.0f;    ///< トラック音量スケール
    int zOrder = 0;         ///< 合成順（値が大きいほど前面に描画）

    /// このトラックが動画トラックかどうかを返す
    bool isVideo() const { return !clips.empty() && clips[0].source.videoStreamIndex >= 0; }
    /// このトラックが音声トラックかどうかを返す
    bool isAudio() const { return !clips.empty() && clips[0].source.audioStreamIndex >= 0; }
};

// ============================================================
// EditTimeline
// ============================================================

/**
 * @class EditTimeline
 * @brief マルチトラック編集タイムライン
 *
 * 複数トラック・複数クリップを管理する編集タイムライン。
 * クリップの追加・削除・移動・スプリット・トリム操作と、
 * キーフレームアニメーション・トランジションを提供する。
 * 内部操作はすべてスレッドセーフ（std::mutex使用）。
 */
class EditTimeline {
public:
    EditTimeline();
    ~EditTimeline();

    // コピー禁止（内部状態が複雑なため）
    EditTimeline(const EditTimeline&) = delete;
    EditTimeline& operator=(const EditTimeline&) = delete;

    // ============================================================
    // タイムライン設定
    // ============================================================

    /// タイムベースを設定する
    void setTimeBase(const TimeBase& tb);
    /// 現在のタイムベースを返す
    TimeBase getTimeBase() const;
    /// タイムラインの総尺をPTS単位で設定する
    void setDuration(int64_t durationPts);
    /// タイムラインの総尺をPTS単位で返す
    int64_t getDuration() const;

    // ============================================================
    // トラック操作
    // ============================================================

    /// トラックを追加してTrackIdを返す
    TrackId addTrack(const std::string& name = "");
    /// トラックを削除する（そのトラックのクリップも削除される）
    bool removeTrack(TrackId trackId);
    /// トラックへの可変ポインタを返す（存在しない場合はnullptr）
    Track* getTrack(TrackId trackId);
    /// トラックへのconst ポインタを返す（存在しない場合はnullptr）
    const Track* getTrack(TrackId trackId) const;
    /// 全トラックIDの一覧を返す
    std::vector<TrackId> getAllTrackIds() const;
    /// トラック数を返す
    int getTrackCount() const;

    /// トラックのミュートフラグを設定する
    void setTrackMute(TrackId trackId, bool mute);
    /// トラックのソロフラグを設定する
    void setTrackSolo(TrackId trackId, bool solo);
    /// トラック音量スケールを設定する
    void setTrackVolume(TrackId trackId, float volume);
    /// トラックのzOrderを設定する（合成順）
    void setTrackZOrder(TrackId trackId, int zOrder);

    // ============================================================
    // クリップ操作
    // ============================================================

    /**
     * @brief クリップをトラックに追加してClipIdを返す
     * @param trackId 追加先トラックID
     * @param clip 追加するクリップ（IDは自動採番される）
     * @return 採番されたClipId、失敗時はkInvalidClipId
     */
    ClipId addClip(TrackId trackId, const Clip& clip);

    /**
     * @brief クリップを削除する
     * @return 削除成功ならtrue
     */
    bool removeClip(ClipId clipId);

    /**
     * @brief クリップのタイムライン上の開始PTSを変更する
     * @param newTimelineStartPts 新しい開始PTS
     * @return 移動成功ならtrue
     */
    bool moveClip(ClipId clipId, int64_t newTimelineStartPts);

    /**
     * @brief クリップを指定PTSで2分割する
     * @param splitTimelinePts タイムライン上の分割位置PTS
     * @return 後半クリップのClipId、失敗時はkInvalidClipId
     */
    ClipId splitClip(ClipId clipId, int64_t splitTimelinePts);

    /**
     * @brief クリップのin点（ソース開始PTS）をトリムする
     * @param newSourceInPts 新しいソース内in点PTS
     */
    bool trimClipIn(ClipId clipId, int64_t newSourceInPts);

    /**
     * @brief クリップのout点（ソース終了PTS）をトリムする
     * @param newSourceOutPts 新しいソース内out点PTS
     */
    bool trimClipOut(ClipId clipId, int64_t newSourceOutPts);

    /// クリップへの可変ポインタを返す（存在しない場合はnullptr）
    Clip* getClip(ClipId clipId);
    /// クリップへのconst ポインタを返す（存在しない場合はnullptr）
    const Clip* getClip(ClipId clipId) const;

    /**
     * @brief 指定タイムラインPTSに存在するクリップIDリストを返す
     * @param timelinePts 検索するタイムラインPTS
     * @return そのPTSに存在するClipIdのvector
     */
    std::vector<ClipId> getClipsAtPts(int64_t timelinePts) const;

    // ============================================================
    // プロパティ・変形
    // ============================================================

    /// クリップの変形パラメータを設定する
    bool setClipTransform(ClipId clipId, const TransformParams& params);
    /// クリップの不透明度を設定する [0.0〜1.0]
    bool setClipOpacity(ClipId clipId, float opacity);
    /// クリップのブレンドモードを設定する
    bool setClipBlendMode(ClipId clipId, BlendMode mode);

    // ============================================================
    // キーフレームアニメーション
    // ============================================================

    /**
     * @brief キーフレームを追加する（同じPTSの既存点は上書き）
     */
    bool addKeyframe(ClipId clipId, ClipProperty property, const KeyframePoint& kf);

    /**
     * @brief 指定PTS位置のキーフレームを削除する
     */
    bool removeKeyframe(ClipId clipId, ClipProperty property, int64_t timePts);

    /**
     * @brief クリップの指定プロパティの全キーフレームを返す（PTS昇順）
     */
    std::vector<KeyframePoint> getKeyframes(ClipId clipId, ClipProperty property) const;

    /**
     * @brief 指定タイムPTSでプロパティ値を補間評価する
     * @param timePts タイムライン上のPTS
     * @return 補間された値
     */
    float evaluateProperty(ClipId clipId, ClipProperty property, int64_t timePts) const;

    // ============================================================
    // トランジション
    // ============================================================

    /// クリップの出力側トランジションを設定する
    bool setTransition(ClipId clipId, const Transition& transition);

    // ============================================================
    // タイムライン全体操作
    // ============================================================

    /// タイムラインを初期状態にリセットする
    void clear();

    /**
     * @brief 指定PTSに存在するアクティブクリップをzOrderでソートして返す
     * @param timelinePts 検索するタイムラインPTS
     * @return zOrder昇順（背面→前面）にソートされたClipポインタのvector
     */
    std::vector<const Clip*> getActiveClipsSorted(int64_t timelinePts) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
