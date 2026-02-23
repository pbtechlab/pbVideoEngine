/**
 * @file Compositor.h
 * @brief コンポジターエンジン（CPU ベース + Metal GPU 統合）
 *
 * マルチトラックタイムラインのフレーム合成を担当するエンジン。
 * デフォルトは CPU ベース（CpuFallback）で動作し、
 * enableGpuCompositor() を呼ぶことで Metal GPU コンポジタに切り替えられる。
 *
 * GPU コンポジタが利用不可、または合成失敗の場合は CPU に自動フォールバックする。
 */
#pragma once
#include "Types.h"
#include "Timeline.h"
#include <vector>
#include <memory>

// Metal GPU コンポジタ（macOS 専用）
#ifdef __APPLE__
#include "MetalCompositor.h"
#endif

namespace pbve {

/**
 * @class CompositorEngine
 * @brief CPU ベースのフレーム合成エンジン
 *
 * 機能:
 *  - アルファブレンド（Normal/Add/Multiply/Screen/Overlay/Darken/Lighten/Difference）
 *  - アフィン変形（スケール・回転・移動）
 *  - クロップ（Left/Right/Top/Bottom）
 *  - YUV（NV12）→ RGBA 変換（BT.601）
 *  - BGRA → RGBA 変換
 *  - トランジション（Crossfade/Dissolve/Wipe 系6種）
 *
 * スレッドセーフ: インスタンスごとに独立した合成バッファを持ち、
 * 外部からのスレッド制御が前提（クラス内部では mutex を使用しない）。
 */
class CompositorEngine {
public:
    CompositorEngine();
    ~CompositorEngine();

    /// コピー禁止（合成バッファの二重管理を防ぐ）
    CompositorEngine(const CompositorEngine&) = delete;
    CompositorEngine& operator=(const CompositorEngine&) = delete;

    // ============================================================
    // 初期設定
    // ============================================================

    /**
     * @brief 出力解像度を設定する
     *
     * setOutputSize を呼ぶと合成バッファが再確保される。
     * 既存の合成内容はクリアされる。
     *
     * @param width  出力幅 [px]（1 以上）
     * @param height 出力高さ [px]（1 以上）
     */
    void setOutputSize(int width, int height);

    // ============================================================
    // フレーム合成
    // ============================================================

    /**
     * @brief フレームをベース（背景）として合成バッファに描画する
     *
     * 内部でピクセルフォーマットを自動判定して RGBA に変換した後、
     * 指定されたブレンドモード・変形・不透明度でバッファに合成する。
     *
     * 対応フォーマット: NV12, BGRA, RGBA
     * （その他のフォーマットはスキップされ、警告ログが出力される）
     *
     * @param frame     入力 VideoFrame（NV12 または RGBA/BGRA）
     * @param params    変形パラメータ（スケール・回転・移動・クロップ）
     * @param opacity   不透明度（0.0 = 完全透明、1.0 = 完全不透明）
     * @param blendMode ブレンドモード
     */
    void composite(const VideoFrame& frame, const TransformParams& params,
                   float opacity, BlendMode blendMode);

    /**
     * @brief トランジションを適用して 2 フレームを合成する
     *
     * progress=0.0 のとき frameA のみ、progress=1.0 のとき frameB のみが
     * 合成バッファに書き込まれる。
     * 内部でピクセルフォーマット変換（NV12/BGRA→RGBA）を自動適用する。
     *
     * @param frameA   前クリップのフレーム
     * @param frameB   後クリップのフレーム
     * @param progress 進行度（0.0 = A のみ、1.0 = B のみ）
     * @param type     トランジション種別
     */
    void applyTransition(const VideoFrame& frameA, const VideoFrame& frameB,
                         float progress, TransitionType type);

    // ============================================================
    // 結果取得・クリア
    // ============================================================

    /**
     * @brief 現在の合成結果を RGBA VideoFrame として取得する
     *
     * 返却された VideoFrame は内部バッファのコピーを持ち、
     * その後の composite() / clear() 呼び出しに影響されない。
     *
     * @return RGBA 形式の VideoFrame（setOutputSize 未呼び出し時は isValid()==false）
     */
    VideoFrame getResult() const;

    /**
     * @brief 合成バッファを透明（RGBA = 0,0,0,0）で塗りつぶす
     *
     * 新しいフレームの合成を開始する前に呼び出すこと。
     */
    void clear();

    // ============================================================
    // GPU コンポジタ制御（Metal / D3D11）
    // ============================================================

    /**
     * @brief GPU コンポジタ（macOS では Metal）を有効化する
     *
     * Metal が利用可能な環境では以降の composite() / applyTransition() が
     * GPU パスで実行される。
     * Metal が非対応の環境では false を返し、CPU フォールバックのまま継続する。
     *
     * @return 成功=true, 非対応または初期化失敗=false
     */
    bool enableGpuCompositor();

    /**
     * @brief 現在アクティブなコンポジタ Tier を返す
     * @return CompositorTier::CpuFallback / GpuMetal / GpuD3D11
     */
    CompositorTier getActiveTier() const;

    // ============================================================
    // ユーティリティ（静的メソッド）
    // ============================================================

    /**
     * @brief NV12 VideoFrame を RGBA に変換して返す
     *
     * BT.601 カラーマトリックスを使用して YCbCr → RGB 変換を行う。
     * アルファチャンネルは 255（不透明）で固定。
     *
     * @param nv12 入力 NV12 フレーム
     * @return RGBA 形式の VideoFrame（入力が無効な場合は isValid()==false）
     */
    static VideoFrame nv12ToRgba(const VideoFrame& nv12);

    /**
     * @brief BGRA VideoFrame を RGBA に変換して返す
     *
     * R チャンネルと B チャンネルの入れ替えのみを行う（G, A はそのまま）。
     *
     * @param bgra 入力 BGRA フレーム
     * @return RGBA 形式の VideoFrame（入力が無効な場合は isValid()==false）
     */
    static VideoFrame bgraToRgba(const VideoFrame& bgra);

    /**
     * @brief P010LE VideoFrame を RGBA に変換して返す
     *
     * P010LE (10bit YUV 4:2:0 Semi-planar) を BT.709 カラーマトリックスで
     * RGBA 8bit に変換する。macOS VideoToolbox / Windows Media Foundation の
     * 10bit HW デコード出力に対応。
     *
     * P010LE メモリレイアウト:
     *  - Y プレーン: uint16_t 配列、上位10bit有効（下位6bit = 0）
     *  - UV プレーン: uint16_t インターリーブ、[U0, V0, U1, V1, ...]
     *
     * @param p010 入力 P010LE フレーム
     * @return RGBA 形式の VideoFrame（入力が無効な場合は isValid()==false）
     */
    static VideoFrame p010LeToRgba(const VideoFrame& p010);

private:
    /// PIMPL イディオムによる実装隠蔽
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace pbve
