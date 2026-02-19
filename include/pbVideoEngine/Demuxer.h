/**
 * @file Demuxer.h
 * @brief コンテナのデマルチプレクサ
 *
 * 責務:
 *  - ファイルのオープン・クローズ
 *  - AVFormatContextの管理
 *  - ストリーム情報の解析（StreamInfo構築）
 *  - 動画/音声パケットの読み出し（av_read_frame）
 *  - PTSベースのシーク（av_seek_frame / avformat_seek_file）
 *  - VFR素材の検出
 *  - 破損ファイルのエラーハンドリング
 */

#pragma once

#include "Types.h"
#include <memory>
#include <string>
#include <functional>

// FFmpegの型を前方宣言（実装ファイルでのみinclude）
struct AVFormatContext;
struct AVPacket;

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

    bool isValid() const { return streamIndex >= 0 && !data.empty(); }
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

    /**
     * @brief 内部AVFormatContextへのポインタを返す（Decoderが利用）
     */
    AVFormatContext* getFormatContext() const;

    PbveError getLastError() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
