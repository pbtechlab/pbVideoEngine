/**
 * @file Encoder.h
 * @brief 動画・音声エンコーダ
 *
 * 責務:
 *  - AVCodecContext の初期化（HW優先、SWフォールバック）
 *  - フレームのエンコード（avcodec_send_frame / avcodec_receive_packet）
 *  - HWエンコーダへのフレームアップロード（av_hwframe_get_buffer等）
 *  - エンコード済みパケットのMuxerへの引き渡し
 *  - コーデック別パラメータ設定
 *    - H.264: CRF, Profile, Level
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

struct AVCodecContext;
struct AVStream;
struct AVFormatContext;

namespace pbve {

/// エンコード済みパケット（Muxer渡し用）
struct EncodedPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    bool isKeyFrame = false;
    std::vector<uint8_t> data;

    bool isValid() const { return streamIndex >= 0 && !data.empty(); }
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
     * @param outFormatCtx 出力AVFormatContext（ストリーム追加用）
     * @return 成功=true
     */
    bool init(const VideoEncodeSettings& settings,
              HwAccelManager* hwAccelMgr,
              AVFormatContext* outFormatCtx);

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
    bool init(const AudioEncodeSettings& settings,
              AVFormatContext* outFormatCtx);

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

    AVFormatContext* getFormatContext() const;
    void close();
    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
