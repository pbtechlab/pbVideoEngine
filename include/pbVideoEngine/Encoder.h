/**
 * @file Encoder.h
 * @brief 動画・音声エンコーダ
 *
 * 責務:
 *  - エンコーダの初期化（OSネイティブ動画エンコーダ優先）
 *  - フレームのエンコード
 *  - HWエンコーダへのフレームアップロード
 *  - エンコード済みパケットのMuxerへの引き渡し
 *  - コーデック別パラメータ設定
 *    - H.264: Profile, Level（HWエンコーダ依存）
 *    - ProRes: Profile (Proxy/LT/Standard/HQ/4444)
 *    - AAC: bitrate, samplerate
 *    - HWエンコーダ固有オプション
 */

#pragma once

#include "Types.h"
#include "HwAccelManager.h"
#include <memory>
#include <vector>
#include <functional>

namespace pbve {

/// Muxer が AddStream / SetInputMediaType に必要なメディア種別
enum class EncodedMediaKind { Unknown = 0, Video, Audio };

/// エンコード済みパケット（Muxer渡し用）
struct EncodedPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    bool isKeyFrame = false;
    std::vector<uint8_t> data;
    std::shared_ptr<void> nativeSampleRef;  ///< CMSampleBufferRef / IMFSample など
    /// エンコーダが確定した出力メディアタイプ（Windows: IMFMediaType*）。
    /// Muxer が AddStream / SetInputMediaType にそのまま使うことで、
    /// フィールドからの再構築による MF_E_INVALIDMEDIATYPE を回避する。
    std::shared_ptr<void> nativeMediaType;

    // Muxer が AddStream / SetInputMediaType を実行するためのメタデータ
    // （最初の writePacket 時に Muxer 側でストリームを遅延初期化するために使用）
    EncodedMediaKind kind = EncodedMediaKind::Unknown;
    VideoCodec videoCodec = VideoCodec::None;  ///< kind==Video のとき
    AudioCodec audioCodec = AudioCodec::None;  ///< kind==Audio のとき
    int width = 0;                             ///< 動画: フレーム幅
    int height = 0;                            ///< 動画: フレーム高さ
    int sampleRate = 0;                        ///< 音声: サンプルレート
    int channels = 0;                          ///< 音声: チャンネル数
    int bitrate = 0;                           ///< 参考ビットレート [bps]
    std::vector<uint8_t> codecConfig;          ///< SPS/PPS (H.264/HEVC) / AAC ASC 等

    bool isValid() const { return streamIndex >= 0 && (!data.empty() || nativeSampleRef != nullptr); }
};

/**
 * @class VideoEncoder
 * @brief 動画エンコーダ（HW優先・SWフォールバック）
 */
class VideoEncoder {
public:
    VideoEncoder();
    ~VideoEncoder();

    VideoEncoder(const VideoEncoder&) = delete;
    VideoEncoder& operator=(const VideoEncoder&) = delete;

    /**
     * @brief エンコーダを初期化する
     * @param settings エンコード設定
     * @param hwAccelMgr HWアクセルマネージャ（nullptr=SW強制）
     * @return 成功=true
     */
    bool init(const VideoEncodeSettings& settings,
              HwAccelManager* hwAccelMgr);

    /**
     * @brief ビデオフレームをエンコードする
     * @param frame 入力VideoFrame（SWフレーム）
     * @return エンコード済みパケット（まだなければisValid()==false）
     */
    EncodedPacket encode(const VideoFrame& frame);

    /**
     * @brief ドレイン（残パケットをフラッシュ）
     */
    EncodedPacket drain();

    /**
     * @brief アクティブなHWアクセル種別
     */
    HwAccelType getActiveHwAccel() const;

    std::string getEncoderName() const;
    void close();
    PbveError getLastError() const;

    // ============================================================
    // 高度エンコード制御（タスク11）
    // ============================================================

    /**
     * @brief キーフレーム間隔を設定する
     * @param intervalFrames フレーム数（0=エンコーダ自動）
     */
    void setKeyframeInterval(int intervalFrames);

    /**
     * @brief 指定 PTS でキーフレームを強制挿入する
     * @param pts 強制キーフレームの PTS
     */
    void forceKeyframeAtPts(int64_t pts);

    /**
     * @brief Closed GOP モードを設定する
     * @param enabled true=Closed GOP（GOP間参照禁止）
     */
    void setClosedGop(bool enabled);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/**
 * @class AudioEncoder
 * @brief 音声エンコーダ
 */
class AudioEncoder {
public:
    AudioEncoder();
    ~AudioEncoder();

    AudioEncoder(const AudioEncoder&) = delete;
    AudioEncoder& operator=(const AudioEncoder&) = delete;

    /**
     * @brief エンコーダを初期化する
     */
    bool init(const AudioEncodeSettings& settings);

    /**
     * @brief オーディオフレームをエンコードする
     */
    EncodedPacket encode(const AudioFrame& frame);

    EncodedPacket drain();
    std::string getEncoderName() const;
    void close();
    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/**
 * @class Muxer
 * @brief エンコード済みパケットをコンテナに書き出す
 *
 * 責務:
 *  - 出力ファイルの作成（avformat_alloc_output_context2）
 *  - パケットのPTS/DTS調整・書き出し（av_interleaved_write_frame）
 *  - moov atomのfaststart処理（mov_flags +faststart）
 */
class Muxer {
public:
    Muxer();
    ~Muxer();

    Muxer(const Muxer&) = delete;
    Muxer& operator=(const Muxer&) = delete;

    /**
     * @brief 出力ファイルを開く
     */
    bool open(const std::string& outputPath, const std::string& formatName = "");

    /**
     * @brief ヘッダを書き込む（addStream後に呼ぶ）
     */
    bool writeHeader();

    /**
     * @brief エンコード済みパケットを書き込む
     */
    bool writePacket(const EncodedPacket& packet);

    /**
     * @brief トレーラを書き込んでファイルを閉じる
     */
    bool finalize();

    /**
     * @brief 外部音声バッファ使用時に音声入力スロットを事前登録する
     * writePacket より前（writeHeader の後）に呼ぶこと
     * macOS: AVAssetWriter の startWriting 前に audioInput を追加するために使用
     */
    void preallocateAudioTrack(int sampleRate, int channels, AudioCodec codec = AudioCodec::AAC, int bitrate = 128000);

    /**
     * @brief ビデオ入力の書き込み完了をマークする（外部音声書き込み前に呼ぶ）
     * macOS AVFoundation: ビデオInputをmarkAsFinishedしないと音声のreadyForMoreMediaDataが
     * falseのままブロックされるため、外部音声ループの前に必ず呼ぶこと
     */
    void markVideoAsFinished();

    void* getFormatContext() const;
    void close();
    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
