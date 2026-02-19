/**
 * @file Decoder.h
 * @brief 動画・音声デコーダ
 *
 * 責務:
 *  - AVCodecContext の初期化（HW優先、SWフォールバック）
 *  - パケットからフレームへのデコード（avcodec_send_packet / avcodec_receive_frame）
 *  - HWフレームのSWフレームへの転送（av_hwframe_transfer_data）
 *  - VideoFrame / AudioFrame への変換
 *  - シーク後のバッファフラッシュ（avcodec_flush_buffers）
 *  - マルチスレッドデコード設定（AVCodecContext::thread_count）
 */

#pragma once

#include "Types.h"
#include "Demuxer.h"
#include "HwAccelManager.h"
#include <memory>

struct AVCodecContext;
struct AVStream;

namespace pbve {

/**
 * @class VideoDecoder
 * @brief 動画ストリームのデコーダ
 */
class VideoDecoder {
public:
    VideoDecoder();
    ~VideoDecoder();

    VideoDecoder(const VideoDecoder&) = delete;
    VideoDecoder& operator=(const VideoDecoder&) = delete;

    /**
     * @brief デコーダを初期化する
     * @param stream AVStream（DemuxerのAVFormatContextから取得）
     * @param hwAccelMgr HWアクセルマネージャ（nullptr=SW強制）
     * @param priority HW優先順リスト（空=自動）
     * @return 成功=true
     */
    bool init(AVStream* stream, HwAccelManager* hwAccelMgr,
              const std::vector<HwAccelType>& priority = {});

    /**
     * @brief デコーダをフラッシュする（シーク後に呼ぶ）
     */
    void flush();

    /**
     * @brief パケットを送信してフレームを受け取る
     * @param packet デマルチプレクスされたRawPacket
     * @return デコード済みVideoFrame（まだなければisValid()==false）
     */
    VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet);

    /**
     * @brief ドレイン処理（EOS後に残フレームを取り出す）
     */
    VideoFrame drain();

    /**
     * @brief アクティブなHWアクセル種別
     */
    HwAccelType getActiveHwAccel() const;

    /**
     * @brief 使用中デコーダ名（FFmpeg codec name）
     */
    std::string getDecoderName() const;

    void close();
    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/**
 * @class AudioDecoder
 * @brief 音声ストリームのデコーダ
 */
class AudioDecoder {
public:
    AudioDecoder();
    ~AudioDecoder();

    AudioDecoder(const AudioDecoder&) = delete;
    AudioDecoder& operator=(const AudioDecoder&) = delete;

    /**
     * @brief デコーダを初期化する
     */
    bool init(AVStream* stream);

    void flush();

    /**
     * @brief パケットを送信してオーディオフレームを受け取る
     */
    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet);

    AudioFrame drain();

    std::string getDecoderName() const;
    void close();
    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
