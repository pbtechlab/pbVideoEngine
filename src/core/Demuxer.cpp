#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include "pbVideoEngine/Demuxer.h"

#if defined(_WIN32)

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <wrl/client.h>
#include <windows.h>

#include <cmath>
#include <deque>
#include <mutex>
#include <vector>
#include <string>

namespace pbve {
namespace {
using Microsoft::WRL::ComPtr;

bool ensureMfStarted() {
    static bool initialized = false;
    static bool ok = false;
    if (!initialized) {
        initialized = true;
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) {
            hr = MFStartup(MF_VERSION);
            ok = SUCCEEDED(hr);
        }
    }
    return ok;
}

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (size <= 1) return {};
    std::wstring out(size - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), size);
    return out;
}

VideoCodec mfVideoSubtypeToCodec(const GUID& subtype) {
    if (subtype == MFVideoFormat_H264) return VideoCodec::H264;
    if (subtype == MFVideoFormat_HEVC) return VideoCodec::HEVC;
    if (subtype == MFVideoFormat_WMV3) return VideoCodec::WMV3;
    if (subtype == MFVideoFormat_WVC1) return VideoCodec::VC1;
    return VideoCodec::None;
}

AudioCodec mfAudioSubtypeToCodec(const GUID& subtype) {
    if (subtype == MFAudioFormat_AAC) return AudioCodec::AAC;
    if (subtype == MFAudioFormat_MP3) return AudioCodec::MP3;
    if (subtype == MFAudioFormat_ALAC) return AudioCodec::ALAC;
    if (subtype == MFAudioFormat_PCM) return AudioCodec::PCM_S16LE;
    return AudioCodec::None;
}

int parseNalLengthSizeFromCodecConfig(VideoCodec codec, const std::vector<uint8_t>& config) {
    if (config.empty()) return 4;
    if (codec == VideoCodec::H264) {
        if (config.size() >= 5) return (config[4] & 0x03) + 1;
    }
    if (codec == VideoCodec::HEVC) {
        if (config.size() >= 22) return (config[21] & 0x03) + 1;
    }
    return 4;
}

int64_t hnsToPts(LONGLONG hns, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(hns) / 10000000.0L;
    // 100ns 単位からの変換は四捨五入する（切り捨てると 1024 サンプルが 1023 になる）。
    return static_cast<int64_t>(std::llround(sec * tb.den / tb.num));
}

LONGLONG ptsToHns(int64_t pts, const TimeBase& tb) {
    if (tb.num <= 0 || tb.den <= 0) return 0;
    const long double sec = static_cast<long double>(pts) * tb.num / tb.den;
    return static_cast<LONGLONG>(std::llround(sec * 10000000.0L));
}

} // namespace

struct Demuxer::Impl {
    ComPtr<IMFSourceReader> reader;
    StreamInfo cachedInfo;
    int defaultVideoIdx = -1;
    int defaultAudioIdx = -1;
    PbveError lastError = PbveError::None;
    bool opened = false;
    std::mutex mutex;

    DWORD videoMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;
    DWORD audioMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;

    // 先頭の音声パケットの時刻補正用。Media Foundation はエディットリストで負の時刻になる
    // 先頭パケット（AAC のプライミング）を 0 に丸めて返すため、次のパケットと時刻が重なる。
    // 開いた直後／シーク直後の最初の音声パケットだけ次の音声パケットまで保留し、重なって
    // いれば「次の時刻 − 自分の長さ」へ直す（間の映像パケットは順序を保って後に出す）。
    bool firstAudioPending = true;
    bool hasHeldAudio = false;
    bool videoEnded = false;
    bool audioEnded = false;
    RawPacket heldAudio;
    std::deque<RawPacket> queued;

    void resetAudioStart() {
        videoEnded = defaultVideoIdx < 0;
        audioEnded = defaultAudioIdx < 0;
        if (reader && defaultVideoIdx >= 0) reader->SetStreamSelection(videoMfStream, TRUE);
        if (reader && defaultAudioIdx >= 0) reader->SetStreamSelection(audioMfStream, TRUE);
        firstAudioPending = true;
        hasHeldAudio = false;
        heldAudio = RawPacket{};
        queued.clear();
    }

    RawPacket next() {
        for (;;) {
            if (!queued.empty()) {
                RawPacket p = std::move(queued.front());
                queued.pop_front();
                return p;
            }
            RawPacket p = readOne();
            if (!p.isValid()) {
                if (hasHeldAudio) { // 終端: 保留分をそのまま出す
                    hasHeldAudio = false;
                    return std::move(heldAudio);
                }
                return p;
            }
            if (p.streamIndex != defaultAudioIdx) {
                if (hasHeldAudio) { queued.push_back(std::move(p)); continue; }
                return p;
            }
            if (firstAudioPending) {
                firstAudioPending = false;
                heldAudio = std::move(p);
                hasHeldAudio = true;
                continue;
            }
            if (hasHeldAudio) {
                hasHeldAudio = false;
                if (heldAudio.duration > 0 && heldAudio.pts + heldAudio.duration / 2 > p.pts) {
                    heldAudio.pts = p.pts - heldAudio.duration;
                    heldAudio.dts = heldAudio.pts;
                }
                queued.push_front(std::move(heldAudio)); // 保留分 → 間の映像 → 今回の順
                queued.push_back(std::move(p));
                continue;
            }
            return p;
        }
    }

    bool initReader(const std::string& path) {
        if (!ensureMfStarted()) {
            lastError = PbveError::IoError;
            return false;
        }
        auto wpath = utf8ToWide(path);
        if (wpath.empty()) {
            lastError = PbveError::InvalidArgument;
            return false;
        }

        ComPtr<IMFAttributes> attrs;
        MFCreateAttributes(&attrs, 4);
        if (attrs) {
            attrs->SetUINT32(MF_READWRITE_DISABLE_CONVERTERS, TRUE);
            attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, FALSE);
        }

        HRESULT hr = MFCreateSourceReaderFromURL(wpath.c_str(), attrs.Get(), &reader);
        if (FAILED(hr) || !reader) {
            lastError = PbveError::FileNotFound;
            return false;
        }
        return true;
    }

    bool buildStreamInfo(const std::string& path) {
        cachedInfo = {};
        cachedInfo.filePath = path;
        cachedInfo.formatName = std::string();

        PROPVARIANT var;
        PropVariantInit(&var);
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var))) {
            if (var.vt == VT_UI8) {
                cachedInfo.durationSec = static_cast<double>(var.uhVal.QuadPart) / 10000000.0;
            }
        }
        PropVariantClear(&var);

        // Video stream
        {
            DWORD idx = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
            ComPtr<IMFMediaType> mt;
            if (SUCCEEDED(reader->GetNativeMediaType(idx, 0, &mt)) && mt) {
                GUID major = GUID_NULL, subtype = GUID_NULL;
                mt->GetGUID(MF_MT_MAJOR_TYPE, &major);
                mt->GetGUID(MF_MT_SUBTYPE, &subtype);
                if (major == MFMediaType_Video) {
                    videoMfStream = idx;
                    VideoStreamInfo vsi;
                    vsi.streamIndex = 0;
                    vsi.codec = mfVideoSubtypeToCodec(subtype);
                    vsi.codecName = "native";
                    mt->AddRef();
                    vsi.nativeMediaType = std::shared_ptr<void>(mt.Get(), [](void* p) {
                        static_cast<IMFMediaType*>(p)->Release();
                    });
                    vsi.timeBase = {1, 10000000};
                    vsi.durationSec = cachedInfo.durationSec;
                    vsi.durationPts = secondsToPts(vsi.durationSec, vsi.timeBase);
                    UINT32 w = 0, h = 0;
                    MFGetAttributeSize(mt.Get(), MF_MT_FRAME_SIZE, &w, &h);
                    vsi.width = static_cast<int>(w);
                    vsi.height = static_cast<int>(h);
                    UINT32 transfer = 0;
                    if (SUCCEEDED(mt->GetUINT32(MF_MT_TRANSFER_FUNCTION, &transfer))) {
                        if (transfer == MFVideoTransFunc_2084) {
                            vsi.transferCharacteristics = TransferCharacteristics::SMPTE2084;
                            vsi.isHDR = true;
                        } else if (transfer == MFVideoTransFunc_HLG) {
                            vsi.transferCharacteristics = TransferCharacteristics::ARIB_STD_B67;
                            vsi.isHDR = true;
                        }
                    }
                    UINT32 frNum = 0, frDen = 0;
                    if (SUCCEEDED(MFGetAttributeRatio(mt.Get(), MF_MT_FRAME_RATE, &frNum, &frDen)) && frDen != 0) {
                        vsi.frameRate = {static_cast<int>(frNum), static_cast<int>(frDen)};
                    }
                    UINT32 br = 0;
                    if (SUCCEEDED(mt->GetUINT32(MF_MT_AVG_BITRATE, &br))) vsi.bitrate = br;

                    UINT32 blobSize = 0;
                    if (SUCCEEDED(mt->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &blobSize)) && blobSize > 0) {
                        vsi.codecConfig.resize(blobSize);
                        mt->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, vsi.codecConfig.data(), blobSize, nullptr);
                        vsi.nalLengthSize = parseNalLengthSizeFromCodecConfig(vsi.codec, vsi.codecConfig);
                    }
                    // Windows Media Video stores its decoder initialization bytes in
                    // MF_MT_USER_DATA instead of the H.264 sequence-header attribute.
                    if (vsi.codecConfig.empty()
                        && (vsi.codec == VideoCodec::WMV3 || vsi.codec == VideoCodec::VC1)
                        && SUCCEEDED(mt->GetBlobSize(MF_MT_USER_DATA, &blobSize)) && blobSize > 0) {
                        vsi.codecConfig.resize(blobSize);
                        mt->GetBlob(MF_MT_USER_DATA, vsi.codecConfig.data(), blobSize, nullptr);
                    }

                    cachedInfo.videoStreams.push_back(vsi);
                    cachedInfo.defaultVideoStreamIndex = 0;
                    defaultVideoIdx = 0;
                }
            }
        }

        // Audio stream
        {
            DWORD idx = MF_SOURCE_READER_FIRST_AUDIO_STREAM;
            ComPtr<IMFMediaType> mt;
            if (SUCCEEDED(reader->GetNativeMediaType(idx, 0, &mt)) && mt) {
                GUID major = GUID_NULL, subtype = GUID_NULL;
                mt->GetGUID(MF_MT_MAJOR_TYPE, &major);
                mt->GetGUID(MF_MT_SUBTYPE, &subtype);
                if (major == MFMediaType_Audio) {
                    audioMfStream = idx;
                    AudioStreamInfo asi;
                    asi.streamIndex = (defaultVideoIdx >= 0) ? 1 : 0;
                    asi.codec = mfAudioSubtypeToCodec(subtype);
                    asi.codecName = "native";
                    UINT32 sr = 0, ch = 0, br = 0;
                    if (SUCCEEDED(mt->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr))) asi.sampleRate = static_cast<int>(sr);
                    if (SUCCEEDED(mt->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch))) asi.channels = static_cast<int>(ch);
                    if (SUCCEEDED(mt->GetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, &br))) asi.bitrate = static_cast<int64_t>(br) * 8;

                    // AAC デコーダ MFT が要求する MF_MT_USER_DATA（HEAACWAVEINFO 残り部 +
                    // AudioSpecificConfig）をネイティブ音声タイプから取得して保持する。
                    UINT32 udSize = 0;
                    if (SUCCEEDED(mt->GetBlobSize(MF_MT_USER_DATA, &udSize)) && udSize > 0) {
                        asi.codecConfig.resize(udSize);
                        mt->GetBlob(MF_MT_USER_DATA, asi.codecConfig.data(), udSize, nullptr);
                    }

                    asi.timeBase = {1, asi.sampleRate > 0 ? asi.sampleRate : 10000000};
                    asi.durationSec = cachedInfo.durationSec;
                    asi.durationPts = secondsToPts(asi.durationSec, asi.timeBase);
                    cachedInfo.audioStreams.push_back(asi);
                    cachedInfo.defaultAudioStreamIndex = asi.streamIndex;
                    defaultAudioIdx = asi.streamIndex;
                }
            }
        }

        // ReadSample(MF_SOURCE_READER_ANY_STREAM) は実際の数値ストリームインデックス
        // （0,1,...）を返すため、MF_SOURCE_READER_FIRST_VIDEO/AUDIO_STREAM の
        // セレクタ定数（0xFFFFFFFC 等）のままだと readOne() の比較に一致しない。
        // 実ストリームを major type で走査して数値インデックスへ解決する。
        {
            for (DWORD i = 0; i < 64; ++i) {
                ComPtr<IMFMediaType> mt;
                HRESULT hr = reader->GetNativeMediaType(i, 0, &mt);
                if (hr == MF_E_INVALIDSTREAMNUMBER) break; // これ以上ストリームは無い
                if (FAILED(hr) || !mt) continue;
                GUID major = GUID_NULL;
                mt->GetGUID(MF_MT_MAJOR_TYPE, &major);
                if (major == MFMediaType_Video && defaultVideoIdx >= 0
                    && videoMfStream == MF_SOURCE_READER_FIRST_VIDEO_STREAM) {
                    videoMfStream = i;
                } else if (major == MFMediaType_Audio && defaultAudioIdx >= 0
                    && audioMfStream == MF_SOURCE_READER_FIRST_AUDIO_STREAM) {
                    audioMfStream = i;
                }
            }
        }

        return true;
    }

    DWORD pbveStreamToMf(int streamIndex) const {
        if (streamIndex == defaultVideoIdx) return videoMfStream;
        if (streamIndex == defaultAudioIdx) return audioMfStream;
        return MF_SOURCE_READER_ANY_STREAM;
    }

    RawPacket readOne() {
        RawPacket rp;
        if (!reader) return rp;
        for (int eventCount = 0; eventCount < 4096; ++eventCount) {
            if (videoEnded && audioEnded) return {};
            DWORD actualStream = 0;
            DWORD flags = 0;
            LONGLONG ts = 0;
            ComPtr<IMFSample> sample;
            HRESULT hr = reader->ReadSample(MF_SOURCE_READER_ANY_STREAM, 0, &actualStream, &flags, &ts, &sample);
            if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) {
                lastError = PbveError::IoError;
                return {};
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                if (actualStream == videoMfStream) videoEnded = true;
                if (actualStream == audioMfStream) audioEnded = true;
                reader->SetStreamSelection(actualStream, FALSE);
                if (!sample) continue;
            }
            if (!sample) {
                continue;
            }

            const bool isVideo = (actualStream == videoMfStream);
            const bool isAudio = (actualStream == audioMfStream);
            if (!isVideo && !isAudio) {
                continue;
            }

            rp.streamIndex = isVideo ? defaultVideoIdx : defaultAudioIdx;
            rp.timeBase = isVideo
                ? (cachedInfo.videoStreams.empty() ? TimeBase{1,10000000} : cachedInfo.videoStreams[0].timeBase)
                : (cachedInfo.audioStreams.empty() ? TimeBase{1,10000000} : cachedInfo.audioStreams[0].timeBase);
            rp.pts = hnsToPts(ts, rp.timeBase);
            rp.dts = rp.pts;
            UINT64 decodeTime = 0;
            if (SUCCEEDED(sample->GetUINT64(MFSampleExtension_DecodeTimestamp, &decodeTime)))
                rp.dts = hnsToPts(static_cast<LONGLONG>(decodeTime), rp.timeBase);

            LONGLONG durHns = 0;
            if (SUCCEEDED(sample->GetSampleDuration(&durHns))) {
                rp.duration = hnsToPts(durHns, rp.timeBase);
            }

            DWORD totalLen = 0;
            if (SUCCEEDED(sample->GetTotalLength(&totalLen)) && totalLen > 0) {
                ComPtr<IMFMediaBuffer> buf;
                if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf) {
                    BYTE* p = nullptr;
                    DWORD maxLen = 0, curLen = 0;
                    if (SUCCEEDED(buf->Lock(&p, &maxLen, &curLen)) && p) {
                        rp.data.assign(p, p + curLen);
                        buf->Unlock();
                    }
                }
            }

            UINT32 clean = 0;
            sample->GetUINT32(MFSampleExtension_CleanPoint, &clean);
            rp.isKeyFrame = (clean != 0);
            return rp;
        }
        lastError = PbveError::IoError;
        return {};
    }
};

Demuxer::Demuxer() : m_impl(std::make_unique<Impl>()) {}
Demuxer::~Demuxer() { close(); }

bool Demuxer::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    // 注意: close() は同じ m_impl->mutex を再ロックするため、ロック保持中に呼ぶと
    // 非再帰 std::mutex の二重ロック（UB → MSVC で __fastfail/クラッシュ）になる。
    // ロック内では直接リセットする。
    m_impl->reader.Reset();
    m_impl->cachedInfo = {};
    m_impl->defaultVideoIdx = -1;
    m_impl->defaultAudioIdx = -1;
    m_impl->videoMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;
    m_impl->audioMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;
    m_impl->opened = false;
    if (!m_impl->initReader(path)) return false;
    if (!m_impl->buildStreamInfo(path)) return false;
    m_impl->opened = true;
    m_impl->resetAudioStart();
    m_impl->lastError = PbveError::None;
    return true;
}

void Demuxer::close() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->reader.Reset();
    m_impl->cachedInfo = {};
    m_impl->defaultVideoIdx = -1;
    m_impl->defaultAudioIdx = -1;
    m_impl->videoMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;
    m_impl->audioMfStream = MF_SOURCE_READER_INVALID_STREAM_INDEX;
    m_impl->opened = false;
}

StreamInfo Demuxer::getStreamInfo() const { return m_impl->cachedInfo; }

RawPacket Demuxer::readNextPacket() {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->opened) return {};
    return m_impl->next();
}

bool Demuxer::seekToPts(int streamIndex, int64_t pts) {
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (!m_impl->reader) return false;
    TimeBase tb{1,10000000};
    if (streamIndex == m_impl->defaultVideoIdx && !m_impl->cachedInfo.videoStreams.empty()) tb = m_impl->cachedInfo.videoStreams[0].timeBase;
    if (streamIndex == m_impl->defaultAudioIdx && !m_impl->cachedInfo.audioStreams.empty()) tb = m_impl->cachedInfo.audioStreams[0].timeBase;
    PROPVARIANT var;
    PropVariantInit(&var);
    var.vt = VT_I8;
    var.hVal.QuadPart = ptsToHns(pts, tb);
    HRESULT hr = m_impl->reader->SetCurrentPosition(GUID_NULL, var);
    PropVariantClear(&var);
    m_impl->resetAudioStart();
    if (FAILED(hr)) {
        m_impl->lastError = PbveError::SeekFailed;
        return false;
    }
    return true;
}

int Demuxer::getDefaultVideoStreamIndex() const { return m_impl->defaultVideoIdx; }
int Demuxer::getDefaultAudioStreamIndex() const { return m_impl->defaultAudioIdx; }
PbveError Demuxer::getLastError() const { return m_impl->lastError; }

} // namespace pbve

#else

namespace pbve {

struct Demuxer::Impl {
    StreamInfo cachedInfo;
    int defaultVideoIdx = -1;
    int defaultAudioIdx = -1;
    PbveError lastError = PbveError::None;
    bool opened = false;
};

Demuxer::Demuxer() : m_impl(std::make_unique<Impl>()) {}
Demuxer::~Demuxer() { close(); }

bool Demuxer::open(const std::string& path) {
    close();
    m_impl->cachedInfo.filePath = path;
    m_impl->opened = true;
    return true;
}
void Demuxer::close() { m_impl->opened = false; m_impl->cachedInfo = {}; }
StreamInfo Demuxer::getStreamInfo() const { return m_impl->cachedInfo; }
RawPacket Demuxer::readNextPacket() { return {}; }
bool Demuxer::seekToPts(int, int64_t) { return m_impl->opened; }
int Demuxer::getDefaultVideoStreamIndex() const { return m_impl->defaultVideoIdx; }
int Demuxer::getDefaultAudioStreamIndex() const { return m_impl->defaultAudioIdx; }
PbveError Demuxer::getLastError() const { return m_impl->lastError; }

} // namespace pbve

#endif
