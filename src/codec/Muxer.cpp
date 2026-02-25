#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/Encoder.h"

#include <fstream>

#ifdef _WIN32
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>
#include <windows.h>
#include <string>
#include <mutex>

using Microsoft::WRL::ComPtr;
#endif

namespace pbve {

#ifdef _WIN32
namespace {

/// MFStartup を 1 度だけ呼ぶ（std::call_once で冪等化）
static void ensureMFStartedForMuxer() {
    static std::once_flag flag;
    std::call_once(flag, []() {
        // COM と MF は既に MediaFoundationProvider で初期化済みの場合もあるが
        // RPC_E_CHANGED_MODE 等が返っても続行する
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        MFStartup(MF_VERSION);
    });
}

/// UTF-8 文字列を wide string (UTF-16) に変換
static std::wstring toWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    std::wstring wide(size, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), size);
    // MultiByteToWideChar はヌル終端を含む長さを返すので末尾 '\0' を除去
    if (!wide.empty() && wide.back() == 0) wide.pop_back();
    return wide;
}

/// EncodedPacket のビデオ情報から IMFMediaType を生成
static ComPtr<IMFMediaType> makeVideoOutputMediaType(const EncodedPacket& pkt) {
    ComPtr<IMFMediaType> mt;
    if (FAILED(MFCreateMediaType(&mt))) return {};

    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);

    // コーデックに対応する MF サブタイプを設定
    GUID subtype = GUID_NULL;
    if (pkt.videoCodec == VideoCodec::H264)      subtype = MFVideoFormat_H264;
    else if (pkt.videoCodec == VideoCodec::HEVC) subtype = MFVideoFormat_HEVC;
    else return {}; // 未対応コーデック
    mt->SetGUID(MF_MT_SUBTYPE, subtype);

    if (pkt.width > 0 && pkt.height > 0) {
        MFSetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, pkt.width, pkt.height);
    }
    mt->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    if (pkt.bitrate > 0) {
        mt->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(pkt.bitrate));
    }
    // SPS/PPS を MF_MT_MPEG_SEQUENCE_HEADER にセット
    if (!pkt.codecConfig.empty()) {
        mt->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER,
                    pkt.codecConfig.data(),
                    static_cast<UINT32>(pkt.codecConfig.size()));
    }
    return mt;
}

/// EncodedPacket の音声情報から IMFMediaType を生成
static ComPtr<IMFMediaType> makeAudioOutputMediaType(const EncodedPacket& pkt) {
    ComPtr<IMFMediaType> mt;
    if (FAILED(MFCreateMediaType(&mt))) return {};

    mt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);

    // コーデックに対応する MF サブタイプを設定
    GUID subtype = GUID_NULL;
    if (pkt.audioCodec == AudioCodec::AAC) subtype = MFAudioFormat_AAC;
    else return {}; // 未対応コーデック
    mt->SetGUID(MF_MT_SUBTYPE, subtype);

    if (pkt.sampleRate > 0) {
        mt->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(pkt.sampleRate));
    }
    if (pkt.channels > 0) {
        mt->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, static_cast<UINT32>(pkt.channels));
    }
    mt->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    if (pkt.bitrate > 0) {
        mt->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(pkt.bitrate / 8));
    }
    mt->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0); // raw AAC
    return mt;
}

} // namespace (Windows 専用)
#endif // _WIN32

// ============================================================
// Muxer::Impl: pImpl パターン
// ============================================================
struct Muxer::Impl {
    std::ofstream rawOut;           ///< raw バイト書き出し用 (fallback)
    std::string path;               ///< 出力ファイルパス
    std::string formatName;         ///< コンテナ形式名
    PbveError lastError = PbveError::None;
    bool headerWritten  = false;    ///< writeHeader() 済みフラグ
    bool nativeMode     = false;    ///< IMFSinkWriter 経由書き出しモード

#ifdef _WIN32
    ComPtr<IMFSinkWriter> sinkWriter;
    DWORD videoStreamIndex = static_cast<DWORD>(-1);
    DWORD audioStreamIndex = static_cast<DWORD>(-1);
    bool videoStreamAdded  = false;
    bool audioStreamAdded  = false;
    bool writingStarted    = false;
#endif
};

// ============================================================
// コンストラクタ / デストラクタ
// ============================================================
Muxer::Muxer() : m_impl(std::make_unique<Impl>()) {}
Muxer::~Muxer() { close(); }

// ============================================================
// open(): ファイルを開く（遅延初期化なので実際の I/O はしない）
// ============================================================
bool Muxer::open(const std::string& outputPath, const std::string& formatName) {
    auto& impl       = *m_impl;
    impl.path        = outputPath;
    impl.formatName  = formatName;
    impl.lastError   = PbveError::None;
    impl.headerWritten = false;
    impl.nativeMode  = false;
    // ファイルはここでは開かない（writePacket 時に遅延初期化する）
    return true;
}

// ============================================================
// writeHeader(): ヘッダ書き込み（IMFSinkWriter では BeginWriting 前に呼ぶ）
// ============================================================
bool Muxer::writeHeader() {
    m_impl->headerWritten = true;
    return true;
}

// ============================================================
// writePacket(): エンコード済みパケットを書き込む
// Windows では nativeSampleRef がある場合 IMFSinkWriter を使う
// ============================================================
bool Muxer::writePacket(const EncodedPacket& packet) {
    auto& impl = *m_impl;
    if (!impl.headerWritten) return false;

#ifdef _WIN32
    if (packet.nativeSampleRef) {
        // native mode: IMFSinkWriter 経由の書き出し

        // raw mode 開始後に native sample が来た場合は不整合なので失敗
        if (!impl.nativeMode && impl.rawOut.is_open()) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        auto* sample = static_cast<IMFSample*>(packet.nativeSampleRef.get());
        if (!sample) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        // IMFSinkWriter が未作成なら出力ファイルを指定して作成
        if (!impl.sinkWriter) {
            ensureMFStartedForMuxer();

            ComPtr<IMFAttributes> attrs;
            MFCreateAttributes(&attrs, 4);
            if (attrs) {
                // HW トランスフォームを有効化（コンテナライタが内部でトランスコードする場合に有用）
                attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
            }

            const std::wstring widePath = toWide(impl.path);
            const HRESULT hr = MFCreateSinkWriterFromURL(
                widePath.c_str(), nullptr, attrs.Get(), &impl.sinkWriter);
            if (FAILED(hr) || !impl.sinkWriter) {
                impl.lastError = PbveError::IoError;
                return false;
            }
        }

        // ストリームがまだ追加されていない場合はここで AddStream する（遅延初期化）
        if (packet.kind == EncodedMediaKind::Video && !impl.videoStreamAdded) {
            const auto mediaType = makeVideoOutputMediaType(packet);
            if (!mediaType) {
                // 未対応コーデックはスキップ（エラーにしない）
                impl.nativeMode = true;
                return true;
            }
            HRESULT hr = impl.sinkWriter->AddStream(mediaType.Get(), &impl.videoStreamIndex);
            if (FAILED(hr)) {
                impl.lastError = PbveError::IoError;
                return false;
            }
            // エンコード済みパケットを書く場合、入力型も出力型と同一で良い
            // 失敗しても致命的ではないので続行する
            impl.sinkWriter->SetInputMediaType(impl.videoStreamIndex, mediaType.Get(), nullptr);
            impl.videoStreamAdded = true;
        }

        if (packet.kind == EncodedMediaKind::Audio && !impl.audioStreamAdded) {
            const auto mediaType = makeAudioOutputMediaType(packet);
            if (!mediaType) {
                // 未対応コーデックはスキップ
                impl.nativeMode = true;
                return true;
            }
            HRESULT hr = impl.sinkWriter->AddStream(mediaType.Get(), &impl.audioStreamIndex);
            if (FAILED(hr)) {
                impl.lastError = PbveError::IoError;
                return false;
            }
            impl.sinkWriter->SetInputMediaType(impl.audioStreamIndex, mediaType.Get(), nullptr);
            impl.audioStreamAdded = true;
        }

        // BeginWriting は最初のサンプルを書く直前に 1 度だけ呼ぶ
        if (!impl.writingStarted) {
            const HRESULT hr = impl.sinkWriter->BeginWriting();
            if (FAILED(hr)) {
                impl.lastError = PbveError::IoError;
                return false;
            }
            impl.writingStarted = true;
        }

        // ストリームインデックスを解決してサンプルを書き込む
        DWORD targetStream = static_cast<DWORD>(-1);
        if (packet.kind == EncodedMediaKind::Video && impl.videoStreamAdded) {
            targetStream = impl.videoStreamIndex;
        } else if (packet.kind == EncodedMediaKind::Audio && impl.audioStreamAdded) {
            targetStream = impl.audioStreamIndex;
        }

        if (targetStream == static_cast<DWORD>(-1)) {
            // 対象ストリームが追加されていない場合はスキップ（エラーにしない）
            impl.nativeMode = true;
            return true;
        }

        const HRESULT hr = impl.sinkWriter->WriteSample(targetStream, sample);
        if (FAILED(hr)) {
            impl.lastError = PbveError::IoError;
            return false;
        }

        impl.nativeMode = true;
        return true;
    }

    // native mode 開始後に raw packet が来た場合は不整合なので失敗
    if (impl.nativeMode) {
        impl.lastError = PbveError::IoError;
        return false;
    }
#endif // _WIN32

    // raw fallback: nativeSampleRef なしのパケットをそのままバイナリ書き出し
    // （Windows 以外、または nativeSampleRef が未設定の場合）
    if (!impl.rawOut.is_open()) {
        impl.rawOut.open(impl.path, std::ios::binary | std::ios::trunc);
        if (!impl.rawOut.is_open()) {
            impl.lastError = PbveError::IoError;
            return false;
        }
    }
    if (packet.data.empty()) return true;
    impl.rawOut.write(
        reinterpret_cast<const char*>(packet.data.data()),
        static_cast<std::streamsize>(packet.data.size()));
    if (!impl.rawOut.good()) {
        impl.lastError = PbveError::IoError;
        return false;
    }
    return true;
}

// ============================================================
// finalize(): トレーラを書いてファイルを完成させる
// ============================================================
bool Muxer::finalize() {
    auto& impl = *m_impl;
    if (!impl.headerWritten) return false;

#ifdef _WIN32
    // IMFSinkWriter::Finalize() で moov atom 等のフッタを書き込む
    if (impl.sinkWriter) {
        const HRESULT hr = impl.sinkWriter->Finalize();
        if (FAILED(hr)) {
            impl.lastError = PbveError::IoError;
            return false;
        }
        return true;
    }
#endif // _WIN32

    // raw fallback のフラッシュ
    if (impl.rawOut.is_open()) {
        impl.rawOut.flush();
        if (!impl.rawOut.good()) {
            impl.lastError = PbveError::IoError;
            return false;
        }
    }
    return true;
}

// ============================================================
// close(): リソースを解放する
// ============================================================
void Muxer::close() {
    auto& impl = *m_impl;

#ifdef _WIN32
    // IMFSinkWriter を解放（Finalize 済みでなければここで自動破棄）
    impl.sinkWriter.Reset();
    impl.videoStreamIndex = static_cast<DWORD>(-1);
    impl.audioStreamIndex = static_cast<DWORD>(-1);
    impl.videoStreamAdded = false;
    impl.audioStreamAdded = false;
    impl.writingStarted   = false;
#endif // _WIN32

    if (impl.rawOut.is_open()) {
        impl.rawOut.close();
    }
    impl.nativeMode    = false;
    impl.headerWritten = false;
}

void Muxer::markVideoAsFinished() { /* Windows: no-op (AVFoundation不使用) */ }

void Muxer::preallocateAudioTrack(int /*sampleRate*/, int /*channels*/,
                                   AudioCodec /*codec*/, int /*bitrate*/) {
    /* Windows: no-op (AVFoundation不使用) */
}

void* Muxer::getFormatContext() const { return nullptr; }
PbveError Muxer::getLastError() const { return m_impl->lastError; }

} // namespace pbve
