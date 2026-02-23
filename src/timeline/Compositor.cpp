/**
 * @file Compositor.cpp
 * @brief CPU コンポジター実装
 *
 * CompositorEngine の完全な CPU 実装。
 * RGBA 8bit の合成バッファに対して以下を行う:
 *  - NV12 / P010LE / BGRA → RGBA 変換
 *  - 10bit フォーマット (P010LE) の完全サポート
 *  - アフィン変形（スケール・回転・移動・クロップ）バイリニア補間
 *  - 8種類のブレンドモード合成
 *  - 6種類のトランジション（Crossfade/Dissolve/Wipe系）
 */
#include "pbVideoEngine/Compositor.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <cassert>

// Metal GPU コンポジタ（macOS 専用）
#ifdef __APPLE__
#include "pbVideoEngine/MetalCompositor.h"
#endif

namespace pbve {

// ============================================================
// 内部ユーティリティ（無名名前空間で外部リンケージを隠す）
// ============================================================
namespace {

/// 値を [0, 255] にクランプして uint8_t に変換する
inline uint8_t clamp255(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/// float を [0.0, 1.0] にクランプする
inline float clampF(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/// 線形補間 lerp(a, b, t) : t=0→a, t=1→b
inline float lerp(float a, float b, float t) {
    return a + (b - a) * t;
}

/**
 * @brief NV12 の1ピクセルを RGBA に変換する（BT.601 規格）
 *
 * NV12 フォーマット:
 *  - 輝度プレーン (Y) : width × height バイト
 *  - 色差プレーン (UV): インターリーブ、width × (height/2) バイト
 *
 * BT.601 変換式:
 *  R = clamp(Y + 1.402*(V-128), 0, 255)
 *  G = clamp(Y - 0.344136*(U-128) - 0.714136*(V-128), 0, 255)
 *  B = clamp(Y + 1.772*(U-128), 0, 255)
 */
inline void nv12PixelToRgba(const uint8_t* yPlane, int yStride,
                              const uint8_t* uvPlane, int uvStride,
                              int px, int py,
                              uint8_t& outR, uint8_t& outG, uint8_t& outB)
{
    // Y 値取得
    int Y = static_cast<int>(yPlane[py * yStride + px]);
    // UV は 2x2 ブロック共有なので (px/2, py/2) のインターリーブ位置から取得
    int uvRow = (py / 2) * uvStride;
    int uvCol = (px / 2) * 2;
    int U = static_cast<int>(uvPlane[uvRow + uvCol]);
    int V = static_cast<int>(uvPlane[uvRow + uvCol + 1]);

    // BT.601 フルレンジ（0〜255）変換
    int Uy = U - 128;
    int Vy = V - 128;

    outR = clamp255(static_cast<int>(Y + 1.402f    * Vy));
    outG = clamp255(static_cast<int>(Y - 0.344136f * Uy - 0.714136f * Vy));
    outB = clamp255(static_cast<int>(Y + 1.772f    * Uy));
}

/**
 * @brief バイリニア補間でサンプリングする（RGBA バッファ専用）
 *
 * RGBA バッファから浮動小数座標 (u, v) のピクセル値を
 * バイリニア補間で取得する。範囲外はエッジクランプ。
 *
 * @param buf    RGBA バッファ（width × height × 4 byte）
 * @param width  バッファ幅
 * @param height バッファ高さ
 * @param u      サンプル X 座標（小数可）
 * @param v      サンプル Y 座標（小数可）
 * @param r/g/b/a 出力チャンネル（0〜255 相当の float）
 */
inline void bilinearSample(const uint8_t* buf, int width, int height,
                            float u, float v,
                            float& r, float& g, float& b, float& a)
{
    // エッジクランプ
    float x = std::max(0.0f, std::min(static_cast<float>(width  - 1), u));
    float y = std::max(0.0f, std::min(static_cast<float>(height - 1), v));

    int x0 = static_cast<int>(x);
    int y0 = static_cast<int>(y);
    int x1 = std::min(x0 + 1, width  - 1);
    int y1 = std::min(y0 + 1, height - 1);

    float fx = x - x0;  // 小数部（X 方向補間係数）
    float fy = y - y0;  // 小数部（Y 方向補間係数）

    // 4 近傍ピクセルのオフセット計算（RGBA = 4 byte/pixel）
    const uint8_t* p00 = buf + (y0 * width + x0) * 4;
    const uint8_t* p10 = buf + (y0 * width + x1) * 4;
    const uint8_t* p01 = buf + (y1 * width + x0) * 4;
    const uint8_t* p11 = buf + (y1 * width + x1) * 4;

    // バイリニア補間（チャンネルごと）
    r = lerp(lerp(p00[0], p10[0], fx), lerp(p01[0], p11[0], fx), fy);
    g = lerp(lerp(p00[1], p10[1], fx), lerp(p01[1], p11[1], fx), fy);
    b = lerp(lerp(p00[2], p10[2], fx), lerp(p01[2], p11[2], fx), fy);
    a = lerp(lerp(p00[3], p10[3], fx), lerp(p01[3], p11[3], fx), fy);
}

/**
 * @brief ブレンドモードを適用して dst ピクセルを更新する
 *
 * アルファ合成式:
 *   ブレンド後の値 B を求め、
 *   最終 dst = B * effAlpha + dst * (1 - effAlpha) で不透明度を適用する
 *
 * @param dstR/G/B/A  合成先ピクセル（0〜255）、結果も同変数に書き戻す
 * @param srcR/G/B    合成元（ソース）ピクセル（0〜255）
 * @param srcA        ソースのアルファ（0〜255）
 * @param alpha       不透明度（0.0〜1.0）
 * @param mode        ブレンドモード
 */
inline void applyBlend(uint8_t& dstR, uint8_t& dstG, uint8_t& dstB, uint8_t& dstA,
                       uint8_t srcR, uint8_t srcG, uint8_t srcB, uint8_t srcA,
                       float alpha, BlendMode mode)
{
    // ソースのアルファと不透明度を合算した実効アルファ（0.0〜1.0）
    float effAlpha = alpha * (srcA / 255.0f);

    // 整数演算のためにローカルコピーを作成
    int dR = dstR, dG = dstG, dB = dstB, dA = dstA;
    int sR = srcR, sG = srcG, sB = srcB;

    int bR, bG, bB;  // ブレンド後の値（整数計算用）

    switch (mode) {
    case BlendMode::Normal:
        // Normal: 単純アルファ合成（ブレンド値 = src）
        bR = sR; bG = sG; bB = sB;
        break;

    case BlendMode::Add:
        // Add: 加算合成（クランプ）
        // dst = clamp(dst + src * alpha, 0, 255)
        dstR = clamp255(dR + static_cast<int>(sR * effAlpha));
        dstG = clamp255(dG + static_cast<int>(sG * effAlpha));
        dstB = clamp255(dB + static_cast<int>(sB * effAlpha));
        dstA = std::max(dstA, srcA);
        return;  // 加算の式が確定なので早期リターン

    case BlendMode::Multiply:
        // Multiply: 乗算合成
        // B = dst * src / 255
        bR = (dR * sR) / 255;
        bG = (dG * sG) / 255;
        bB = (dB * sB) / 255;
        break;

    case BlendMode::Screen:
        // Screen: スクリーン合成
        // B = 255 - (255-dst)*(255-src)/255
        bR = 255 - ((255 - dR) * (255 - sR)) / 255;
        bG = 255 - ((255 - dG) * (255 - sG)) / 255;
        bB = 255 - ((255 - dB) * (255 - sB)) / 255;
        break;

    case BlendMode::Overlay:
        // Overlay: オーバーレイ合成
        // dst < 128 → 2*dst*src/255
        // dst >= 128 → 255 - 2*(255-dst)*(255-src)/255
        bR = (dR < 128) ? (2 * dR * sR / 255) : (255 - 2 * (255 - dR) * (255 - sR) / 255);
        bG = (dG < 128) ? (2 * dG * sG / 255) : (255 - 2 * (255 - dG) * (255 - sG) / 255);
        bB = (dB < 128) ? (2 * dB * sB / 255) : (255 - 2 * (255 - dB) * (255 - sB) / 255);
        break;

    case BlendMode::Darken:
        // Darken: 暗い方を採用（アルファブレンド）
        bR = std::min(dR, sR);
        bG = std::min(dG, sG);
        bB = std::min(dB, sB);
        break;

    case BlendMode::Lighten:
        // Lighten: 明るい方を採用（アルファブレンド）
        bR = std::max(dR, sR);
        bG = std::max(dG, sG);
        bB = std::max(dB, sB);
        break;

    case BlendMode::Difference:
        // Difference: 差の絶対値（アルファブレンド）
        bR = std::abs(dR - sR);
        bG = std::abs(dG - sG);
        bB = std::abs(dB - sB);
        break;

    default:
        // 未知のモードは Normal として扱う
        bR = sR; bG = sG; bB = sB;
        break;
    }

    // 実効アルファで dst とブレンド結果を線形合成
    // dst_final = blend * effAlpha + dst * (1 - effAlpha)
    float invAlpha = 1.0f - effAlpha;
    dstR = clamp255(static_cast<int>(bR * effAlpha + dR * invAlpha));
    dstG = clamp255(static_cast<int>(bG * effAlpha + dG * invAlpha));
    dstB = clamp255(static_cast<int>(bB * effAlpha + dB * invAlpha));
    // アルファチャンネルは「より不透明な方向」に更新（Porter-Duff over）
    dstA = clamp255(static_cast<int>(dA + srcA * effAlpha * (1.0f - dA / 255.0f)));
}

} // namespace（無名）

// ============================================================
// CompositorEngine::Impl — 内部実装クラス
// ============================================================

struct CompositorEngine::Impl {
    int outputWidth  = 0;  ///< 出力幅 [px]
    int outputHeight = 0;  ///< 出力高さ [px]

    /// 合成バッファ（RGBA 8bit、outputWidth × outputHeight × 4 byte）
    std::vector<uint8_t> buffer;

    /// 現在アクティブなコンポジタ Tier
    CompositorTier activeTier{CompositorTier::CpuFallback};

#ifdef __APPLE__
    /// Metal GPU コンポジタ（初期化されていない場合は nullptr）
    std::unique_ptr<MetalCompositor> metalCompositor;
#endif

    /**
     * @brief バッファを確保・初期化する
     */
    void allocate(int w, int h) {
        outputWidth  = w;
        outputHeight = h;
        buffer.assign(static_cast<size_t>(w) * h * 4, 0);
    }

    /**
     * @brief バッファが有効かどうかを返す
     */
    bool isReady() const {
        return outputWidth > 0 && outputHeight > 0 && !buffer.empty();
    }

    /**
     * @brief RGBA ソースフレームを変形・ブレンドしてバッファに描画する
     *
     * 変形の手順:
     *  1. クロップ後の有効領域を計算する
     *  2. 出力ピクセルごとに逆変換（回転・スケール・オフセット）で
     *     ソース座標を求め、バイリニアサンプリングする
     *  3. サンプル結果にブレンドモードを適用して dst バッファに書き込む
     */
    void blitRgba(const VideoFrame& src, const TransformParams& params,
                  float opacity, BlendMode mode)
    {
        if (!isReady()) return;
        if (!src.isValid() || src.data.empty() || !src.data[0]) return;

        // ---- クロップ後の有効領域を求める ----
        int cropLeft   = params.cropLeft;
        int cropRight  = params.cropRight;
        int cropTop    = params.cropTop;
        int cropBottom = params.cropBottom;

        int srcValidW = src.width  - cropLeft - cropRight;
        int srcValidH = src.height - cropTop  - cropBottom;
        if (srcValidW <= 0 || srcValidH <= 0) return;

        const uint8_t* srcBuf = src.data[0];

        // ---- 変形パラメータの分解 ----
        float scaleX = (params.scaleX != 0.0f) ? params.scaleX : 1.0f;
        float scaleY = (params.scaleY != 0.0f) ? params.scaleY : 1.0f;
        float rotRad = params.rotation * (3.14159265358979323846f / 180.0f);
        float cosR   = std::cos(rotRad);
        float sinR   = std::sin(rotRad);

        // アンカー位置（クロップ後の有効領域基準）
        float anchorX = params.anchorX * srcValidW;
        float anchorY = params.anchorY * srcValidH;

        // 出力上のアンカー中心位置（x/y オフセット込み）
        float centerX = params.x + params.anchorX * outputWidth;
        float centerY = params.y + params.anchorY * outputHeight;

        // ---- 出力ピクセルごとにループ（逆変換でサンプリング） ----
        for (int dy = 0; dy < outputHeight; ++dy) {
            for (int dx = 0; dx < outputWidth; ++dx) {
                // 出力座標をアンカー中心からの相対座標に変換
                float ox = dx - centerX;
                float oy = dy - centerY;

                // 逆回転（output → src 座標系）
                float rx =  cosR * ox + sinR * oy;
                float ry = -sinR * ox + cosR * oy;

                // 逆スケール
                float sx = rx / scaleX + anchorX;
                float sy = ry / scaleY + anchorY;

                // クロップオフセットを加算してソースピクセル座標に変換
                float srcX = sx + cropLeft;
                float srcY = sy + cropTop;

                // クロップ後の有効範囲外はスキップ
                if (srcX < cropLeft || srcX >= src.width  - cropRight ||
                    srcY < cropTop  || srcY >= src.height - cropBottom)
                {
                    continue;
                }

                // バイリニア補間でソースピクセルをサンプリング
                float fr, fg, fb, fa;
                bilinearSample(srcBuf, src.width, src.height, srcX, srcY, fr, fg, fb, fa);

                // 出力バッファのアドレスを計算
                uint8_t* dstPix = buffer.data() + (dy * outputWidth + dx) * 4;

                // ブレンドモードを適用して書き込む
                applyBlend(dstPix[0], dstPix[1], dstPix[2], dstPix[3],
                           static_cast<uint8_t>(fr),
                           static_cast<uint8_t>(fg),
                           static_cast<uint8_t>(fb),
                           static_cast<uint8_t>(fa),
                           opacity, mode);
            }
        }
    }
};

// ============================================================
// CompositorEngine — パブリック API 実装
// ============================================================

CompositorEngine::CompositorEngine()
    : m_impl(std::make_unique<Impl>())
{
}

CompositorEngine::~CompositorEngine() = default;

void CompositorEngine::setOutputSize(int width, int height) {
    if (width <= 0 || height <= 0) return;
    m_impl->allocate(width, height);
}

void CompositorEngine::clear() {
    if (!m_impl->isReady()) return;
    // バッファ全体を 0（透明黒）で塗りつぶす
    std::fill(m_impl->buffer.begin(), m_impl->buffer.end(), static_cast<uint8_t>(0));
}

void CompositorEngine::composite(const VideoFrame& frame,
                                  const TransformParams& params,
                                  float opacity, BlendMode blendMode)
{
    if (!m_impl->isReady()) return;
    if (!frame.isValid()) return;

    // ── GPU コンポジタが有効な場合は Metal を使用（単フレームは GPU で合成後 CPU に戻す）──
    // ※ composite() は1フレームずつ呼ばれる設計のため、GPU パスは getResult() 相当の
    //   フル合成 API の MetalCompositor::composite(layers) とは異なる呼び出し方になる。
    // ※ 単フレーム合成は GPU オーバーヘッドが大きいため、CPU パスのままとし、
    //   複数レイヤー合成（batch composite）は CompositorEngine::batchComposite() で GPU を使う。
    // → ここでは CPU パスに統一し、GPU は batchComposite() 専用とする。

    // ピクセルフォーマットに応じて RGBA に変換してから合成
    VideoFrame rgbaFrame;
    switch (frame.format) {
    case PixelFormat::RGBA:
        // 変換不要（そのまま使用）
        rgbaFrame = frame;
        break;
    case PixelFormat::NV12:
        // BT.601 YCbCr → RGBA 変換（8bit Semi-planar）
        rgbaFrame = nv12ToRgba(frame);
        break;
    case PixelFormat::BGRA:
        // R/B チャンネル入れ替え
        rgbaFrame = bgraToRgba(frame);
        break;
    case PixelFormat::P010LE:
        // 10bit YUV Semi-planar → RGBA 変換（BT.709）
        // P010 は P010LE の別名なので case P010: は重複になるため記載不要
        rgbaFrame = p010LeToRgba(frame);
        break;
    default:
        // 未対応フォーマットはスキップ
        return;
    }

    if (!rgbaFrame.isValid()) return;
    m_impl->blitRgba(rgbaFrame, params, clampF(opacity), blendMode);
}

void CompositorEngine::applyTransition(const VideoFrame& frameA,
                                        const VideoFrame& frameB,
                                        float progress,
                                        TransitionType type)
{
    if (!m_impl->isReady()) return;

    progress = clampF(progress);

    // 両フレームを RGBA に変換するローカルラムダ（10bitフォーマット対応）
    auto toRgba = [](const VideoFrame& f) -> VideoFrame {
        if (!f.isValid()) return {};
        switch (f.format) {
        case PixelFormat::RGBA: return f;
        case PixelFormat::NV12: return CompositorEngine::nv12ToRgba(f);
        case PixelFormat::BGRA: return CompositorEngine::bgraToRgba(f);
        case PixelFormat::P010LE:
            // 10bit Semi-planar → RGBA 変換（BT.709）
            // P010 == P010LE なので重複ケース不要
            return CompositorEngine::p010LeToRgba(f);
        default: return {};
        }
    };

    VideoFrame rgbaA = toRgba(frameA);
    VideoFrame rgbaB = toRgba(frameB);

    bool hasA = rgbaA.isValid() && !rgbaA.data.empty() && rgbaA.data[0];
    bool hasB = rgbaB.isValid() && !rgbaB.data.empty() && rgbaB.data[0];

    int outW = m_impl->outputWidth;
    int outH = m_impl->outputHeight;

    // トランジションタイプ別の処理
    for (int dy = 0; dy < outH; ++dy) {
        for (int dx = 0; dx < outW; ++dx) {
            uint8_t* dstPix = m_impl->buffer.data() + (dy * outW + dx) * 4;

            // ソース A / B のサンプル
            float arR = 0, arG = 0, arB = 0, arA = 0;
            float brR = 0, brG = 0, brB = 0, brA = 0;

            // A フレームをバイリニアサンプリング（出力サイズに合わせてスケーリング）
            if (hasA) {
                float su = static_cast<float>(dx) / outW * (rgbaA.width  - 1);
                float sv = static_cast<float>(dy) / outH * (rgbaA.height - 1);
                bilinearSample(rgbaA.data[0], rgbaA.width, rgbaA.height,
                               su, sv, arR, arG, arB, arA);
            }
            // B フレームをバイリニアサンプリング
            if (hasB) {
                float su = static_cast<float>(dx) / outW * (rgbaB.width  - 1);
                float sv = static_cast<float>(dy) / outH * (rgbaB.height - 1);
                bilinearSample(rgbaB.data[0], rgbaB.width, rgbaB.height,
                               su, sv, brR, brG, brB, brA);
            }

            float outR, outG, outB, outA;

            switch (type) {

            case TransitionType::Crossfade:
                // クロスフェード: A*(1-p) + B*p のアルファブレンド
                outR = lerp(arR, brR, progress);
                outG = lerp(arG, brG, progress);
                outB = lerp(arB, brB, progress);
                outA = lerp(arA, brA, progress);
                break;

            case TransitionType::Dissolve: {
                // ディゾルブ: A の輝度値をしきい値マスクとして使用
                // 輝度が (1-p) 未満のピクセルは A、それ以上は B に切り替わる
                float lum = (arR * 0.299f + arG * 0.587f + arB * 0.114f) / 255.0f;
                float threshold = 1.0f - progress;
                if (lum < threshold) {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                } else {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                }
                break;
            }

            case TransitionType::WipeLeft:
                // WipeLeft: x < width*p → B、それ以外 → A
                if (dx < static_cast<int>(outW * progress)) {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                } else {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                }
                break;

            case TransitionType::WipeRight:
                // WipeRight: x > width*(1-p) → B、それ以外 → A
                if (dx > static_cast<int>(outW * (1.0f - progress))) {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                } else {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                }
                break;

            case TransitionType::WipeUp:
                // WipeUp: y < height*p → B、それ以外 → A
                if (dy < static_cast<int>(outH * progress)) {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                } else {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                }
                break;

            case TransitionType::WipeDown:
                // WipeDown: y > height*(1-p) → B、それ以外 → A
                if (dy > static_cast<int>(outH * (1.0f - progress))) {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                } else {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                }
                break;

            case TransitionType::None:
            default:
                // トランジションなし: progress < 0.5 → A、それ以降 → B
                if (progress < 0.5f) {
                    outR = arR; outG = arG; outB = arB; outA = arA;
                } else {
                    outR = brR; outG = brG; outB = brB; outA = brA;
                }
                break;
            }

            // 計算結果を出力バッファに書き込む
            dstPix[0] = clamp255(static_cast<int>(outR));
            dstPix[1] = clamp255(static_cast<int>(outG));
            dstPix[2] = clamp255(static_cast<int>(outB));
            dstPix[3] = clamp255(static_cast<int>(outA));
        }
    }
}

VideoFrame CompositorEngine::getResult() const {
    if (!m_impl->isReady()) return {};

    int w = m_impl->outputWidth;
    int h = m_impl->outputHeight;
    size_t size = static_cast<size_t>(w) * h * 4;

    // 内部バッファのコピーを shared_ptr<vector> に格納する
    // hwFrameRef で所有権を保持し、data[0] はそのバッファへの生ポインタとする
    auto bufCopy = std::make_shared<std::vector<uint8_t>>(
        m_impl->buffer.begin(), m_impl->buffer.begin() + static_cast<std::ptrdiff_t>(size)
    );

    VideoFrame result;
    result.width     = w;
    result.height    = h;
    result.format    = PixelFormat::RGBA;
    result.pts       = 0;
    result.isHwFrame = false;
    result.data.push_back(bufCopy->data());
    result.linesize.push_back(w * 4);
    // shared_ptr を hwFrameRef に格納してバッファの所有権を保持する
    result.hwFrameRef = bufCopy;

    return result;
}

// ============================================================
// GPU コンポジタ制御
// ============================================================

bool CompositorEngine::enableGpuCompositor() {
#ifdef __APPLE__
    // Metal GPU コンポジタをインスタンス化して初期化する
    if (!m_impl->metalCompositor) {
        m_impl->metalCompositor = std::make_unique<MetalCompositor>();
    }
    if (m_impl->metalCompositor->init()) {
        m_impl->activeTier = CompositorTier::GpuMetal;
        fprintf(stderr, "[pbve] Compositor: Metal GPU 有効 (%s)\n",
                m_impl->metalCompositor->getDeviceName().c_str());
        return true;
    }
    fprintf(stderr, "[pbve] Compositor: Metal 初期化失敗 → CPU フォールバックのまま\n");
    m_impl->metalCompositor.reset();
#endif
    return false;
}

CompositorTier CompositorEngine::getActiveTier() const {
    return m_impl->activeTier;
}

// ============================================================
// 静的ユーティリティ実装
// ============================================================

VideoFrame CompositorEngine::nv12ToRgba(const VideoFrame& nv12) {
    if (!nv12.isValid()) return {};
    if (nv12.data.size() < 2 || !nv12.data[0] || !nv12.data[1]) return {};

    int w = nv12.width;
    int h = nv12.height;

    // Y プレーン / UV プレーンのストライド（linesize が設定されていれば使用）
    int yStride  = (nv12.linesize.size() > 0 && nv12.linesize[0] > 0) ? nv12.linesize[0] : w;
    int uvStride = (nv12.linesize.size() > 1 && nv12.linesize[1] > 0) ? nv12.linesize[1] : w;

    const uint8_t* yPlane  = nv12.data[0];
    const uint8_t* uvPlane = nv12.data[1];

    // RGBA バッファを確保
    auto rgbaBuf = std::make_shared<std::vector<uint8_t>>(
        static_cast<size_t>(w) * h * 4
    );
    uint8_t* dst = rgbaBuf->data();

    // 全ピクセルを BT.601 変換
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            uint8_t r, g, b;
            nv12PixelToRgba(yPlane, yStride, uvPlane, uvStride, px, py, r, g, b);
            uint8_t* p = dst + (py * w + px) * 4;
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = 255;  // アルファは完全不透明
        }
    }

    VideoFrame result;
    result.width     = w;
    result.height    = h;
    result.format    = PixelFormat::RGBA;
    result.pts       = nv12.pts;
    result.timeBase  = nv12.timeBase;
    result.isHwFrame = false;
    result.data.push_back(rgbaBuf->data());
    result.linesize.push_back(w * 4);
    result.hwFrameRef = rgbaBuf;  // バッファ所有権を保持

    return result;
}

VideoFrame CompositorEngine::bgraToRgba(const VideoFrame& bgra) {
    if (!bgra.isValid()) return {};
    if (bgra.data.empty() || !bgra.data[0]) return {};

    int w = bgra.width;
    int h = bgra.height;

    // RGBA バッファを確保
    auto rgbaBuf = std::make_shared<std::vector<uint8_t>>(
        static_cast<size_t>(w) * h * 4
    );

    const uint8_t* src = bgra.data[0];
    uint8_t*       dst = rgbaBuf->data();

    // R と B チャンネルを入れ替える（G, A はそのままコピー）
    size_t pixelCount = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t* s = src + i * 4;
        uint8_t*       d = dst + i * 4;
        d[0] = s[2];  // R ← B
        d[1] = s[1];  // G ← G（そのまま）
        d[2] = s[0];  // B ← R
        d[3] = s[3];  // A ← A（そのまま）
    }

    VideoFrame result;
    result.width     = w;
    result.height    = h;
    result.format    = PixelFormat::RGBA;
    result.pts       = bgra.pts;
    result.timeBase  = bgra.timeBase;
    result.isHwFrame = false;
    result.data.push_back(rgbaBuf->data());
    result.linesize.push_back(w * 4);
    result.hwFrameRef = rgbaBuf;  // バッファ所有権を保持

    return result;
}

// ============================================================
// p010LeToRgba: 10bit Semi-planar → RGBA 変換
// ============================================================

VideoFrame CompositorEngine::p010LeToRgba(const VideoFrame& p010) {
    // 入力チェック: Y + UV の2プレーン必須
    if (!p010.isValid()) return {};
    if (p010.data.size() < 2 || !p010.data[0] || !p010.data[1]) return {};

    const int w = p010.width;
    const int h = p010.height;

    // P010LE のストライド取得
    // Y プレーン: uint16_t × w (stride はバイト単位のため 2 で割る)
    // UV プレーン: uint16_t インターリーブ [U, V, U, V, ...]
    const int yStride  = (p010.linesize.size() > 0 && p010.linesize[0] > 0)
                         ? p010.linesize[0] / 2   // バイトストライド → 要素数
                         : w;
    const int uvStride = (p010.linesize.size() > 1 && p010.linesize[1] > 0)
                         ? p010.linesize[1] / 2   // バイトストライド → 要素数
                         : w;

    // uint16_t としてプレーンにアクセスする
    // P010LE: 上位10bitが有効、下位6bitは 0（Little Endian）
    const uint16_t* yPlane  = reinterpret_cast<const uint16_t*>(p010.data[0]);
    const uint16_t* uvPlane = reinterpret_cast<const uint16_t*>(p010.data[1]);

    // RGBA 出力バッファを確保
    auto rgbaBuf = std::make_shared<std::vector<uint8_t>>(
        static_cast<size_t>(w) * h * 4
    );
    uint8_t* dst = rgbaBuf->data();

    // P010LE → RGBA 変換（BT.709 Limited Range）
    // BT.709 Limited Range 変換係数:
    //   Y  : [16, 235] を [0, 255] にスケール後に使用
    //   Cb : [16, 240] を [-128, 127] にスケール
    //   Cr : [16, 240] を [-128, 127] にスケール
    // P010LE は 10bit なので [16*4, 235*4] ≒ [64, 940]、Cb/Cr は [64, 960]
    // 整数演算で高速化: 256倍精度
    for (int py = 0; py < h; ++py) {
        for (int px = 0; px < w; ++px) {
            // Y 値: 上位10bit（>> 6 で 10bit値に変換）
            // BT.709 Limited Range: y_val = Y10bit - 64 (16 << 2)
            const int Y10  = static_cast<int>(yPlane[py * yStride + px] >> 6);
            const int y_val = Y10 - 64;   // Limited Range オフセット除去

            // UV インターリーブ位置: 2x2 ブロック共有
            const int uvRow = (py / 2) * uvStride;
            const int uvCol = (px / 2) * 2;  // [U, V] インターリーブ

            // UV 値: 上位10bit（>> 6 で 10bit値に変換）
            // BT.709 Limited Range: cb_val = Cb10bit - 512 (128 << 2)
            const int Cb10 = static_cast<int>(uvPlane[uvRow + uvCol]     >> 6);
            const int Cr10 = static_cast<int>(uvPlane[uvRow + uvCol + 1] >> 6);
            const int cb_val = Cb10 - 512;  // Limited Range 中心点除去（128 << 2）
            const int cr_val = Cr10 - 512;

            // BT.709 YCbCr → RGB 変換（256倍精度整数演算）
            // 係数: ITU-R BT.709
            //   R = 1.164*(Y-16) + 1.793*(Cr-128)
            //   G = 1.164*(Y-16) - 0.213*(Cb-128) - 0.533*(Cr-128)
            //   B = 1.164*(Y-16) + 2.112*(Cb-128)
            // 10bit スケールに合わせて係数を調整（入力は既に10bit→8bit相当のスケール後）
            // y_val は [0,940-64] = [0,876], cb_val/cr_val は [-448, 448]
            // 8bit 出力に正規化: 最終的に >> 2 してスケール合わせ
            const int r_raw = 1192 * y_val              + 1836 * cr_val;
            const int g_raw = 1192 * y_val -  218 * cb_val -  546 * cr_val;
            const int b_raw = 1192 * y_val + 2166 * cb_val;

            // 右シフトで 8bit 値に変換（10bit 入力なので >>2 追加 = 合計 >>12）
            // 実際は係数×1024スケール: 1192=1.164*1024, 1836=1.793*1024 等
            const int r = std::min(255, std::max(0, (r_raw + 512) >> 10));
            const int g = std::min(255, std::max(0, (g_raw + 512) >> 10));
            const int b = std::min(255, std::max(0, (b_raw + 512) >> 10));

            // RGBA に書き込む（アルファは完全不透明）
            uint8_t* p = dst + (py * w + px) * 4;
            p[0] = static_cast<uint8_t>(r);
            p[1] = static_cast<uint8_t>(g);
            p[2] = static_cast<uint8_t>(b);
            p[3] = 255;
        }
    }

    // 結果 VideoFrame を構築して返す
    VideoFrame result;
    result.width     = w;
    result.height    = h;
    result.format    = PixelFormat::RGBA;
    result.pts       = p010.pts;
    result.timeBase  = p010.timeBase;
    result.isHwFrame = false;
    result.data.push_back(rgbaBuf->data());
    result.linesize.push_back(w * 4);
    result.hwFrameRef = rgbaBuf;  // バッファ所有権を保持

    return result;
}

} // namespace pbve
