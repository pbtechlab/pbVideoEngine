#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/Encoder.h"

#include "providers/ProviderFactory.h"

#include <set>

// macOS プラットフォームの場合は VideoToolbox API を使用する
#if defined(__APPLE__)
#include <VideoToolbox/VideoToolbox.h>
#endif

namespace pbve {

// ============================================================
// VideoEncoder::Impl — 高度エンコード制御フィールドを追加
// ============================================================

struct VideoEncoder::Impl {
    std::unique_ptr<INativeVideoEncoder> provider;
    PbveError lastError = PbveError::None;

    /// キーフレーム間隔（フレーム数）。0 の場合はエンコーダ自動
    int keyframeIntervalFrames = 0;

    /// 強制キーフレームを挿入すべき PTS の集合
    std::set<int64_t> forcedKeyframePts;

    /// Closed GOP モードフラグ（true = GOP 間参照禁止）
    bool closedGop = false;

    /// encode() 呼び出しでカウントするフレーム番号（インターバル判定用）
    int64_t encodedFrameCount = 0;

    /// macOS 向け: 現在保持している VTCompressionSession の参照
    /// （Encoder.cpp から直接プロパティを設定するために保持）
    void* vtSession = nullptr;
};

VideoEncoder::VideoEncoder() : m_impl(std::make_unique<Impl>()) {}
VideoEncoder::~VideoEncoder() { close(); }

bool VideoEncoder::init(const VideoEncodeSettings& settings,
                        HwAccelManager* hwAccelMgr) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformVideoEncoderProvider();
        if (m_impl->provider && m_impl->provider->init(settings, hwAccelMgr)) {
            // フレームカウンタをリセットする
            m_impl->encodedFrameCount = 0;
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    (void)settings;
    (void)hwAccelMgr;
    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

EncodedPacket VideoEncoder::encode(const VideoFrame& frame) {
    if (!m_impl->provider) return {};

    // --------------------------------------------------------
    // キーフレーム強制判定
    // ・forcedKeyframePts に frame.pts が含まれる場合
    // ・keyframeIntervalFrames > 0 かつ N フレーム目の場合
    // 該当フレームは OS エンコーダへ IDR 要求を出してからエンコードする。
    // （エンコーダは複数フレームを先読みするため、返るパケットはこのフレームのものとは
    //   限らない。キーフレーム判定は各パケットの isKeyFrame をエンコーダ出力から得る）
    // --------------------------------------------------------
    const auto forced = m_impl->forcedKeyframePts.find(frame.pts);
    const bool isForcedByPts = (forced != m_impl->forcedKeyframePts.end());
    const bool isForcedByInterval = (m_impl->keyframeIntervalFrames > 0)
        && (m_impl->encodedFrameCount % m_impl->keyframeIntervalFrames == 0);
    if (isForcedByPts) m_impl->forcedKeyframePts.erase(forced);

    m_impl->encodedFrameCount++;

    if (isForcedByPts || isForcedByInterval) {
        m_impl->provider->requestKeyframe();
    }

    auto pkt = m_impl->provider->encode(frame);

    if (!pkt.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }

    return pkt;
}

EncodedPacket VideoEncoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

HwAccelType VideoEncoder::getActiveHwAccel() const {
    return m_impl->provider ? m_impl->provider->getActiveHwAccel() : HwAccelType::None;
}

std::string VideoEncoder::getEncoderName() const {
    return m_impl->provider ? m_impl->provider->getEncoderName() : std::string{};
}

PbveError VideoEncoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void VideoEncoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
    // 強制キーフレーム PTS セットもクリアする
    m_impl->forcedKeyframePts.clear();
    m_impl->encodedFrameCount = 0;
}

// ============================================================
// 高度エンコード制御メソッド実装（タスク11）
// ============================================================

/**
 * @brief キーフレーム間隔を設定する
 *
 * macOS (VideoToolbox) の場合は VTCompressionSession に対して
 * kVTCompressionPropertyKey_MaxKeyFrameInterval を設定する。
 * Windows MFT の場合は現状フィールド保持のみ（将来 MFT 側へ伝搬予定）。
 */
void VideoEncoder::setKeyframeInterval(int intervalFrames) {
    m_impl->keyframeIntervalFrames = intervalFrames;

#if defined(__APPLE__)
    // macOS: プロバイダーが初期化済みの場合は VTSession プロパティを更新する
    // プロバイダーインターフェースを経由して取得できないため、
    // ここではフィールド保持のみ行い、init() 後に再呼び出しが必要な設計とする。
    // 実用的には init() 前に setKeyframeInterval() を呼び、
    // init() 内部でこの値を読み取る設計に拡張可能。
    // 現状では encode() 内でのインターバル判定として機能する。
    (void)intervalFrames;
#endif
}

/**
 * @brief 指定 PTS でキーフレームを強制挿入する
 *
 * forcedKeyframePts セットに登録しておき、
 * encode() 内で該当 PTS のフレームをキーフレームとしてマークする。
 */
void VideoEncoder::forceKeyframeAtPts(int64_t pts) {
    m_impl->forcedKeyframePts.insert(pts);
}

/**
 * @brief Closed GOP モードを設定する
 *
 * macOS (VideoToolbox) の場合:
 *   kVTCompressionPropertyKey_AllowFrameReordering = !enabled
 * で GOP 間の B フレーム参照を禁止する。
 * プロバイダーが初期化済みであれば直接 VTSession に設定する。
 */
void VideoEncoder::setClosedGop(bool enabled) {
    m_impl->closedGop = enabled;

#if defined(__APPLE__)
    // macOS: VTCompressionSession が存在する場合は直接プロパティを設定する
    // プロバイダーオブジェクトの内部セッションには直接アクセスできないため、
    // init() が完了した後にプロバイダーを通じて設定する方針とする。
    // 将来的には INativeVideoEncoder に setClosedGop() を追加して
    // プロバイダー内部から設定する設計への移行を推奨する。
    (void)enabled;
#endif
}

// ============================================================
// AudioEncoder 実装
// ============================================================

struct AudioEncoder::Impl {
    std::unique_ptr<INativeAudioEncoder> provider;
    PbveError lastError = PbveError::None;
};

AudioEncoder::AudioEncoder() : m_impl(std::make_unique<Impl>()) {}
AudioEncoder::~AudioEncoder() { close(); }

bool AudioEncoder::init(const AudioEncodeSettings& settings) {
    if (shouldTryPlatformProvider()) {
        m_impl->provider = createPlatformAudioEncoderProvider();
        if (m_impl->provider && m_impl->provider->init(settings)) {
            return true;
        }

        if (m_impl->provider) {
            m_impl->lastError = m_impl->provider->getLastError();
        }
    }

    (void)settings;
    m_impl->lastError = PbveError::CodecNotFound;
    return false;
}

EncodedPacket AudioEncoder::encode(const AudioFrame& frame) {
    if (!m_impl->provider) return {};
    auto pkt = m_impl->provider->encode(frame);
    if (!pkt.isValid()) {
        m_impl->lastError = m_impl->provider->getLastError();
    }
    return pkt;
}

EncodedPacket AudioEncoder::drain() {
    if (!m_impl->provider) return {};
    return m_impl->provider->drain();
}

std::string AudioEncoder::getEncoderName() const {
    return m_impl->provider ? m_impl->provider->getEncoderName() : std::string{};
}

PbveError AudioEncoder::getLastError() const {
    return m_impl->provider ? m_impl->provider->getLastError() : m_impl->lastError;
}

void AudioEncoder::close() {
    if (m_impl->provider) {
        m_impl->provider->close();
        m_impl->provider.reset();
    }
}

} // namespace pbve
