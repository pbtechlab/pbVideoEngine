/**
 * @file Decoder.h
 * @brief 動画・音声デコーダ
 *
 * 責務:
 *  - デコーダの初期化（OSネイティブ動画デコーダ優先）
 *  - パケットからフレームへのデコード
 *  - HWフレームのSWフレームへの転送
 *  - VideoFrame / AudioFrame への変換
 *  - シーク後のバッファフラッシュ
 *  - マルチスレッドデコード設定
 */

#pragma once

#include "Types.h"
#include "Demuxer.h"
#include "HwAccelManager.h"
#include <memory>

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
     * @param streamInfo 動画ストリーム情報
     * @param hwAccelMgr HWアクセルマネージャ（nullptr=SW強制）
     * @param priority HW優先順リスト（空=自動）
     * @return 成功=true
     */
    bool init(const VideoStreamInfo& streamInfo, HwAccelManager* hwAccelMgr,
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
     * @brief 使用中デコーダ名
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
    bool init(const AudioStreamInfo& streamInfo);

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
