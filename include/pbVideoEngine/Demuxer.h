/**
 * @file Demuxer.h
 * @brief コンテナのデマルチプレクサ
 *
 * 責務:
 *  - ファイルのオープン・クローズ
 *  - ストリーム情報の解析（StreamInfo構築）
 *  - 動画/音声パケットの読み出し
 *  - PTSベースのシーク
 *  - VFR素材の検出
 *  - 破損ファイルのエラーハンドリング
 */

#pragma once

#include "Types.h"
#include <memory>
#include <string>
#include <functional>

namespace pbve {

/// デマルチプレクスされた生パケット
struct RawPacket {
    int streamIndex = -1;
    int64_t pts = 0;
    int64_t dts = 0;
    int64_t duration = 0;
    TimeBase timeBase;
    bool isKeyFrame = false;
    std::vector<uint8_t> data;

    /// デコード済みピクセルバッファ（AVFoundation NV12 デコードモード時に使用）
    /// macOS では CVPixelBufferRef、Windows では未使用
    std::shared_ptr<void> pixelBufferRef;

    /// デコード済み音声情報（AVFoundation PCM デコードモード時に使用）
    /// 0 = 未デコード圧縮データ、>0 = data が Float32 平面 PCM（FLTP）でデコード済み
    int audioNumSamples = 0;
    int audioChannels = 0;
    int audioSampleRate = 0;

    bool isValid() const { return streamIndex >= 0 && (!data.empty() || pixelBufferRef != nullptr); }
};

/**
 * @class Demuxer
 * @brief コンテナファイルのデマルチプレクサ
 */
class Demuxer {
public:
    Demuxer();
    ~Demuxer();

    Demuxer(const Demuxer&) = delete;
    Demuxer& operator=(const Demuxer&) = delete;

    /**
     * @brief ファイルを開いてストリーム情報を解析する
     * @param path ファイルパス
     * @return 成功=true
     */
    bool open(const std::string& path);

    /**
     * @brief ファイルを閉じる
     */
    void close();

    /**
     * @brief ストリーム情報を取得する
     */
    StreamInfo getStreamInfo() const;

    /**
     * @brief 次のパケットを読み出す
     * @return パケット（EOS/エラー時はisValid()==false）
     */
    RawPacket readNextPacket();

    /**
     * @brief 指定PTSの最近接キーフレームにシークする
     * @param streamIndex 対象ストリームインデックス
     * @param pts シーク先PTS
     * @return 成功=true
     */
    bool seekToPts(int streamIndex, int64_t pts);

    /**
     * @brief デフォルト動画ストリームインデックスを取得
     */
    int getDefaultVideoStreamIndex() const;

    /**
     * @brief デフォルト音声ストリームインデックスを取得
     */
    int getDefaultAudioStreamIndex() const;

    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
