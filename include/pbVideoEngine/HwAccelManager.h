/**
 * @file HwAccelManager.h
 * @brief HWアクセラレーション管理
 *
 * 責務:
 *  - プラットフォーム上の利用可能なHWアクセル列挙
 *  - HWデコーダ/エンコーダの初期化
 *  - HW失敗時のSWフォールバック判断
 *  - HWコンテキストの管理
 *
 * 優先順位:
 *  macOS: VideoToolbox
 *  Windows: D3D11VA (Media Foundation連携)
 */

#pragma once

#include "Types.h"
#include <vector>
#include <memory>
#include <string>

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
     * @brief アクティブなHWアクセル種別を返す
     */
    HwAccelType getActiveType() const;

    /**
     * @brief 指定コーデック・HWアクセルの組み合わせで
     *        HWデコーダ識別名を返す
     * @param codec 動画コーデック
     * @param hwType HWアクセル種別
     * @return デコーダ識別名（例: "videotoolbox", "d3d11va"）
     *         対応なし=空文字列
     */
    std::string getHwDecoderName(VideoCodec codec, HwAccelType hwType) const;

    /**
     * @brief 指定コーデック・HWアクセルの組み合わせで
     *        HWエンコーダ識別名を返す
     * @return エンコーダ識別名（例: "videotoolbox", "nvenc"）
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
