/**
 * @file MetalCompositor.h
 * @brief Metal GPU コンポジタ（macOS専用）
 *
 * VideoToolbox でデコードした CVPixelBuffer を Metal テクスチャとして
 * ゼロコピーで GPU に転送し、コンポジットを行う。
 *
 * 使用条件: macOS 10.14 以上、Metal 対応 GPU
 * 非対応環境では init() が false を返す → CompositorEngine が CpuFallback に切り替える
 */
#pragma once

#ifdef __APPLE__

#include "Types.h"
#include <memory>
#include <vector>
#include <functional>
#include <string>

namespace pbve {

/**
 * @class MetalCompositor
 * @brief Metal を使用した GPU コンポジタ
 *
 * 使用可能条件: macOS 10.14 以上、Metal 対応 GPU
 * 非対応環境では init() が false を返す → CpuFallback に自動切り替え
 */
class MetalCompositor {
public:
    MetalCompositor();
    ~MetalCompositor();

    /// コピー禁止
    MetalCompositor(const MetalCompositor&) = delete;
    MetalCompositor& operator=(const MetalCompositor&) = delete;

    /**
     * @brief Metal デバイス・パイプラインを初期化する
     * @return 成功=true, Metal 非対応=false（CpuFallback に切り替えること）
     */
    bool init();

    /**
     * @brief フレームを合成する
     *
     * layers を下から順に合成して output に書き込む。
     * layers[0] が最下層（背景）。
     *
     * @param layers   合成するフレームリスト（下から順）
     * @param output   出力先 VideoFrame（RGBA, フル解像度）
     * @param scale    プレビュースケール（0.25〜1.0）
     * @return 成功=true
     */
    bool composite(const std::vector<VideoFrame>& layers,
                   VideoFrame& output,
                   float scale = 1.0f);

    /**
     * @brief 利用可能か確認する
     */
    bool isAvailable() const;

    /**
     * @brief GPU デバイス名を返す
     */
    std::string getDeviceName() const;

private:
    /// PIMPL イディオム（Objective-C++ 型を隠蔽する）
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve

#endif // __APPLE__
