#include "providers/ProviderFactory.h"

#if defined(_WIN32)

// NOMINMAX: min/max マクロによる std::min/max との衝突を防ぐ
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <wmcodecdsp.h>
#include <codecapi.h>  // CODECAPI_AVEncVideoForceKeyFrame
#include <strmif.h>    // ICodecAPI
// D3D11 Video Acceleration サポートに必要なヘッダ
#include <d3d11.h>
// ID3D11Multithread（マルチスレッド保護）は d3d11_4.h で宣言される
#include <d3d11_4.h>
#include <dxgi.h>
#include <algorithm>
#include <cmath>

// wmcodecdsp.h では CLSID_CMSH265EncoderMFT として宣言されており
// wmcodecdspuuid.lib で実体提供される。
// コード内の CLSID_MSH265EncoderMFT は CLSID_CMSH265EncoderMFT のエイリアスとして定義する。
// CLSID_MSH265DecoderMFT は mfidl.h に定義済み
#define CLSID_MSH265EncoderMFT CLSID_CMSH265EncoderMFT

#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace pbve {

namespace {

using Microsoft::WRL::ComPtr;

struct OwnedPlanes {
    std::vector<std::vector<uint8_t>> planes;
};

/// IMFSample の COM ライフタイムを shared_ptr<void> で管理するヘルパー
/// AddRef して、デリータで Release する
static std::shared_ptr<void> makeNativeSampleRef(IMFSample* sample) {
    if (!sample) return {};
    sample->AddRef();
    return std::shared_ptr<void>(sample, [](void* p) {
        if (p) static_cast<IMFSample*>(p)->Release();
    });
}

/// IMFMediaType の COM ライフタイムを shared_ptr<void> で管理するヘルパー
static std::shared_ptr<void> makeNativeMediaTypeRef(IMFMediaType* mt) {
    if (!mt) return {};
    mt->AddRef();
    return std::shared_ptr<void>(mt, [](void* p) {
        if (p) static_cast<IMFMediaType*>(p)->Release();
    });
}

/// MFTEnumEx でビデオデコーダー MFT を検索する（HW優先、SWフォールバック対応）
/// CoCreateInstance による CLSID 直指定と異なり、WMV3/VC-1 などの汎用コーデックも発見できる
static ComPtr<IMFTransform> findVideoDecoderMFT(
    const GUID& inputSubtype,
    bool preferHardware,
    bool allowSoftwareFallback)
{
    MFT_REGISTER_TYPE_INFO inputInfo{ MFMediaType_Video, inputSubtype };

    // 指定フラグで MFTEnumEx を実行し、最初のアクティベートから IMFTransform を生成するラムダ
    auto tryActivate = [&](DWORD flags) -> ComPtr<IMFTransform> {
        IMFActivate** ppActivate = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(
            MFT_CATEGORY_VIDEO_DECODER,
            flags,
            &inputInfo,
            nullptr,
            &ppActivate,
            &count);
        if (FAILED(hr) || count == 0) return {};

        ComPtr<IMFTransform> result;
        // 最初に見つかった MFT を有効化する（優先度順にソート済み）
        ppActivate[0]->ActivateObject(IID_PPV_ARGS(&result));
        for (UINT32 i = 0; i < count; ++i) ppActivate[i]->Release();
        CoTaskMemFree(ppActivate);
        return result;
    };

    if (preferHardware) {
        // まず HW アクセラレーション MFT を試みる
        auto hw = tryActivate(
            MFT_ENUM_FLAG_HARDWARE  |
            MFT_ENUM_FLAG_SYNCMFT   |
            MFT_ENUM_FLAG_ASYNCMFT  |
            MFT_ENUM_FLAG_SORTANDFILTER);
        if (hw) {
            fprintf(stderr, "[pbve] HW video decoder MFT found\n");
            return hw;
        }
        // HW MFT が見つからなかった場合
        fprintf(stderr, "[pbve] No HW video decoder MFT found for codec, trying SW...\n");
        if (!allowSoftwareFallback) return {};
    }

    // SW MFT でフォールバック（または HW 優先が無効の場合）
    auto sw = tryActivate(
        MFT_ENUM_FLAG_SYNCMFT  |
        MFT_ENUM_FLAG_ASYNCMFT |
        MFT_ENUM_FLAG_SORTANDFILTER);
    if (sw) {
        if (preferHardware) {
            // HW 優先で SW にフォールバックした場合
            fprintf(stderr, "[pbve] SW video decoder MFT found (HW fallback)\n");
        }
        return sw;
    }
    // SW でも見つからない場合
    fprintf(stderr, "[pbve] No SW video decoder MFT found for codec\n");
    return {};
}

/// MFTEnumEx でビデオエンコーダー MFT を検索する（HW優先、SWフォールバック対応）
/// preferHardware=true で D3D11VA などの HW エンコーダーを優先して選択する
static ComPtr<IMFTransform> findVideoEncoderMFT(
    const GUID& outputSubtype,
    bool preferHardware,
    bool allowSoftwareFallback)
{
    MFT_REGISTER_TYPE_INFO outputInfo{ MFMediaType_Video, outputSubtype };

    // 指定フラグで MFTEnumEx を実行し、最初のアクティベートから IMFTransform を生成するラムダ
    auto tryActivate = [&](DWORD flags) -> ComPtr<IMFTransform> {
        IMFActivate** ppActivate = nullptr;
        UINT32 count = 0;
        HRESULT hr = MFTEnumEx(
            MFT_CATEGORY_VIDEO_ENCODER,
            flags,
            nullptr,
            &outputInfo,
            &ppActivate,
            &count);
        if (FAILED(hr) || count == 0) return {};

        ComPtr<IMFTransform> result;
        // 最初に見つかった MFT を有効化する（優先度順にソート済み）
        ppActivate[0]->ActivateObject(IID_PPV_ARGS(&result));
        for (UINT32 i = 0; i < count; ++i) ppActivate[i]->Release();
        CoTaskMemFree(ppActivate);
        return result;
    };

    if (preferHardware) {
        // まず HW アクセラレーション MFT を試みる
        auto hw = tryActivate(
            MFT_ENUM_FLAG_HARDWARE  |
            MFT_ENUM_FLAG_SYNCMFT   |
            MFT_ENUM_FLAG_ASYNCMFT  |
            MFT_ENUM_FLAG_SORTANDFILTER);
        if (hw) return hw;
        if (!allowSoftwareFallback) return {};
    }

    // SW MFT でフォールバック（または HW 優先が無効の場合）
    return tryActivate(
        MFT_ENUM_FLAG_SYNCMFT  |
        MFT_ENUM_FLAG_ASYNCMFT |
        MFT_ENUM_FLAG_SORTANDFILTER);
}

int64_t ptsToHns(int64_t pts, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(pts) * tb.num / tb.den;
    return static_cast<int64_t>(std::llround(sec * 10000000.0L));
}

int64_t hnsToPts(int64_t hns, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(hns) / 10000000.0L;
    // 100ns 単位からの変換は四捨五入する（切り捨てると 1024 サンプルが 1023 になる）。
    return static_cast<int64_t>(std::llround(sec * tb.den / tb.num));
}

bool ensureMediaFoundationStarted() {
    static bool initialized = false;
    static bool success = false;

    if (!initialized) {
        initialized = true;

        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) {
            hr = MFStartup(MF_VERSION);
            success = SUCCEEDED(hr);
        }
    }

    return success;
}

/// VideoCodec を MF サブタイプ GUID に変換するヘルパー
/// WMV3（Windows Media Video 9）と VC-1（SMPTE 421M）も対応
GUID videoCodecToMfSubtype(VideoCodec codec) {
    switch (codec) {
        case VideoCodec::H264: return MFVideoFormat_H264;
        case VideoCodec::HEVC: return MFVideoFormat_HEVC;
        case VideoCodec::WMV3: return MFVideoFormat_WMV3;
        case VideoCodec::VC1:  return MFVideoFormat_WVC1;
        default: return GUID_NULL;
    }
}

ComPtr<IMFSample> createSampleFromBytes(const uint8_t* data, DWORD size, int64_t sampleTimeHns, int64_t durationHns) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(size, &buffer)) || !buffer) {
        return {};
    }

    BYTE* dst = nullptr;
    DWORD maxLen = 0;
    if (FAILED(buffer->Lock(&dst, &maxLen, nullptr)) || !dst) {
        return {};
    }

    if (size > 0 && data) {
        memcpy(dst, data, size);
    }

    buffer->Unlock();
    buffer->SetCurrentLength(size);

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return {};
    }

    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(sampleTimeHns);
    if (durationHns > 0) {
        sample->SetSampleDuration(durationHns);
    }

    return sample;
}

ComPtr<IMFSample> createOutputSample(IMFTransform* transform, DWORD outputStreamId) {
    MFT_OUTPUT_STREAM_INFO info{};
    if (FAILED(transform->GetOutputStreamInfo(outputStreamId, &info))) {
        return {};
    }

    if (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) {
        return {};
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(info.cbSize > 0 ? info.cbSize : (1 << 20), &buffer))) {
        return {};
    }

    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample)) || !sample) {
        return {};
    }

    sample->AddBuffer(buffer.Get());
    return sample;
}

class WinVideoDecoderProvider final : public INativeVideoDecoder {
public:
    ~WinVideoDecoderProvider() override { close(); }

    bool init(const VideoStreamInfo& streamInfo, HwAccelManager*, const std::vector<HwAccelType>& priority) override {
        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        streamTimeBase_ = streamInfo.timeBase;
        width_ = streamInfo.width;
        height_ = streamInfo.height;
        codec_ = streamInfo.codec;
        codecConfig_ = streamInfo.codecConfig;

        // サポートするコーデックの入力サブタイプを取得する
        // H264 / HEVC / WMV3 / VC-1 に対応
        const GUID inputSubtype = videoCodecToMfSubtype(streamInfo.codec);
        if (inputSubtype == GUID_NULL) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // priority リストから HW/SW 優先度を決定する
        // priority が空、または先頭が HwAccelType::None の場合は SW 優先
        bool preferHW = false;
        bool allowSwFallback = true;
        if (!priority.empty()) {
            preferHW = (priority[0] != HwAccelType::None);
            // priority リスト内に HwAccelType::None が含まれていない場合は SW フォールバック禁止
            allowSwFallback = false;
            for (const auto& t : priority) {
                if (t == HwAccelType::None) {
                    allowSwFallback = true;
                    break;
                }
            }
        }

        // CoCreateInstance の CLSID 直指定をやめ、MFTEnumEx で動的に MFT を検索する
        // これにより WMV3/VC-1 を含む任意のコーデックへ対応できる
        transform_ = findVideoDecoderMFT(inputSubtype, preferHW, allowSwFallback);
        if (!transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // D3D11 デバイス + DXGI デバイスマネージャーセットアップ
        // HW アクセラレーションが要求されている場合、MFT に IMFDXGIDeviceManager を渡して
        // GPU デコードが実際に使用されるようにする。失敗してもソフトウェアデコードへの
        // フォールバックは可能なため、エラーとしては扱わない
        if (preferHW) {
            D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
            HRESULT hrD3D = D3D11CreateDevice(
                nullptr,                          // デフォルトアダプターを使用
                D3D_DRIVER_TYPE_HARDWARE,
                nullptr,
                D3D11_CREATE_DEVICE_VIDEO_SUPPORT | D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                nullptr, 0,                       // フィーチャーレベルはデフォルト
                D3D11_SDK_VERSION,
                &d3dDevice_, &featureLevel, nullptr);

            if (SUCCEEDED(hrD3D) && d3dDevice_) {
                // D3D11 デバイスを MFT と共有する場合、マルチスレッド保護を有効化する必要がある。
                // これを行わないと、MFT 内部のデコードスレッドと呼び出し側スレッドが
                // デバイスコンテキストを同時に操作してドライバ内でクラッシュする
                // （特に flush/seek 後の再デコード時）。
                // ID3D11Multithread はデバイスコンテキストから QueryInterface で取得する。
                ComPtr<ID3D11DeviceContext> d3dContext;
                d3dDevice_->GetImmediateContext(&d3dContext);
                if (d3dContext) {
                    ComPtr<ID3D11Multithread> mt;
                    if (SUCCEEDED(d3dContext.As(&mt)) && mt) {
                        mt->SetMultithreadProtected(TRUE);
                    }
                }
                UINT resetToken = 0;
                if (SUCCEEDED(MFCreateDXGIDeviceManager(&resetToken, &dxgiDeviceManager_))
                    && dxgiDeviceManager_) {
                    dxgiDeviceManager_->ResetDevice(d3dDevice_.Get(), resetToken);
                    // MFT_MESSAGE_SET_D3D_MANAGER で DXGI デバイスマネージャーを MFT に設定する
                    transform_->ProcessMessage(
                        MFT_MESSAGE_SET_D3D_MANAGER,
                        reinterpret_cast<ULONG_PTR>(dxgiDeviceManager_.Get()));
                    activeHwAccel_ = HwAccelType::D3D11VA;
                    fprintf(stderr, "[pbve] D3D11VA device manager set on video decoder MFT\n");
                } else {
                    // DXGI マネージャー作成失敗時はデバイスを解放しておく
                    d3dDevice_.Reset();
                    fprintf(stderr, "[pbve] IMFDXGIDeviceManager creation failed, HW decode may use SW internally\n");
                }
            } else {
                fprintf(stderr, "[pbve] D3D11 device creation failed (hr=0x%08X), HW decode may use SW internally\n",
                    static_cast<unsigned>(hrD3D));
            }
        }

        // 入力メディアタイプ（ビデオ + コーデックサブタイプ）を設定する
        ComPtr<IMFMediaType> inputType;
        HRESULT hr = MFCreateMediaType(&inputType);
        if (FAILED(hr) || !inputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        if (streamInfo.nativeMediaType
            && (codec_ == VideoCodec::WMV3 || codec_ == VideoCodec::VC1)) {
            auto* nativeType = static_cast<IMFMediaType*>(streamInfo.nativeMediaType.get());
            if (FAILED(nativeType->CopyAllItems(inputType.Get()))) {
                lastError_ = PbveError::CodecNotFound;
                return false;
            }
        }
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, inputSubtype);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width_ > 0 ? width_ : 16, height_ > 0 ? height_ : 16);
        // コーデック設定（SPS/PPS = avcC/hvcC）を入力タイプに設定する。
        // これが無いと H.264/HEVC デコーダ MFT がシーケンスヘッダを認識できず
        // フレームを 1 枚もデコードできない。
        if (!codecConfig_.empty()) {
            const GUID& configKey = (codec_ == VideoCodec::WMV3 || codec_ == VideoCodec::VC1)
                ? MF_MT_USER_DATA : MF_MT_MPEG_SEQUENCE_HEADER;
            inputType->SetBlob(configKey, codecConfig_.data(),
                               static_cast<UINT32>(codecConfig_.size()));
        }
        hr = transform_->SetInputType(0, inputType.Get(), 0);
        if (FAILED(hr)) {
            if (preferHW && allowSwFallback) {
                close();
                return init(streamInfo, nullptr, {HwAccelType::None});
            }
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力メディアタイプを設定する（NV12 を優先。見つからなければ最初の候補を使用）
        bool outputTypeSet = false;
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> outType;
            hr = transform_->GetOutputAvailableType(0, i, &outType);
            if (FAILED(hr)) break;

            GUID major = GUID_NULL;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_MAJOR_TYPE, &major);
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (major == MFMediaType_Video && (subtype == MFVideoFormat_NV12 || i == 0)) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputTypeSet = true;
                    outputSubtype_ = subtype;
                    break;
                }
            }
        }

        if (!outputTypeSet) {
            if (preferHW && allowSwFallback) {
                close();
                return init(streamInfo, nullptr, {HwAccelType::None});
            }
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        // activeHwAccel_ は D3D11VA デバイスマネージャーセットアップが成功した場合のみ
        // D3D11VA に設定される。セットアップ失敗時または SW MFT 選択時は None のまま
        decoderName_ = "mf_transform_mftenum";
        return true;
    }

    void flush() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        }
        // フラッシュ時はキューも破棄する
        decodedQueue_.clear();
    }

    VideoFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        if (!transform_) return {};

        // IMFSourceReader（MP4 ネイティブストリーム）は H.264/HEVC を既に
        // Annex-B バイトストリーム（00 00 00 01 スタートコード、キーフレームには
        // SPS/PPS をインライン）で配信する。よってパケットはそのまま MFT に入力する。
        const auto input = createSampleFromBytes(
            packet.data.data(),
            static_cast<DWORD>(packet.data.size()),
            ptsToHns(packet.pts, streamTimeBase_),
            packet.duration > 0 ? ptsToHns(packet.duration, streamTimeBase_) : 0);
        if (!input) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        // デコーダがまだ前段の出力を抱えている場合（MF_E_NOTACCEPTING）は
        // 出力をすべて引き取ってから再入力する。
        if (hr == MF_E_NOTACCEPTING) {
            drainAllOutputs();
            hr = transform_->ProcessInput(0, input.Get(), 0);
        }
        if (FAILED(hr)) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        // デコード結果を PTS 順キューに挿入してから先頭を返す（B フレーム対策）
        drainAllOutputs();
        return popFrontDecoded();
    }

    VideoFrame drain() override {
        if (!transform_) return {};
        // 既にキューに残っているフレームがあればまずそれを返す
        if (!decodedQueue_.empty()) {
            return popFrontDecoded();
        }
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        // ドレイン時もキューを経由して PTS 順を保証する
        drainAllOutputs();
        return popFrontDecoded();
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
        // D3D11 デバイス・DXGI マネージャーを解放してセッションを終了する
        dxgiDeviceManager_.Reset();
        d3dDevice_.Reset();
        activeHwAccel_ = HwAccelType::None;
        decodedQueue_.clear();
    }

private:
    /// PTS 順を維持して decodedQueue_ に挿入する（B フレーム対策）
    void insertSortedByPts(const VideoFrame& frame) {
        auto it = std::lower_bound(
            decodedQueue_.begin(), decodedQueue_.end(), frame,
            [](const VideoFrame& a, const VideoFrame& b) {
                return a.pts < b.pts;
            });
        decodedQueue_.insert(it, frame);
    }

    /// decodedQueue_ の先頭フレームを取り出して返す
    VideoFrame popFrontDecoded() {
        if (decodedQueue_.empty()) return {};
        VideoFrame front = decodedQueue_.front();
        decodedQueue_.pop_front();
        return front;
    }

    /// 出力タイプを（再）ネゴシエートする。MF_E_TRANSFORM_STREAM_CHANGE 受信時に呼ぶ。
    /// NV12 を優先し、見つからなければ最初の候補を使う。outputSubtype_ を更新する。
    bool renegotiateOutputType() {
        if (!transform_) return false;
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> outType;
            if (FAILED(transform_->GetOutputAvailableType(0, i, &outType))) break;
            GUID major = GUID_NULL, subtype = GUID_NULL;
            outType->GetGUID(MF_MT_MAJOR_TYPE, &major);
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (major == MFMediaType_Video && (subtype == MFVideoFormat_NV12 || i == 0)) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputSubtype_ = subtype;
                    // フレームサイズも更新（解像度確定はここで行われる）
                    UINT32 w = 0, h = 0;
                    if (SUCCEEDED(MFGetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w > 0 && h > 0) {
                        width_ = static_cast<int>(w);
                        height_ = static_cast<int>(h);
                    }
                    return true;
                }
            }
        }
        return false;
    }

    /// 取得可能な出力フレームをすべて引き取り、PTS 順キューへ挿入する。
    /// MF_E_TRANSFORM_STREAM_CHANGE 時は出力タイプを再ネゴシエートして継続する。
    void drainAllOutputs() {
        for (;;) {
            VideoFrame f = pullOneOutputFrame();
            if (!f.isValid()) break;
            insertSortedByPts(f);
        }
    }

    VideoFrame pullOneOutputFrame() {
        if (!transform_) return {};

        MFT_OUTPUT_DATA_BUFFER out{};
        out.dwStreamID = 0;
        out.pSample = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            // デコーダが出力フォーマット（解像度等）を確定/変更した。
            // 出力タイプを再ネゴシエートしてから、同じ呼び出しでもう一度取得を試みる。
            if (out.pSample) out.pSample->Release();
            if (!renegotiateOutputType()) {
                lastError_ = PbveError::DecodeFailed;
                return {};
            }
            out = MFT_OUTPUT_DATA_BUFFER{};
            out.dwStreamID = 0;
            out.pSample = createOutputSample(transform_.Get(), 0).Detach();
            hr = transform_->ProcessOutput(0, 1, &out, &status);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                if (out.pSample) out.pSample->Release();
                return {};
            }
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        BYTE* data = nullptr;
        DWORD maxLen = 0;
        DWORD curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);

        auto owner = std::make_shared<OwnedPlanes>();
        VideoFrame vf;
        vf.pts = hnsToPts(sampleTime, streamTimeBase_);
        vf.timeBase = streamTimeBase_;
        vf.width = width_ > 0 ? width_ : 16;
        vf.height = height_ > 0 ? height_ : 16;

        if (outputSubtype_ == MFVideoFormat_NV12) {
            vf.format = PixelFormat::NV12;
            const size_t ySize = static_cast<size_t>(vf.width) * vf.height;
            const size_t uvSize = ySize / 2;
            if (curLen >= ySize + uvSize) {
                owner->planes.resize(2);
                owner->planes[0].assign(data, data + ySize);
                owner->planes[1].assign(data + ySize, data + ySize + uvSize);
                vf.data = {owner->planes[0].data(), owner->planes[1].data()};
                vf.linesize = {vf.width, vf.width};
            }
        } else {
            vf.format = PixelFormat::BGRA;
            owner->planes.resize(1);
            owner->planes[0].assign(data, data + curLen);
            vf.data = {owner->planes[0].data()};
            vf.linesize = {vf.width * 4};
        }

        contiguous->Unlock();
        vf.hwFrameRef = owner;
        return vf;
    }

    ComPtr<IMFTransform> transform_;
    /// D3D11 デバイス（D3D11VA セッションが生きている間保持する）
    ComPtr<ID3D11Device> d3dDevice_;
    /// DXGI デバイスマネージャー（MFT に渡した後も保持してセッションを維持する）
    ComPtr<IMFDXGIDeviceManager> dxgiDeviceManager_;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string decoderName_;
    PbveError lastError_ = PbveError::None;
    TimeBase streamTimeBase_;
    int width_ = 0;
    int height_ = 0;
    GUID outputSubtype_ = GUID_NULL;
    VideoCodec codec_ = VideoCodec::None;       ///< 入力コーデック種別
    std::vector<uint8_t> codecConfig_;          ///< コーデック設定（MF_MT_MPEG_SEQUENCE_HEADER 用）
    /// PTS 順ソート済みデコード済みフレームキュー（B フレーム対策）
    std::deque<VideoFrame> decodedQueue_;
};

class WinVideoEncoderProvider final : public INativeVideoEncoder {
public:
    ~WinVideoEncoderProvider() override { close(); }

    bool init(const VideoEncodeSettings& settings,
              HwAccelManager*) override {
        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // サポートするコーデックの出力サブタイプを取得する
        // H264 / HEVC / WMV3 に対応
        const GUID outSubtype = videoCodecToMfSubtype(settings.codec);
        if (outSubtype == GUID_NULL) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // settings.preferredHwAccel と allowHwFallback から HW/SW 優先度を決定する
        const bool preferHW = (settings.preferredHwAccel != HwAccelType::None);
        const bool allowSwFallback = settings.allowHwFallback;

        // CoCreateInstance の CLSID 直指定をやめ、MFTEnumEx で動的に MFT を検索する
        // これにより WMV3 を含む任意のコーデックへ対応できる
        transform_ = findVideoEncoderMFT(outSubtype, preferHW, allowSwFallback);
        if (!transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        width_ = settings.width > 0 ? settings.width : 1920;
        height_ = settings.height > 0 ? settings.height : 1080;
        const int fpsNum = settings.frameRate.num > 0 ? settings.frameRate.num : 30;
        const int fpsDen = settings.frameRate.den > 0 ? settings.frameRate.den : 1;
        streamTimeBase_ = {fpsDen, fpsNum};

        // レート制御。bitrate 指定なら CBR、0 なら CRF 値に基づく品質ベース。
        // 以前は品質ベースでも固定 4Mbps で符号化しており、1080p では量子化が粗く
        // フェード（明るさの連続変化）が遅れて追従する・カット後に残像が残るなどの
        // 画質劣化があった。品質モード非対応の MFT でも破綻しないよう、平均ビットレートは
        // 解像度・フレームレート・CRF から見積もった値を常に併せて設定する。
        UINT32 avgBitrate = settings.bitrate > 0 ? static_cast<UINT32>(settings.bitrate) : 0;
        {
            ComPtr<ICodecAPI> codecApi;
            const bool hasApi = SUCCEEDED(transform_.As(&codecApi)) && codecApi;
            if (hasApi && settings.lowLatency) {
                VARIANT lowLatency; VariantInit(&lowLatency);
                lowLatency.vt = VT_BOOL; lowLatency.boolVal = VARIANT_TRUE;
                codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &lowLatency);
                VARIANT bFrames; VariantInit(&bFrames);
                bFrames.vt = VT_UI4; bFrames.ulVal = 0;
                codecApi->SetValue(&CODECAPI_AVEncMPVDefaultBPictureCount, &bFrames);
            }
            auto setUi4 = [&](const GUID& key, UINT32 value) {
                if (!hasApi) return false;
                VARIANT v;
                VariantInit(&v);
                v.vt = VT_UI4;
                v.ulVal = value;
                return SUCCEEDED(codecApi->SetValue(&key, &v));
            };
            if (settings.bitrate > 0) {
                setUi4(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
            } else {
                const int crf = std::clamp(settings.crf > 0 ? settings.crf : 23, 0, 51);
                const double fps = static_cast<double>(fpsNum) / fpsDen;
                // 0.12 bit/画素 を CRF 23 相当とし、CRF が 6 下がるごとに倍にする。
                const double est = static_cast<double>(width_) * height_ * fps * 0.12 *
                                   std::pow(2.0, (23.0 - crf) / 6.0);
                avgBitrate = static_cast<UINT32>(std::clamp(est, 1.0e6, 1.2e8));
                if (setUi4(CODECAPI_AVEncCommonRateControlMode,
                           eAVEncCommonRateControlMode_Quality)) {
                    // AVEncCommonQuality は 0..100（大きいほど高品質）。CRF(0..51) を反転写像。
                    setUi4(CODECAPI_AVEncCommonQuality,
                           static_cast<UINT32>(std::lround(100.0 - crf * 100.0 / 51.0)));
                } else {
                    setUi4(CODECAPI_AVEncCommonRateControlMode,
                           eAVEncCommonRateControlMode_UnconstrainedVBR);
                }
            }
        }
        if (avgBitrate == 0) avgBitrate = 4000000;

        // 入力メディアタイプ（NV12）を設定する
        ComPtr<IMFMediaType> inputType;
        HRESULT hr = MFCreateMediaType(&inputType);
        if (FAILED(hr) || !inputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
        MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(inputType.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);

        // 出力メディアタイプ（対象コーデック）を設定する
        ComPtr<IMFMediaType> outputType;
        hr = MFCreateMediaType(&outputType);
        if (FAILED(hr) || !outputType) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        outputType->SetGUID(MF_MT_SUBTYPE, outSubtype);
        MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, width_, height_);
        MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, fpsNum, fpsDen);
        MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        outputType->SetUINT32(MF_MT_AVG_BITRATE, avgBitrate);
        // H.264/HEVC エンコーダ MFT は「出力タイプを先に設定してから入力タイプを設定」する
        // 必要がある。逆順だと SetInputType / ProcessInput が
        // MF_E_TRANSFORM_TYPE_NOT_SET (0xC00D6D60) で失敗し、映像が一切出力されない。
        hr = transform_->SetOutputType(0, outputType.Get(), 0);
        if (FAILED(hr)) {
            lastError_ = PbveError::EncodeFailed;
            return false;
        }
        // 出力タイプ確定後に入力タイプを設定する
        MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        hr = transform_->SetInputType(0, inputType.Get(), 0);
        if (FAILED(hr)) {
            lastError_ = PbveError::EncodeFailed;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        // codecConfig: MFT の出力メディアタイプから SPS/PPS ヘッダを取得する
        // init 時に一度だけ取得してメンバに保持する。
        // さらに出力メディアタイプそのものを保持し、Muxer の AddStream に
        // そのまま渡せるようにする（フィールド再構築による型不一致を回避）。
        {
            ComPtr<IMFMediaType> currentOutputType;
            if (SUCCEEDED(transform_->GetOutputCurrentType(0, &currentOutputType)) && currentOutputType) {
                outputMediaType_ = currentOutputType;
                UINT32 seqHdrSize = 0;
                currentOutputType->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &seqHdrSize);
                if (seqHdrSize > 0) {
                    codecConfig_.resize(seqHdrSize);
                    currentOutputType->GetBlob(
                        MF_MT_MPEG_SEQUENCE_HEADER,
                        codecConfig_.data(),
                        seqHdrSize,
                        nullptr);
                }
            }
        }

        codec_ = settings.codec;
        // MFTEnumEx で HW MFT が選択された場合は D3D11VA、SW の場合は None を記録する
        activeHwAccel_ = preferHW ? HwAccelType::D3D11VA : HwAccelType::None;
        encoderName_ = "mf_transform_mftenum";
        return true;
    }

    EncodedPacket encode(const VideoFrame& frame) override {
        if (!transform_) return {};

        if (frame.format != PixelFormat::NV12 || frame.data.size() < 2
            || !frame.data[0] || !frame.data[1]) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // MFT の入力タイプは width_ x height_（init 時に確定）で固定されている。
        // 一方デコーダの出力フレームは 16 の倍数に切り上げられることがある
        // （例: 1080 -> 1088）。両者を一致させるため、エンコーダが期待する
        // width_ x height_ ぴったりの NV12 連続バッファをここで再構築する。
        // 各プレーンはソースの linesize（ストライド）を尊重して行単位でコピーする。
        const int dstW = width_;
        const int dstH = height_;
        const size_t ySize  = static_cast<size_t>(dstW) * dstH;
        const size_t uvSize = ySize / 2;
        std::vector<uint8_t> packed(ySize + uvSize);

        const int srcYStride  = (!frame.linesize.empty()  && frame.linesize[0] > 0)
                                ? frame.linesize[0] : frame.width;
        const int srcUVStride = (frame.linesize.size() > 1 && frame.linesize[1] > 0)
                                ? frame.linesize[1] : frame.width;
        const int copyW   = std::min(dstW, frame.width);
        const int copyYH  = std::min(dstH, frame.height);
        const int copyUVH = std::min(dstH / 2, frame.height / 2);

        // Y プレーン
        for (int r = 0; r < copyYH; ++r) {
            memcpy(packed.data() + static_cast<size_t>(r) * dstW,
                   frame.data[0] + static_cast<size_t>(r) * srcYStride,
                   static_cast<size_t>(copyW));
        }
        // 末尾の行が不足する場合（dstH > frame.height）は最終行を複製してパディング
        for (int r = copyYH; r < dstH; ++r) {
            memcpy(packed.data() + static_cast<size_t>(r) * dstW,
                   packed.data() + static_cast<size_t>(copyYH - 1) * dstW,
                   static_cast<size_t>(dstW));
        }
        // UV プレーン（インターリーブ。幅は Y と同じ、高さは半分）
        uint8_t* uvDst = packed.data() + ySize;
        for (int r = 0; r < copyUVH; ++r) {
            memcpy(uvDst + static_cast<size_t>(r) * dstW,
                   frame.data[1] + static_cast<size_t>(r) * srcUVStride,
                   static_cast<size_t>(copyW));
        }
        for (int r = copyUVH; r < dstH / 2; ++r) {
            memcpy(uvDst + static_cast<size_t>(r) * dstW,
                   uvDst + static_cast<size_t>(copyUVH - 1) * dstW,
                   static_cast<size_t>(dstW));
        }

        // input sample の duration = 1フレーム分の HNS（推定値）
        // 0 固定だと MFT が duration を計算できないため、タイムベースから算出する
        const int64_t frameDurationHns = ptsToHns(1, streamTimeBase_);
        const auto input = createSampleFromBytes(
            packed.data(),
            static_cast<DWORD>(packed.size()),
            ptsToHns(frame.pts, frame.timeBase),
            frameDurationHns);
        if (!input) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        // H.264 エンコーダ MFT が前段の出力を抱えている場合（MF_E_NOTACCEPTING）は
        // 出力をすべて引き取ってから再入力する。
        if (hr == MF_E_NOTACCEPTING) {
            collectAvailableOutputs();
            hr = transform_->ProcessInput(0, input.Get(), 0);
        }
        if (FAILED(hr)) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // 入力後、取得可能な出力をすべてキューへ集める
        collectAvailableOutputs();

        // 1 パケット返す（残りは次回 encode/drain で返す）
        if (!pendingPackets_.empty()) {
            EncodedPacket p = std::move(pendingPackets_.front());
            pendingPackets_.pop_front();
            return p;
        }
        return {};
    }

    EncodedPacket drain() override {
        if (!transform_) return {};
        // ドレインメッセージは一度だけ送り、残出力をすべてキューへ集める
        if (!drainRequested_) {
            transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
            drainRequested_ = true;
            collectAvailableOutputs();
        }
        if (!pendingPackets_.empty()) {
            EncodedPacket p = std::move(pendingPackets_.front());
            pendingPackets_.pop_front();
            return p;
        }
        return {};
    }

    HwAccelType getActiveHwAccel() const override { return activeHwAccel_; }
    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
        activeHwAccel_ = HwAccelType::None;
    }

    void requestKeyframe() override {
        if (!transform_) return;
        // 次の ProcessInput のフレームを IDR にする（H.264/HEVC エンコーダ MFT 共通）。
        // 非対応 MFT では QueryInterface か SetValue が失敗するだけで、エンコードは続行する。
        ComPtr<ICodecAPI> codecApi;
        if (SUCCEEDED(transform_.As(&codecApi)) && codecApi) {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_UI4;
            v.ulVal = 1;
            codecApi->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &v);
        }
    }

private:
    /// MFT の現在の出力タイプから SPS/PPS と outputMediaType_ を取り込む。
    void captureOutputType(IMFMediaType* mt) {
        if (!mt) return;
        outputMediaType_ = mt;
        UINT32 sz = 0;
        mt->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &sz);
        if (sz > 0) {
            codecConfig_.resize(sz);
            mt->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, codecConfig_.data(), sz, nullptr);
        }
    }

    /// MF_E_TRANSFORM_STREAM_CHANGE 受信時に出力タイプを再ネゴシエートする。
    /// 利用可能な出力タイプを取得し、対象サブタイプに一致するものを SetOutputType する。
    /// これを行わないとエンコーダが STREAM_CHANGE を返し続けて出力が出ない。
    /// 重要: SetOutputType をストリーム途中で複数回呼ぶと一部 MFT は内部バッファを
    /// フラッシュしてしまい、ルックアヘッド中のフレームが失われる。そのため
    /// SetOutputType による再ネゴシエーションは「一度だけ」行い、以降は現在の
    /// 出力タイプを読み取るだけ（codecConfig 更新のみ）にする。
    void renegotiateOutputType() {
        if (!transform_) return;

        // 既に一度再設定済みなら、現在の出力タイプを読み取るだけにする
        if (outputTypeRenegotiated_) {
            ComPtr<IMFMediaType> cur;
            if (SUCCEEDED(transform_->GetOutputCurrentType(0, &cur)) && cur) {
                captureOutputType(cur.Get());
            }
            return;
        }

        const GUID wantSubtype = videoCodecToMfSubtype(codec_);
        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> outType;
            HRESULT hr = transform_->GetOutputAvailableType(0, i, &outType);
            if (FAILED(hr) || !outType) break;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (subtype == wantSubtype || wantSubtype == GUID_NULL) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputTypeRenegotiated_ = true;
                    ComPtr<IMFMediaType> cur;
                    if (SUCCEEDED(transform_->GetOutputCurrentType(0, &cur)) && cur) {
                        captureOutputType(cur.Get());
                    } else {
                        captureOutputType(outType.Get());
                    }
                    return;
                }
            }
        }
        // 一致タイプが見つからなくても現在のタイプは読んでおく
        ComPtr<IMFMediaType> cur;
        if (SUCCEEDED(transform_->GetOutputCurrentType(0, &cur)) && cur) {
            captureOutputType(cur.Get());
        }
    }

    /// 取得可能な出力パケットをすべて引き取り pendingPackets_ へ積む。
    /// H.264 エンコーダ MFT は GOP/ルックアヘッドのため複数入力後にまとめて
    /// 出力するので、NEED_MORE_INPUT になるまでループする。
    /// STREAM_CHANGE 時は新しい出力タイプを確定して継続する。
    void collectAvailableOutputs() {
        if (!transform_) return;
        for (int guard = 0; guard < 4096; ++guard) {
            MFT_OUTPUT_DATA_BUFFER out{};
            out.dwStreamID = 0;
            out.pSample = createOutputSample(transform_.Get(), 0).Detach();

            DWORD status = 0;
            HRESULT hr = transform_->ProcessOutput(0, 1, &out, &status);

            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                if (out.pSample) out.pSample->Release();
                return;
            }
            if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
                // エンコーダが出力タイプの確定（STREAM_CHANGE）を通知してきた。
                // 一度だけ出力タイプを再設定し、以降は現在のタイプを読むだけにする
                // （複数回 SetOutputType するとバッファがフラッシュされてフレーム落ち）。
                // この ProcessOutput ではサンプルは得られないので、ループを抜けて
                // 次の入力を待つ（NEED_MORE_INPUT と同等に扱う）。
                if (out.pSample) out.pSample->Release();
                renegotiateOutputType();
                return;
            }
            if (FAILED(hr) || !out.pSample) {
                if (out.pSample) out.pSample->Release();
                if (FAILED(hr)) lastError_ = PbveError::EncodeFailed;
                return;
            }

            ComPtr<IMFSample> sample;
            sample.Attach(out.pSample);

            EncodedPacket pkt = buildPacketFromSample(sample.Get());
            if (pkt.isValid()) {
                pendingPackets_.push_back(std::move(pkt));
            }
        }
    }

    /// IMFSample（エンコード済み H.264/HEVC）から EncodedPacket を構築する。
    EncodedPacket buildPacketFromSample(IMFSample* sample) {
        if (!sample) return {};

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        BYTE* data = nullptr;
        DWORD maxLen = 0;
        DWORD curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);
        LONGLONG sampleDuration = 0;
        sample->GetSampleDuration(&sampleDuration);

        // キーフレーム判定: MFSampleExtension_CleanPoint 属性を読む
        UINT32 isCleanPoint = 0;
        sample->GetUINT32(MFSampleExtension_CleanPoint, &isCleanPoint);

        EncodedPacket pkt;
        pkt.streamIndex = streamIndex_;
        pkt.timeBase = streamTimeBase_;
        pkt.pts = hnsToPts(sampleTime, streamTimeBase_);
        pkt.dts = pkt.pts;
        pkt.duration = hnsToPts(sampleDuration, streamTimeBase_);
        pkt.isKeyFrame = (isCleanPoint != 0);
        pkt.kind = EncodedMediaKind::Video;
        pkt.videoCodec = codec_;
        pkt.width = width_;
        pkt.height = height_;
        pkt.codecConfig = codecConfig_;
        pkt.data.assign(data, data + curLen);
        // IMFSample の COM ライフタイムを shared_ptr で管理
        pkt.nativeSampleRef = makeNativeSampleRef(sample);
        // エンコーダが確定した出力メディアタイプを添付する（Muxer の AddStream 用）
        if (outputMediaType_) {
            pkt.nativeMediaType = makeNativeMediaTypeRef(outputMediaType_.Get());
        }

        contiguous->Unlock();
        return pkt;
    }

    ComPtr<IMFTransform> transform_;
    /// エンコーダが確定した出力メディアタイプ（Muxer の AddStream に渡す）
    ComPtr<IMFMediaType> outputMediaType_;
    HwAccelType activeHwAccel_ = HwAccelType::None;
    std::string encoderName_;
    PbveError lastError_ = PbveError::None;
    TimeBase streamTimeBase_;
    int width_ = 0;
    int height_ = 0;
    int streamIndex_ = 0;
    VideoCodec codec_ = VideoCodec::None;           ///< 設定コーデック種別
    std::vector<uint8_t> codecConfig_;              ///< SPS/PPS ヘッダ（init 時に取得）
    /// encode 中に MF_E_NOTACCEPTING で先取りしたパケットの保留キュー
    std::deque<EncodedPacket> pendingPackets_;
    bool drainRequested_ = false;                   ///< MFT_MESSAGE_COMMAND_DRAIN 送信済みフラグ
    bool outputTypeRenegotiated_ = false;           ///< STREAM_CHANGE で出力タイプ再設定済みか
};

// ============================================================
// WinPCMAudioDecoderProvider: PCM パススルーデコーダー
// PCM は圧縮されていないため MFT 不要。パケットデータをそのまま AudioFrame にラップする。
// ============================================================
class WinPCMAudioDecoderProvider final : public INativeAudioDecoder {
public:
    ~WinPCMAudioDecoderProvider() override { close(); }

    bool init(const AudioStreamInfo& streamInfo) override {
        // PCM 系コーデックのみ受け付ける
        if (streamInfo.codec != AudioCodec::PCM_S16LE &&
            streamInfo.codec != AudioCodec::PCM_S24LE &&
            streamInfo.codec != AudioCodec::PCM_S32LE &&
            streamInfo.codec != AudioCodec::PCM_F32LE) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        sampleRate_     = streamInfo.sampleRate > 0 ? streamInfo.sampleRate : 44100;
        channels_       = streamInfo.channels > 0 ? streamInfo.channels : 2;
        codec_          = streamInfo.codec;
        timeBase_       = streamInfo.timeBase;
        decoderName_    = "pcm_passthrough";
        return true;
    }

    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // PCM データをそのまま AudioFrame にラップする（デコード処理不要）
        if (packet.data.empty()) return {};

        AudioFrame frame;
        frame.pts        = packet.pts;
        frame.timeBase   = timeBase_;
        frame.sampleRate = sampleRate_;
        frame.channels   = channels_;
        frame.format     = SampleFormat::S16; // PCM_S16LE として扱う
        // 1フレームのサンプル数 = データバイト数 / (チャンネル数 × 1サンプルあたりバイト数)
        frame.numSamples = static_cast<int>(packet.data.size()) / (channels_ * 2);
        frame.data.resize(1);
        frame.data[0]    = packet.data;
        return frame;
    }

    void flush() override {}
    AudioFrame drain() override { return {}; }
    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }
    void close() override {}

private:
    PbveError lastError_    = PbveError::None;
    std::string decoderName_;
    TimeBase timeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    AudioCodec codec_       = AudioCodec::None;
};

// ============================================================
// WinPCMAudioEncoderProvider: PCM パススルーエンコーダー
// PCM は圧縮不要なため、AudioFrame をそのまま EncodedPacket にラップする。
// SampleFormat::FLTP の場合は S16LE インターリーブに変換する。
// ============================================================
class WinPCMAudioEncoderProvider final : public INativeAudioEncoder {
public:
    ~WinPCMAudioEncoderProvider() override { close(); }

    bool init(const AudioEncodeSettings& settings) override {
        // PCM 系コーデックのみ受け付ける
        if (settings.codec != AudioCodec::PCM_S16LE &&
            settings.codec != AudioCodec::PCM_S32LE &&
            settings.codec != AudioCodec::PCM_F32LE) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }
        sampleRate_     = settings.sampleRate > 0 ? settings.sampleRate : 44100;
        channels_       = settings.channels > 0 ? settings.channels : 2;
        codec_          = settings.codec;
        streamTimeBase_ = {1, sampleRate_};
        encoderName_    = "pcm_passthrough";
        return true;
    }

    EncodedPacket encode(const AudioFrame& frame) override {
        if (!frame.isValid() || frame.data.empty()) return {};

        EncodedPacket pkt;
        pkt.streamIndex = 1;
        pkt.timeBase    = streamTimeBase_;
        pkt.pts         = frame.pts;
        pkt.dts         = frame.pts;
        pkt.isKeyFrame  = true;
        pkt.kind        = EncodedMediaKind::Audio;
        pkt.audioCodec  = codec_;
        pkt.sampleRate  = sampleRate_;
        pkt.channels    = channels_;

        if (frame.format == SampleFormat::S16 && !frame.data.empty()) {
            // すでに S16LE インターリーブ形式の場合はそのままコピー
            pkt.data = frame.data[0];
        } else if (frame.format == SampleFormat::FLTP &&
                   frame.data.size() >= static_cast<size_t>(channels_)) {
            // float planar → S16 interleaved 変換
            const int numSamples = frame.numSamples;
            pkt.data.resize(numSamples * channels_ * 2);
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < channels_; ++c) {
                    const float* plane = reinterpret_cast<const float*>(frame.data[c].data());
                    const float v      = std::max(-1.0f, std::min(1.0f, plane[i]));
                    const int16_t s    = static_cast<int16_t>(v * 32767.0f);
                    pkt.data[(i * channels_ + c) * 2]     = static_cast<uint8_t>(s & 0xFF);
                    pkt.data[(i * channels_ + c) * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
                }
            }
        } else {
            return {};
        }
        return pkt;
    }

    EncodedPacket drain() override { return {}; }
    std::string getEncoderName() const override { return encoderName_; }
    PbveError getLastError() const override { return lastError_; }
    void close() override {}

private:
    PbveError lastError_    = PbveError::None;
    std::string encoderName_;
    TimeBase streamTimeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    AudioCodec codec_       = AudioCodec::None;
};

// ============================================================
// WinAudioEncoderProvider: MFT を使った PCM → AAC エンコーダ
// ============================================================
class WinAudioEncoderProvider final : public INativeAudioEncoder {
public:
    ~WinAudioEncoderProvider() override { close(); }

    bool init(const AudioEncodeSettings& settings) override {
        // PCM 系コーデックはパススルーエンコーダーに委譲する（MFT 不要）
        if (settings.codec == AudioCodec::PCM_S16LE ||
            settings.codec == AudioCodec::PCM_S32LE ||
            settings.codec == AudioCodec::PCM_F32LE) {
            pcmEncoder_ = std::make_unique<WinPCMAudioEncoderProvider>();
            return pcmEncoder_->init(settings);
        }

        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        sampleRate_ = settings.sampleRate > 0 ? settings.sampleRate : 44100;
        channels_   = settings.channels > 0 ? settings.channels : 2;
        bitrate_    = settings.bitrate > 0 ? settings.bitrate : 128000;

        // Windows 8+ 標準 AAC エンコーダ MFT を CoCreate
        // CLSID_AACMFTEncoder は wmcodecdsp.h で定義
        HRESULT hr = CoCreateInstance(
            CLSID_AACMFTEncoder, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 入力タイプ: PCM 16bit インターリーブ
        ComPtr<IMFMediaType> inputType;
        MFCreateMediaType(&inputType);
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inputType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, channels_ * 2);
        inputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, sampleRate_ * channels_ * 2);
        if (FAILED(transform_->SetInputType(0, inputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力タイプ: AAC (raw AAC, ペイロードタイプ 0)
        ComPtr<IMFMediaType> outputType;
        MFCreateMediaType(&outputType);
        outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        outputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        outputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        outputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        outputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        outputType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bitrate_ / 8);
        outputType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0); // raw AAC
        if (FAILED(transform_->SetOutputType(0, outputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        encoderName_     = "mf_aac_encoder";
        streamTimeBase_  = {1, sampleRate_};
        return true;
    }

    EncodedPacket encode(const AudioFrame& frame) override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) return pcmEncoder_->encode(frame);
        if (!transform_ || !frame.isValid()) return {};

        const int numSamples = frame.numSamples;
        const int ch         = frame.channels;
        const int totalBytes = numSamples * ch * 2;
        std::vector<uint8_t> pcmData(totalBytes);

        // フレームフォーマットに応じて S16LE インターリーブに変換
        if (frame.format == SampleFormat::S16 && !frame.data.empty()) {
            // すでにインターリーブ S16 の場合はそのままコピー
            pcmData.assign(frame.data[0].begin(), frame.data[0].end());
        } else if (frame.format == SampleFormat::FLTP &&
                   frame.data.size() >= static_cast<size_t>(ch)) {
            // float planar → S16 interleaved 変換
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < ch; ++c) {
                    const float* plane = reinterpret_cast<const float*>(frame.data[c].data());
                    const float v      = std::max(-1.0f, std::min(1.0f, plane[i]));
                    const int16_t s    = static_cast<int16_t>(v * 32767.0f);
                    pcmData[(i * ch + c) * 2]     = static_cast<uint8_t>(s & 0xFF);
                    pcmData[(i * ch + c) * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
                }
            }
        } else if (frame.format == SampleFormat::FLT && !frame.data.empty()) {
            // float interleaved → S16 interleaved 変換
            // （シーケンスの外部音声バッファはこの形式で渡される）
            const float* src = reinterpret_cast<const float*>(frame.data[0].data());
            const size_t avail = frame.data[0].size() / sizeof(float);
            for (int i = 0; i < numSamples; ++i) {
                for (int c = 0; c < ch; ++c) {
                    const size_t idx = static_cast<size_t>(i) * ch + c;
                    const float v = (idx < avail)
                                    ? std::max(-1.0f, std::min(1.0f, src[idx])) : 0.0f;
                    const int16_t s = static_cast<int16_t>(v * 32767.0f);
                    pcmData[idx * 2]     = static_cast<uint8_t>(s & 0xFF);
                    pcmData[idx * 2 + 1] = static_cast<uint8_t>((s >> 8) & 0xFF);
                }
            }
        } else {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        // サンプル時刻・duration を HNS で算出
        const int64_t sampleTimeHns = ptsToHns(frame.pts, frame.timeBase);
        const int64_t durationHns   = (frame.sampleRate > 0)
            ? (static_cast<int64_t>(numSamples) * 10000000LL / frame.sampleRate)
            : 0;

        auto input = createSampleFromBytes(
            pcmData.data(), static_cast<DWORD>(totalBytes),
            sampleTimeHns, durationHns);
        if (!input) { lastError_ = PbveError::EncodeFailed; return {}; }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        if (FAILED(hr)) { lastError_ = PbveError::EncodeFailed; return {}; }

        return pullOneEncodedPacket();
    }

    EncodedPacket drain() override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) return pcmEncoder_->drain();
        if (!transform_) return {};
        // ドレイン: エンコーダ内部のバッファを全て吐き出す
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneEncodedPacket();
    }

    std::string getEncoderName() const override {
        if (pcmEncoder_) return pcmEncoder_->getEncoderName();
        return encoderName_;
    }
    PbveError getLastError() const override {
        if (pcmEncoder_) return pcmEncoder_->getLastError();
        return lastError_;
    }

    void close() override {
        // PCM パススルーエンコーダーに委譲
        if (pcmEncoder_) { pcmEncoder_->close(); return; }
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
    }

private:
    EncodedPacket pullOneEncodedPacket() {
        MFT_OUTPUT_DATA_BUFFER out{};
        out.dwStreamID = 0;
        out.pSample    = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr   = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        LONGLONG sampleTime = 0, sampleDuration = 0;
        sample->GetSampleTime(&sampleTime);
        sample->GetSampleDuration(&sampleDuration);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)) || !contiguous) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        BYTE* data = nullptr; DWORD maxLen = 0, curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) {
            lastError_ = PbveError::EncodeFailed;
            return {};
        }

        EncodedPacket pkt;
        pkt.streamIndex = 1; // 音声は通常 stream 1
        pkt.timeBase    = streamTimeBase_;
        pkt.pts         = hnsToPts(sampleTime, streamTimeBase_);
        pkt.dts         = pkt.pts;
        pkt.duration    = hnsToPts(sampleDuration, streamTimeBase_);
        pkt.kind        = EncodedMediaKind::Audio;
        pkt.audioCodec  = AudioCodec::AAC;
        pkt.sampleRate  = sampleRate_;
        pkt.channels    = channels_;
        pkt.bitrate     = bitrate_;
        pkt.data.assign(data, data + curLen);
        // IMFSample の COM ライフタイムを shared_ptr で管理
        pkt.nativeSampleRef = makeNativeSampleRef(sample.Get());

        contiguous->Unlock();
        return pkt;
    }

    ComPtr<IMFTransform> transform_;
    std::string encoderName_;
    PbveError lastError_        = PbveError::CodecNotFound;
    TimeBase streamTimeBase_    = {1, 44100};
    int sampleRate_             = 44100;
    int channels_               = 2;
    int bitrate_                = 128000;
    /// PCM パススルーエンコーダー（PCM 系コーデック選択時のみ非 null）
    std::unique_ptr<WinPCMAudioEncoderProvider> pcmEncoder_;
};

// ============================================================
// WinAudioDecoderProvider: MFT を使った AAC → PCM デコーダ
// ============================================================
class WinAudioDecoderProvider final : public INativeAudioDecoder {
public:
    ~WinAudioDecoderProvider() override { close(); }

    bool init(const AudioStreamInfo& streamInfo) override {
        sampleRate_     = streamInfo.sampleRate > 0 ? streamInfo.sampleRate : 44100;
        channels_       = streamInfo.channels > 0 ? streamInfo.channels : 2;
        streamTimeBase_ = streamInfo.timeBase;
        codecConfig_    = streamInfo.codecConfig;

        // PCM 系コーデックはパススルー処理（MFT 不要）
        if (streamInfo.codec == AudioCodec::PCM_S16LE ||
            streamInfo.codec == AudioCodec::PCM_S24LE ||
            streamInfo.codec == AudioCodec::PCM_S32LE ||
            streamInfo.codec == AudioCodec::PCM_F32LE) {
            isPCM_       = true;
            decoderName_ = "pcm_passthrough";
            lastError_   = PbveError::None;
            return true;
        }

        if (!ensureMediaFoundationStarted()) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // Windows 標準 AAC デコーダ MFT (CLSID_CMSAACDecMFT は wmcodecdsp.h で定義)
        HRESULT hr = CoCreateInstance(
            CLSID_CMSAACDecMFT, nullptr,
            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&transform_));
        if (FAILED(hr) || !transform_) {
            // AAC 以外のコーデックやシステム非対応の場合は失敗
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 入力タイプ: AAC (raw AAC, ペイロードタイプ 0)
        // IMFSourceReader のネイティブ MP4 AAC ストリームは raw AAC（payloadType=0）で
        // 配信される。MS AAC デコーダ MFT は MF_MT_USER_DATA に HEAACWAVEINFO 形式の
        // ブロブ（wfx を除く 12 バイト + AudioSpecificConfig）を要求するため、
        // デマルチプレクサがネイティブタイプから取得した codecConfig をそのまま設定する。
        ComPtr<IMFMediaType> inputType;
        MFCreateMediaType(&inputType);
        inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        inputType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        inputType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, sampleRate_);
        inputType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, channels_);
        inputType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        inputType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0); // raw AAC

        // MF_MT_USER_DATA を設定する。codecConfig（ネイティブタイプの MF_MT_USER_DATA）が
        // あればそれを使う。無い場合は最低限の HEAACWAVEINFO 残り部 12 バイトを構築する。
        if (codecConfig_.size() >= 12) {
            inputType->SetBlob(MF_MT_USER_DATA, codecConfig_.data(),
                               static_cast<UINT32>(codecConfig_.size()));
        } else {
            // HEAACWAVEINFO の wfx を除く部分:
            //   wPayloadType(2)=0, wAudioProfileLevelIndication(2)=0xFE(unknown),
            //   wStructType(2)=0, wReserved1(2)=0, dwReserved2(4)=0
            // 続けて AudioSpecificConfig（あれば）を付与する。
            std::vector<uint8_t> userData(12, 0);
            userData[2] = 0xFE; // wAudioProfileLevelIndication = 0xFE (unknown)
            if (!codecConfig_.empty()) {
                userData.insert(userData.end(), codecConfig_.begin(), codecConfig_.end());
            }
            inputType->SetBlob(MF_MT_USER_DATA, userData.data(),
                               static_cast<UINT32>(userData.size()));
        }
        if (FAILED(transform_->SetInputType(0, inputType.Get(), 0))) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        // 出力タイプ: PCM 16bit（利用可能なタイプを順番に試す）
        bool outputSet = false;
        for (DWORD i = 0; ; ++i) {
            ComPtr<IMFMediaType> outType;
            if (FAILED(transform_->GetOutputAvailableType(0, i, &outType))) break;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (subtype == MFAudioFormat_PCM) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    outputSet = true;
                    break;
                }
            }
        }
        if (!outputSet) {
            lastError_ = PbveError::CodecNotFound;
            return false;
        }

        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

        decoderName_ = "mf_aac_decoder";
        return true;
    }

    void flush() override {
        // PCM パススルーの場合はフラッシュ不要
        if (isPCM_) return;
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        }
    }

    AudioFrame sendPacketAndReceiveFrame(const RawPacket& packet) override {
        // PCM の場合はパケットデータをそのまま AudioFrame にラップする
        if (isPCM_) {
            if (packet.data.empty()) return {};
            AudioFrame frame;
            frame.pts        = packet.pts;
            frame.timeBase   = streamTimeBase_;
            frame.sampleRate = sampleRate_;
            frame.channels   = channels_;
            frame.format     = SampleFormat::S16;
            // サンプル数 = バイト数 / (チャンネル数 × 2バイト/サンプル)
            frame.numSamples = static_cast<int>(packet.data.size()) / (channels_ * 2);
            frame.data.resize(1);
            frame.data[0]    = packet.data;
            return frame;
        }

        if (!transform_) return {};

        // パケットデータを IMFSample に変換して入力
        auto input = createSampleFromBytes(
            packet.data.data(),
            static_cast<DWORD>(packet.data.size()),
            ptsToHns(packet.pts, streamTimeBase_),
            packet.duration > 0 ? ptsToHns(packet.duration, streamTimeBase_) : 0);
        if (!input) { lastError_ = PbveError::DecodeFailed; return {}; }

        HRESULT hr = transform_->ProcessInput(0, input.Get(), 0);
        // デコーダが出力を抱えている場合は引き取ってから再入力する
        if (hr == MF_E_NOTACCEPTING) {
            AudioFrame pending = pullOneAudioFrame();
            hr = transform_->ProcessInput(0, input.Get(), 0);
            if (FAILED(hr)) { lastError_ = PbveError::DecodeFailed; return {}; }
            if (pending.isValid()) return pending;
        }
        if (FAILED(hr)) { lastError_ = PbveError::DecodeFailed; return {}; }

        return pullOneAudioFrame();
    }

    AudioFrame drain() override {
        // PCM パススルーの場合はドレイン不要
        if (isPCM_) return {};
        if (!transform_) return {};
        transform_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
        return pullOneAudioFrame();
    }

    std::string getDecoderName() const override { return decoderName_; }
    PbveError getLastError() const override { return lastError_; }

    void close() override {
        // PCM パススルーの場合は MFT を使っていないため、リセット不要
        if (isPCM_) return;
        if (transform_) {
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
            transform_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        }
        transform_.Reset();
    }

private:
    /// 出力タイプ（PCM）を再選択する。MF_E_TRANSFORM_STREAM_CHANGE 受信時に呼ぶ。
    /// 確定したサンプルレート・チャンネル数を取得して更新する。
    bool renegotiateOutputType() {
        if (!transform_) return false;
        for (DWORD i = 0; ; ++i) {
            ComPtr<IMFMediaType> outType;
            if (FAILED(transform_->GetOutputAvailableType(0, i, &outType))) break;
            GUID subtype = GUID_NULL;
            outType->GetGUID(MF_MT_SUBTYPE, &subtype);
            if (subtype == MFAudioFormat_PCM) {
                if (SUCCEEDED(transform_->SetOutputType(0, outType.Get(), 0))) {
                    UINT32 sr = 0, ch = 0;
                    if (SUCCEEDED(outType->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr)) && sr > 0) {
                        sampleRate_ = static_cast<int>(sr);
                    }
                    if (SUCCEEDED(outType->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch)) && ch > 0) {
                        channels_ = static_cast<int>(ch);
                    }
                    return true;
                }
            }
        }
        return false;
    }

    AudioFrame pullOneAudioFrame() {
        MFT_OUTPUT_DATA_BUFFER out{};
        out.pSample = createOutputSample(transform_.Get(), 0).Detach();

        DWORD status = 0;
        HRESULT hr   = transform_->ProcessOutput(0, 1, &out, &status);
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (out.pSample) out.pSample->Release();
            return {};
        }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            // AAC デコーダが出力フォーマットを確定/変更した。PCM 出力を再選択して再取得する。
            if (out.pSample) out.pSample->Release();
            if (!renegotiateOutputType()) {
                lastError_ = PbveError::DecodeFailed;
                return {};
            }
            out = MFT_OUTPUT_DATA_BUFFER{};
            out.pSample = createOutputSample(transform_.Get(), 0).Detach();
            hr = transform_->ProcessOutput(0, 1, &out, &status);
            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
                if (out.pSample) out.pSample->Release();
                return {};
            }
        }
        if (FAILED(hr) || !out.pSample) {
            if (out.pSample) out.pSample->Release();
            lastError_ = PbveError::DecodeFailed;
            return {};
        }

        ComPtr<IMFSample> sample;
        sample.Attach(out.pSample);

        LONGLONG sampleTime = 0;
        sample->GetSampleTime(&sampleTime);

        ComPtr<IMFMediaBuffer> contiguous;
        if (FAILED(sample->ConvertToContiguousBuffer(&contiguous))) { return {}; }

        BYTE* data = nullptr; DWORD maxLen = 0, curLen = 0;
        if (FAILED(contiguous->Lock(&data, &maxLen, &curLen)) || !data) { return {}; }

        AudioFrame frame;
        frame.pts        = hnsToPts(sampleTime, streamTimeBase_);
        frame.timeBase   = streamTimeBase_;
        frame.sampleRate = sampleRate_;
        frame.channels   = channels_;
        frame.format     = SampleFormat::S16;
        frame.numSamples = curLen / (channels_ * 2);
        frame.data.resize(1);
        frame.data[0].assign(data, data + curLen);

        contiguous->Unlock();
        return frame;
    }

    ComPtr<IMFTransform> transform_;
    std::string decoderName_;
    PbveError lastError_    = PbveError::CodecNotFound;
    TimeBase streamTimeBase_;
    int sampleRate_         = 44100;
    int channels_           = 2;
    bool isPCM_             = false; ///< PCM パススルーモードフラグ
    std::vector<uint8_t> codecConfig_;  ///< AAC の MF_MT_USER_DATA（AudioSpecificConfig 等）
};

} // namespace

std::unique_ptr<INativeVideoDecoder> createWinVideoDecoderProvider() {
    return std::make_unique<WinVideoDecoderProvider>();
}

std::unique_ptr<INativeVideoEncoder> createWinVideoEncoderProvider() {
    return std::make_unique<WinVideoEncoderProvider>();
}

std::unique_ptr<INativeAudioDecoder> createWinAudioDecoderProvider() {
    return std::make_unique<WinAudioDecoderProvider>();
}

std::unique_ptr<INativeAudioEncoder> createWinAudioEncoderProvider() {
    return std::make_unique<WinAudioEncoderProvider>();
}

} // namespace pbve

/// Windows 向けサムネイルリサイズ（RGBA 8bit、バイリニア補間）
/// macOS 版と同一の純粋 C++ 実装。vImage などの OS API は使わず移植性を確保している
std::vector<uint8_t> platformResizeRGBA(
    const uint8_t* srcData, int srcW, int srcH,
    int dstW, int dstH)
{
#if defined(_WIN32)
    if (!srcData || srcW <= 0 || srcH <= 0 || dstW <= 0 || dstH <= 0) {
        return {};
    }

    std::vector<uint8_t> dstBuffer(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4);

    // 出力座標から入力座標へのスケール係数を算出する
    const float scaleX = static_cast<float>(srcW) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(srcH) / static_cast<float>(dstH);

    for (int dstY = 0; dstY < dstH; ++dstY) {
        for (int dstX = 0; dstX < dstW; ++dstX) {
            // 出力ピクセル中心から入力ピクセル座標を求める（0.5 オフセットで中心サンプリング）
            const float srcXf = (static_cast<float>(dstX) + 0.5f) * scaleX - 0.5f;
            const float srcYf = (static_cast<float>(dstY) + 0.5f) * scaleY - 0.5f;

            const int x0 = static_cast<int>(srcXf);
            const int y0 = static_cast<int>(srcYf);
            const int x1 = x0 + 1;
            const int y1 = y0 + 1;

            const float fx = srcXf - static_cast<float>(x0);
            const float fy = srcYf - static_cast<float>(y0);

            // 境界クランプを適用して 4 近傍ピクセルのインデックスを確定する
            const int cx0 = x0 < 0 ? 0 : (x0 >= srcW ? srcW - 1 : x0);
            const int cy0 = y0 < 0 ? 0 : (y0 >= srcH ? srcH - 1 : y0);
            const int cx1 = x1 < 0 ? 0 : (x1 >= srcW ? srcW - 1 : x1);
            const int cy1 = y1 < 0 ? 0 : (y1 >= srcH ? srcH - 1 : y1);

            const uint8_t* p00 = srcData + (cy0 * srcW + cx0) * 4;
            const uint8_t* p10 = srcData + (cy0 * srcW + cx1) * 4;
            const uint8_t* p01 = srcData + (cy1 * srcW + cx0) * 4;
            const uint8_t* p11 = srcData + (cy1 * srcW + cx1) * 4;

            uint8_t* dst = dstBuffer.data() + (dstY * dstW + dstX) * 4;

            // RGBA 各チャンネルにバイリニア補間を適用する
            for (int c = 0; c < 4; ++c) {
                const float top = p00[c] * (1.0f - fx) + p10[c] * fx;
                const float bot = p01[c] * (1.0f - fx) + p11[c] * fx;
                const float val = top * (1.0f - fy) + bot * fy;
                dst[c] = static_cast<uint8_t>(val < 0.0f ? 0 : (val > 255.0f ? 255 : val));
            }
        }
    }

    return dstBuffer;
#else
    (void)srcData; (void)srcW; (void)srcH; (void)dstW; (void)dstH;
    return {};
#endif
}

#endif
