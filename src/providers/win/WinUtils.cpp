/**
 * @file WinUtils.cpp
 * @brief Windows プラットフォーム固有ユーティリティ実装
 *
 * macOS の VideoToolboxProvider.cpp に対応する Windows 側の実装。
 * platformResizeRGBA はプラットフォームに依存しない純粋 C++ 実装。
 */

#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif

#include "pbVideoEngine/NativeCodecProvider.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace pbve {

// ============================================================
// platformResizeRGBA: バイリニア補間による RGBA 8bit リサイズ
// ============================================================

/// Windows 向けサムネイルリサイズ（RGBA 8bit、バイリニア補間）
/// srcData: RGBA 8bit、ストライドなし（srcW * 4 bytes/row）
/// 戻り値: RGBA 8bit リサイズ済みデータ（失敗時は空 vector）
std::vector<uint8_t> platformResizeRGBA(
    const uint8_t* srcData, int srcW, int srcH,
    int dstW, int dstH)
{
    if (!srcData || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) {
        return {};
    }

    std::vector<uint8_t> dstBuffer(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

    // スケールファクタを計算する
    const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);

    // バイリニア補間でリサイズする
    for (int dstY = 0; dstY < dstH; ++dstY) {
        for (int dstX = 0; dstX < dstW; ++dstX) {
            // 元画像における対応座標（中央揃え）
            const float srcXf = (static_cast<float>(dstX) + 0.5f) * scaleX - 0.5f;
            const float srcYf = (static_cast<float>(dstY) + 0.5f) * scaleY - 0.5f;

            // 整数部と小数部に分離する
            const int x0 = static_cast<int>(srcXf);
            const int y0 = static_cast<int>(srcYf);
            const int x1 = x0 + 1;
            const int y1 = y0 + 1;

            // 小数部（補間係数）
            const float fx = srcXf - static_cast<float>(x0);
            const float fy = srcYf - static_cast<float>(y0);

            // クランプして境界外アクセスを防止する
            const int x0c = (std::max)(0, (std::min)(srcW - 1, x0));
            const int y0c = (std::max)(0, (std::min)(srcH - 1, y0));
            const int x1c = (std::max)(0, (std::min)(srcW - 1, x1));
            const int y1c = (std::max)(0, (std::min)(srcH - 1, y1));

            // 4 近傍ピクセルのオフセットを計算する
            const size_t off00 = (static_cast<size_t>(y0c) * srcW + x0c) * 4;
            const size_t off10 = (static_cast<size_t>(y0c) * srcW + x1c) * 4;
            const size_t off01 = (static_cast<size_t>(y1c) * srcW + x0c) * 4;
            const size_t off11 = (static_cast<size_t>(y1c) * srcW + x1c) * 4;

            // RGBA 各チャンネルをバイリニア補間する
            const size_t dstOff = (static_cast<size_t>(dstY) * dstW + dstX) * 4;
            for (int ch = 0; ch < 4; ++ch) {
                const float v00 = static_cast<float>(srcData[off00 + ch]);
                const float v10 = static_cast<float>(srcData[off10 + ch]);
                const float v01 = static_cast<float>(srcData[off01 + ch]);
                const float v11 = static_cast<float>(srcData[off11 + ch]);

                // バイリニア補間: v = (1-fy)*((1-fx)*v00 + fx*v10) + fy*((1-fx)*v01 + fx*v11)
                const float top    = (1.0f - fx) * v00 + fx * v10;
                const float bottom = (1.0f - fx) * v01 + fx * v11;
                const float blended = (1.0f - fy) * top + fy * bottom;

                dstBuffer[dstOff + ch] = static_cast<uint8_t>(blended + 0.5f);
            }
        }
    }

    return dstBuffer;
}

} // namespace pbve
