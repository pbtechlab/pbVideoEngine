/**
 * @file HwAccelManager.h
 * @brief HWアクセラレーション管理
 *
 * 責務:
 *  - プラットフォーム上の利用可能なHWアクセル列挙
 *  - HWデコーダ/エンコーダの初期化
 *  - HW失敗時のSWフォールバック判断
 *  - HWコンテキスト（AVHWDeviceContext）の管理
 *
 * 優先順位:
 *  macOS: VideoToolbox → SW
 *  Windows: D3D11VA → QSV → NVENC → AMF → SW
 */

#pragma once

#include "Types.h"
#include <vector>
#include <memory>
#include <string>

struct AVCodecContext;
struct AVBufferRef;

namespace pbve {

/**
 * @class HwAccelManager
 * @brief プラットフォーム別HWアクセラレーション管理
 */
class HwAccelManager {
public:
    HwAccelManager();
    ~HwAccelManager();

    HwAccelManager(const HwAccelManager&) = delete;
    HwAccelManager& operator=(const HwAccelManager&) = delete;

    /**
     * @brief 利用可能なHWアクセル一覧を返す（優先順）
     */
    std::vector<HwAccelType> getAvailable() const;

    /**
     * @brief 指定HWアクセルが利用可能か確認する
     */
    bool isAvailable(HwAccelType type) const;

    /**
     * @brief HWデバイスコンテキストを初期化する
     * @param type HWアクセル種別
     * @return 成功=true
     */
    bool initHwDevice(HwAccelType type);

    /**
     * @brief AVHWDeviceContextへのポインタを返す（FFmpeg内部用）
     */
    AVBufferRef* getHwDeviceContext() const;

    /**
     * @brief アクティブなHWアクセル種別を返す
     */
    HwAccelType getActiveType() const;

    /**
     * @brief 指定コーデック・HWアクセルの組み合わせで
     *        HWデコーダ名を返す（FFmpeg codec name）
     * @param codec 動画コーデック
     * @param hwType HWアクセル種別
     * @return FFmpeg デコーダ名（例: "h264_videotoolbox"）
     *         対応なし=空文字列
     */
    std::string getHwDecoderName(VideoCodec codec, HwAccelType hwType) const;

    /**
     * @brief 指定コーデック・HWアクセルの組み合わせで
     *        HWエンコーダ名を返す
     * @return FFmpeg エンコーダ名（例: "h264_nvenc"）
     *         対応なし=空文字列
     */
    std::string getHwEncoderName(VideoCodec codec, HwAccelType hwType) const;

    /**
     * @brief HWコンテキストを解放する
     */
    void release();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
