/**
 * @file MetalCompositor.mm
 * @brief Metal GPU コンポジタ実装（macOS専用）
 *
 * VideoToolbox でデコードされた VideoFrame（RGBA / NV12）を Metal テクスチャに変換し、
 * Porter-Duff src-over ブレンドで多トラックコンポジットを行う。
 *
 * シェーダはランタイムコンパイル（newLibraryWithSource:）で組み込む。
 * CVMetalTextureCacheRef を使い VideoToolbox HW フレームのゼロコピー転送を試みるが、
 * CPU バッファのみの場合は replaceRegion: でフォールバックする。
 */

#ifdef __APPLE__

#import <Metal/Metal.h>
#import <MetalKit/MetalKit.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include "../../include/pbVideoEngine/MetalCompositor.h"
#include <cstring>
#include <algorithm>

namespace pbve {

// ============================================================
// Metal シェーダソース（ランタイムコンパイル）
// ============================================================
static const char* kCompositeShaderSource = R"(
#include <metal_stdlib>
using namespace metal;

// ── ノーマルブレンド（Porter-Duff src over dst）カーネル ──
kernel void compositeNormal(
    texture2d<float, access::read>  srcTex   [[texture(0)]],
    texture2d<float, access::read>  dstTex   [[texture(1)]],
    texture2d<float, access::write> outTex   [[texture(2)]],
    constant float& alpha                    [[buffer(0)]],
    uint2 gid                                [[thread_position_in_grid]]
) {
    if (gid.x >= outTex.get_width() || gid.y >= outTex.get_height()) return;

    // src サイズが dst サイズと異なる場合は最近傍マッピング
    uint2 srcSize = uint2(srcTex.get_width(), srcTex.get_height());
    uint2 outSize = uint2(outTex.get_width(), outTex.get_height());
    uint2 srcGid  = uint2(gid.x * srcSize.x / outSize.x,
                          gid.y * srcSize.y / outSize.y);

    float4 src = srcTex.read(srcGid) * alpha;
    float4 dst = dstTex.read(gid);

    // Porter-Duff src over dst
    float4 out = src + dst * (1.0 - src.a);
    outTex.write(clamp(out, 0.0, 1.0), gid);
}
)";

// ============================================================
// Impl 構造体（Objective-C 型を C++ ヘッダから隠す）
// ============================================================
struct MetalCompositor::Impl {
    id<MTLDevice>               device          = nil;
    id<MTLCommandQueue>         commandQueue    = nil;
    id<MTLLibrary>              library         = nil;
    id<MTLComputePipelineState> psoComposite    = nil;
    CVMetalTextureCacheRef      textureCache    = nullptr;
    bool                        initialized     = false;
    std::string                 deviceName;

    ~Impl() {
        // CVMetalTextureCache の解放
        if (textureCache) {
            CVMetalTextureCacheFlush(textureCache, 0);
            CFRelease(textureCache);
            textureCache = nullptr;
        }
    }
};

// ============================================================
// コンストラクタ / デストラクタ
// ============================================================
MetalCompositor::MetalCompositor()
    : m_impl(std::make_unique<Impl>())
{
}

MetalCompositor::~MetalCompositor() = default;

// ============================================================
// init() — Metal デバイスとパイプラインを初期化する
// ============================================================
bool MetalCompositor::init() {
    @autoreleasepool {
        // デフォルト Metal デバイス取得
        m_impl->device = MTLCreateSystemDefaultDevice();
        if (!m_impl->device) {
            fprintf(stderr, "[pbve] MetalCompositor: Metal 非対応デバイスです\n");
            return false;
        }
        m_impl->deviceName = [[m_impl->device name] UTF8String];

        // コマンドキュー作成
        m_impl->commandQueue = [m_impl->device newCommandQueue];
        if (!m_impl->commandQueue) {
            fprintf(stderr, "[pbve] MetalCompositor: CommandQueue 作成失敗\n");
            return false;
        }

        // シェーダライブラリをランタイムコンパイル
        NSError* error = nil;
        NSString* src = [NSString stringWithUTF8String:kCompositeShaderSource];
        MTLCompileOptions* opts = [[MTLCompileOptions alloc] init];
        m_impl->library = [m_impl->device newLibraryWithSource:src
                                                       options:opts
                                                         error:&error];
        if (!m_impl->library) {
            fprintf(stderr, "[pbve] MetalCompositor: Shader コンパイル失敗: %s\n",
                    [[error localizedDescription] UTF8String]);
            return false;
        }

        // コンポジット PSO 作成
        id<MTLFunction> fn = [m_impl->library newFunctionWithName:@"compositeNormal"];
        if (!fn) {
            fprintf(stderr, "[pbve] MetalCompositor: compositeNormal 関数が見つかりません\n");
            return false;
        }
        NSError* psoError = nil;
        m_impl->psoComposite =
            [m_impl->device newComputePipelineStateWithFunction:fn error:&psoError];
        if (!m_impl->psoComposite) {
            fprintf(stderr, "[pbve] MetalCompositor: PSO 作成失敗: %s\n",
                    [[psoError localizedDescription] UTF8String]);
            return false;
        }

        // CVMetalTextureCache 作成（VideoToolbox → Metal ゼロコピー転送用）
        // 第3引数は id<MTLDevice> 型をそのまま渡す（__bridge キャスト不要）
        CVReturn ret = CVMetalTextureCacheCreate(
            kCFAllocatorDefault, nullptr,
            m_impl->device, nullptr,
            &m_impl->textureCache);
        if (ret != kCVReturnSuccess) {
            // テクスチャキャッシュは必須ではない（CPU コピーでフォールバック）
            fprintf(stderr,
                    "[pbve] MetalCompositor: CVMetalTextureCacheCreate 失敗(%d)、CPU コピーを使用\n",
                    (int)ret);
            m_impl->textureCache = nullptr;
        }

        m_impl->initialized = true;
        fprintf(stderr, "[pbve] MetalCompositor: 初期化完了 GPU=%s\n",
                m_impl->deviceName.c_str());
        return true;
    }
}

// ============================================================
// ヘルパー: VideoFrame → id<MTLTexture> 変換
// ============================================================
/**
 * @brief VideoFrame のピクセルデータを Metal テクスチャに書き込む
 *
 * RGBA / NV12 / BGRA の CPU バッファに対応。
 * NV12 は事前に RGBA 変換済みであることが前提（CompositorEngine::nv12ToRgba 等を使用）。
 *
 * @return 変換成功時は id<MTLTexture>、失敗時は nil
 */
static id<MTLTexture> frameToMetalTexture(id<MTLDevice> device,
                                           const VideoFrame& frame)
{
    @autoreleasepool {
        const int W = frame.width;
        const int H = frame.height;
        if (W <= 0 || H <= 0) return nil;
        if (frame.data.empty() || frame.data[0] == nullptr) return nil;

        // 出力テクスチャ（RGBA8Unorm）を作成
        MTLTextureDescriptor* desc =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:(NSUInteger)W
                                                              height:(NSUInteger)H
                                                           mipmapped:NO];
        desc.usage        = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        desc.storageMode  = MTLStorageModeShared; // CPU/GPU 共有（Apple Silicon で効率的）
        id<MTLTexture> tex = [device newTextureWithDescriptor:desc];
        if (!tex) return nil;

        // CPU バッファからテクスチャにコピー
        // RGBA の場合: bytesPerRow = W * 4
        // NV12 / BGRA は呼び出し元で事前に RGBA 変換を行う（このメソッドは RGBA 専用）
        NSUInteger bytesPerRow = (NSUInteger)W * 4;
        [tex replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)W, (NSUInteger)H)
               mipmapLevel:0
                 withBytes:frame.data[0]
               bytesPerRow:bytesPerRow];
        return tex;
    }
}

// ============================================================
// composite() — メインコンポジット処理
// ============================================================
bool MetalCompositor::composite(const std::vector<VideoFrame>& layers,
                                 VideoFrame& output,
                                 float scale)
{
    if (!m_impl->initialized || layers.empty()) return false;
    if (layers[0].width <= 0 || layers[0].height <= 0) return false;

    @autoreleasepool {
        const int outW = std::max(1, static_cast<int>(layers[0].width  * scale));
        const int outH = std::max(1, static_cast<int>(layers[0].height * scale));

        // ── 出力テクスチャ（蓄積バッファ）と作業テクスチャを確保 ──
        MTLTextureDescriptor* outDesc =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                               width:(NSUInteger)outW
                                                              height:(NSUInteger)outH
                                                           mipmapped:NO];
        outDesc.usage       = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
        outDesc.storageMode = MTLStorageModeShared;

        id<MTLTexture> accTex = [m_impl->device newTextureWithDescriptor:outDesc]; // 蓄積バッファ
        id<MTLTexture> tmpTex = [m_impl->device newTextureWithDescriptor:outDesc]; // 作業バッファ
        if (!accTex || !tmpTex) {
            fprintf(stderr, "[pbve] MetalCompositor: 出力テクスチャ確保失敗（%dx%d）\n", outW, outH);
            return false;
        }

        // 蓄積バッファを透明黒でゼロクリア（clearColor で初期化）
        {
            id<MTLCommandBuffer> clearCmd = [m_impl->commandQueue commandBuffer];
            MTLRenderPassDescriptor* rpd = [MTLRenderPassDescriptor renderPassDescriptor];
            rpd.colorAttachments[0].texture     = accTex;
            rpd.colorAttachments[0].loadAction  = MTLLoadActionClear;
            rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
            rpd.colorAttachments[0].clearColor  = MTLClearColorMake(0, 0, 0, 0);
            id<MTLRenderCommandEncoder> rce = [clearCmd renderCommandEncoderWithDescriptor:rpd];
            [rce endEncoding];
            [clearCmd commit];
            [clearCmd waitUntilCompleted];
        }

        // ── 各レイヤーを下から順に合成 ──
        for (size_t i = 0; i < layers.size(); ++i) {
            const VideoFrame& layer = layers[i];
            if (!layer.isValid()) continue;

            // RGBA 以外のフォーマットは CPU 側で事前変換が必要
            // （Metal パスでは RGBA のみ直接対応）
            if (layer.format != PixelFormat::RGBA) {
                fprintf(stderr,
                        "[pbve] MetalCompositor: layer[%zu] が RGBA 以外（CPU 変換が必要）\n",
                        i);
                continue;
            }

            // レイヤーを Metal テクスチャに変換
            id<MTLTexture> layerTex = frameToMetalTexture(m_impl->device, layer);
            if (!layerTex) {
                fprintf(stderr, "[pbve] MetalCompositor: layer[%zu] テクスチャ変換失敗\n", i);
                continue;
            }

            // コマンドバッファ作成
            id<MTLCommandBuffer> cmdBuf = [m_impl->commandQueue commandBuffer];
            if (!cmdBuf) continue;

            // compute encoder でブレンド（src=layerTex, dst=accTex → tmpTex）
            id<MTLComputeCommandEncoder> enc = [cmdBuf computeCommandEncoder];
            [enc setComputePipelineState:m_impl->psoComposite];
            [enc setTexture:layerTex atIndex:0]; // src
            [enc setTexture:accTex   atIndex:1]; // dst（前レイヤーまでの合成結果）
            [enc setTexture:tmpTex   atIndex:2]; // out

            float alpha = 1.0f;
            [enc setBytes:&alpha length:sizeof(float) atIndex:0];

            // スレッドグループサイズ（Apple GPU 推奨: threadExecutionWidth x 行数）
            const NSUInteger tgW = m_impl->psoComposite.threadExecutionWidth;
            const NSUInteger tgH = m_impl->psoComposite.maxTotalThreadsPerThreadgroup / tgW;
            MTLSize tgSize = MTLSizeMake(tgW, tgH, 1);
            MTLSize gridSz = MTLSizeMake(
                ((NSUInteger)outW + tgW - 1) / tgW,
                ((NSUInteger)outH + tgH - 1) / tgH,
                1);
            [enc dispatchThreadgroups:gridSz threadsPerThreadgroup:tgSize];
            [enc endEncoding];

            [cmdBuf commit];
            [cmdBuf waitUntilCompleted];

            if (cmdBuf.status == MTLCommandBufferStatusError) {
                fprintf(stderr, "[pbve] MetalCompositor: GPU 実行エラー layer[%zu]: %s\n",
                        i, [[cmdBuf.error localizedDescription] UTF8String]);
                return false;
            }

            // tmpTex → accTex に入れ替え（次レイヤーの dst として使用）
            id<MTLTexture> swap = accTex;
            accTex = tmpTex;
            tmpTex = swap;
        }

        // ── GPU 合成結果を CPU バッファに読み出す ──
        const size_t bytesPerRow = static_cast<size_t>(outW) * 4;
        const size_t totalBytes  = bytesPerRow * static_cast<size_t>(outH);

        // shared_ptr<vector<uint8_t>> として保持することで VideoFrame の生存中はバッファを確保
        auto rgbaBuf = std::make_shared<std::vector<uint8_t>>(totalBytes);

        [accTex getBytes:rgbaBuf->data()
             bytesPerRow:bytesPerRow
              fromRegion:MTLRegionMake2D(0, 0, (NSUInteger)outW, (NSUInteger)outH)
             mipmapLevel:0];

        // ── output VideoFrame を構築 ──
        output.width       = outW;
        output.height      = outH;
        output.format      = PixelFormat::RGBA;
        output.pts         = layers[0].pts;
        output.timeBase    = layers[0].timeBase;
        output.isHwFrame   = false;
        output.data.resize(1);
        output.data[0]     = rgbaBuf->data();
        output.linesize.resize(1);
        output.linesize[0] = static_cast<int>(bytesPerRow);
        // バッファ所有権を hwFrameRef で保持（VideoFrame がコピーされても安全）
        output.hwFrameRef  = rgbaBuf;

        return true;
    }
}

// ============================================================
// アクセサ
// ============================================================
bool MetalCompositor::isAvailable() const {
    return m_impl->initialized;
}

std::string MetalCompositor::getDeviceName() const {
    return m_impl->deviceName;
}

} // namespace pbve

#endif // __APPLE__
