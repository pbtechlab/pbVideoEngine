# pbVideoEngine

[日本語版 README はこちら](README.ja.md)

A C++17 video/audio engine for Windows 10+ and macOS Apple Silicon M1+.
**Zero FFmpeg dependency** — runs entirely on native OS APIs.

---

## Features

- **Windows container decoding and seeking**: preserve the native compressed media type for WMV3/VC-1 initialization, retry unsupported D3D decoder types in software, retain packet DTS and HDR transfer characteristics, and read all selected tracks through their own end of stream. Seeking reselects the tracks and resets pending packet state.
- **Timed Windows encoding**: `VideoEncodeSettings::lowLatency = true` requests low-latency encoding with no B-frame reorder delay for timeline-constrained renders. It defaults to `false`. `VideoStreamInfo::nativeMediaType` retains an optional shared Windows `IMFMediaType`; applications and the DLL must be rebuilt together after this public structure change.

- **Zero FFmpeg dependency**: macOS = VideoToolbox + AVFoundation + AudioToolbox, Windows = Media Foundation MFT
- **LGPL-free composition**: safe for commercial use (no third-party license obligations)
- **HW acceleration first**: macOS = VideoToolbox (Apple Silicon HW), Windows = D3D11VA / MFT
- **Automatic SW fallback on HW failure**: `VideoEncodeSettings::allowHwFallback = true` by default. The `priority` parameter of `VideoDecoder::init()` lets you explicitly choose HW/SW ordering
- **PTS-based timeline**: frame-number bookkeeping is forbidden. Everything is managed via PTS + time_base
- **Audio master clock**: video follows the audio timeline
- **Sample-accurate audio timestamps (Windows)**: Media Foundation reports the first AAC priming packet (negative time from the MP4 edit list) as 0; the demuxer holds the first audio packet after open/seek and restores its real time from the next packet, so decoded audio lines up with video to the sample. 100 ns ↔ PTS conversions are rounded (1024 samples stay 1024)
- **Fully shared Mac/Win API**: a single header, `pbVideoEngine.h`, covers both platforms
- **Accurate seek**: `seekToPtsAccurate()` / `seekToSecondsAccurate()` achieve frame-accurate positioning via keyframe + sequential in-GOP decoding
- **Color space conversion / HDR→SDR tone mapping**: `setColorSpaceConversion()` supports HDR (PQ/HLG) → SDR BT.709 conversion (Reinhard tone mapping)
- **10-bit pipeline**: supports P010LE (HW 10-bit decode output), with automatic conversion for thumbnails, compositing, and filter graphs
- **Multi-track audio mixer**: `setAudioTrackMixSettings()` / `mixAudioTracksAtPts()` let you set per-track volume, pan, mute, and solo (output: FLTP 32-bit float planar format)
- **DAW-focused API (Phase 1)**: sample-level timeline, WSOLA time-stretch, scrub optimization, sync-accuracy control, video-offset correction
- **Premiere-class editing engine (Phase 2)**: multi-track `EditTimeline`, CPU compositor (8 blend modes), keyframe animation, undo/redo, FCPXML/EDL export, proxy media
- **Metal GPU compositor (macOS)**: `enableGpuCompositor()` enables the Metal compositor. Zero-copy NV12→MTLTexture plus real-time 4K compositing
- **Preview quality scaling**: `setPreviewQuality()` / `setPreviewScale()` reduce preview resolution under heavy 4K load to keep playback smooth (Full / Half / Quarter / Thumbnail)
- **Cancellable export**: `ExportProfile::cancelRequested` (a `std::atomic<bool>*`) lets `exportRange()` / `exportTimeline()` be safely interrupted at frame granularity (no effect when unset — fully backward compatible)

---

## Supported Platforms

| Platform | OS | CPU | HW Acceleration |
|---|---|---|---|
| macOS | macOS 13+ (Ventura or later) | Apple Silicon M1+ | VideoToolbox |
| Windows | Windows 10 / 11 (64-bit) | x64 | Media Foundation / D3D11VA |

---

## Supported Codecs

| Feature | macOS | Windows |
|---|---|---|
| **H.264 decode** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.264 encode** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.265/HEVC decode** | VideoToolbox (HW) | Media Foundation (HW) |
| **H.265/HEVC encode** | VideoToolbox (HW) | Media Foundation (HW) |
| **WMV3 decode** | - | Media Foundation (HW/SW) |
| **WMV3 encode** | - | Media Foundation (HW/SW) |
| **VC-1 decode** | - | Media Foundation (HW/SW) |
| **ProRes decode** | VideoToolbox (HW) | - |
| **ProRes encode** | VideoToolbox (HW) — Proxy/LT/422/HQ/4444 | - |
| **AAC decode** | AudioToolbox | Media Foundation |
| **AAC encode** | AudioToolbox | Media Foundation |
| **PCM/WAV decode** | Passthrough | Passthrough |
| **PCM/WAV encode** | Passthrough | Passthrough |
| **MP4 / MOV mux** | AVAssetWriter | IMFSinkWriter |
| **PTS seek** | Supported | Supported |
| **Accurate seek (in-GOP sequential decode)** | Supported | Supported |
| **Thumbnail generation** | Supported (bilinear interpolation) | Supported (bilinear interpolation) |
| **Slow playback** | Supported | Supported |
| **CFR conversion** | Supported | Supported |
| **Text overlay** | Supported (basic) | Supported (basic) |
| **Color space conversion / HDR→SDR tone mapping** | Supported (Reinhard) | Supported (Reinhard) |
| **10-bit pipeline (P010LE)** | Supported (VideoToolbox HW output) | Supported (Media Foundation HW output) |
| **Multi-track audio mixer** | Supported (volume/pan/mute/solo) | Supported (volume/pan/mute/solo) |

---

## BackendPolicy

| Policy | Description |
|---|---|
| `Auto` | Prefer OS-native implementations (default) |
| `NativeOnly` | Use OS-native implementations only (recommended) |
| `FfmpegOnly` | Reserved (unavailable in the current version) |

> The current build is **NativeOnly** only. FFmpeg is never linked in.

---

## Building

### macOS (Apple Silicon)

```bash
mkdir -p build/mac && cd build/mac
cmake ../.. -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build . --parallel
ctest --output-on-failure
```

### Windows (MSVC 2022)

```cmd
platform\windows\build_windows.bat Release
```

Or manually:

```cmd
mkdir build\windows && cd build\windows
cmake ..\.. -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_BUILD_TYPE=Release -DPBVE_BUILD_SHARED=ON -DPBVE_BUILD_TESTS=ON
cmake --build . --config Release --parallel
ctest -C Release --output-on-failure
```

---

## Usage

### Basics: open a video and decode it

```cpp
#include <pbVideoEngine/pbVideoEngine.h>

pbve::pbVideoEngine engine;

// Log callback
engine.setLogCallback([](pbve::LogLevel lv, const std::string& msg) {
    std::cout << msg << std::endl;
});

if (engine.open("/path/to/video.mp4")) {
    auto info = engine.getStreamInfo();
    std::cout << "Duration: " << info.durationSec << "s\n";
    std::cout << "HW Accel: " << (int)engine.getActiveHwAccel() << "\n";

    while (true) {
        auto frame = engine.decodeNextFrame();
        if (!frame.isValid()) break;
        // Use frame.pts, frame.data, frame.width, frame.height to render, etc.
    }
    engine.close();
}
```

### Export: cut 0–10 seconds as H.264 + AAC

```cpp
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
profile.audio.bitrate = 192000;

const auto& vs = engine.getStreamInfo().videoStreams[0];
engine.exportRange(
    0,
    pbve::secondsToPts(10.0, vs.timeBase),
    profile,
    [](double p) { std::cout << "Progress: " << p * 100 << "%\n"; });
```

### Cancelling an export in progress

`ExportProfile::cancelRequested` accepts a `std::atomic<bool>*` owned by the caller.
Setting it to `true` from another thread (e.g. a UI "Cancel" button) makes `exportRange()` /
`exportTimeline()` check the flag at frame granularity and abort safely — without finalizing
the output (no `moov`/box finalize step runs) — as soon as it observes `true`. The call then
returns `false` and `getLastError()` reports `PbveError::ExportCancelled`, letting you tell a
cancellation apart from an actual failure. Leaving the field at its default `nullptr` disables
this behavior entirely, so existing code keeps working unchanged (fully backward compatible).
Deleting any partial output file is the caller's responsibility, and the caller must keep the
`std::atomic<bool>` alive for the full duration of the export call.

```cpp
#include <atomic>
#include <cstdio>
#include <thread>

std::atomic<bool> cancelFlag{false};

pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
profile.cancelRequested = &cancelFlag;  // leave nullptr to keep the export non-cancellable

// Request cancellation from another thread (e.g. when the user clicks "Cancel" in the UI)
std::thread cancelButtonThread([&] {
    // ... wait for the user's cancel action ...
    cancelFlag.store(true);
});

bool ok = engine.exportRange(0, pbve::secondsToPts(60.0, vs.timeBase), profile);
if (!ok && engine.getLastError() == pbve::PbveError::ExportCancelled) {
    std::cout << "Export was cancelled by the user\n";
    std::remove(profile.outputPath.c_str());  // clean up the partial output, if any
}
cancelButtonThread.join();
```

The same `profile.cancelRequested` flag also cancels `exportTimeline()` / `exportTimelineRange()`.

### Export a range of an edit timeline (multiple sources, gaps rendered black)

`exportTimelineRange()` renders `[startPts, endPts)` of an `EditTimeline` into one video.
It walks the range at the output frame rate and, for every output frame, places the frame of
the front-most clip (highest track `zOrder`) at that time. Clips may come from different source
files, and **times where no clip is present are encoded as black frames**. The engine does not
need a file of its own to be open — each source is opened internally.

- **Resolution**: `profile.video.width/height`; `0` uses the source size of the first clip in the
  range. Sources of a different size are scaled to fit (aspect ratio kept, borders black).
- **Frame rate**: `profile.video.frameRate`; unset uses the source rate of the first clip.
- **Audio**: `profile.externalAudioData`, treated as starting at the beginning of the range
  (no audio when empty).
- **Cuts**: an IDR keyframe is forced whenever the displayed clip changes (including into and out
  of black), so no ghost of the previous shot remains after a cut.

```cpp
pbve::EditTimeline tl;
const pbve::TimeBase tb{1, 1000000};           // microseconds
tl.setTimeBase(tb);
const pbve::TrackId v1 = tl.addTrack("V1");

pbve::Clip a;
a.source.filePath = "a.mp4";
a.source.videoStreamIndex = 0;
a.timeBase = tb;
a.timelineStartPts = 500000;                   // placed at 0.5 s
a.sourceInPts = 1000000;                        // uses a.mp4 from 1.0 s ...
a.sourceOutPts = 3000000;                       // ... to 3.0 s
tl.addClip(v1, a);
// add more clips (other files) the same way ...

pbve::ExportProfile profile;
profile.outputPath = "out.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.video.frameRate = {30, 1};

pbve::pbVideoEngine engine;
engine.exportTimelineRange(tl, 0, 6500000, profile);  // 0 s – 6.5 s, black where empty
```

- **Opacity / fades**: a clip's opacity (`Clip::opacity`, or `ClipProperty::Opacity` keyframes
  evaluated at each frame) is applied against black, so keyframes going 0→1 fade in from black
  and 1→0 fade out to black.
- **Overlays (captions, logos)**: set `profile.overlayProvider`. It is called for every output
  frame with the timeline time and output size; fill an `OverlayImage` (RGBA, straight alpha, with
  its top-left position) and return `true` to alpha-blend it on top of the frame. Overlays are
  drawn after clip compositing and fades, and also on black stretches.

```cpp
profile.overlayProvider = [](double t, int w, int h, pbve::OverlayImage& out) {
    if (t < 1.0 || t >= 3.0) return false;          // show between 1 s and 3 s
    out.x = w / 4; out.y = h * 3 / 4;
    out.width = w / 2; out.height = h / 10;
    out.rgba.assign(static_cast<size_t>(out.width) * out.height * 4, 0);
    for (size_t i = 0; i < out.rgba.size(); i += 4) {  // semi-transparent white bar
        out.rgba[i] = out.rgba[i + 1] = out.rgba[i + 2] = 255;
        out.rgba[i + 3] = 128;
    }
    return true;
};
```

`exportTimeline()` does the same over the span covered by all non-muted clips.

On Windows, quality-based encoding (`video.bitrate = 0`, `video.crf`) now really uses the Media
Foundation quality rate-control mode (CRF mapped to `AVEncCommonQuality`), with an average bitrate
estimated from resolution, frame rate and CRF as a fallback for encoders without that mode. It
previously always encoded at 4 Mbps, which made fades lag and left afterimages after cuts.
Accurate seeks near the end of a file (`seekToPtsAccurate`) now drain every frame the decoder is
still holding, so they no longer return an earlier frame.
`VideoEncoder::forceKeyframeAtPts()` now really requests an IDR from the OS encoder
(Media Foundation: `CODECAPI_AVEncVideoForceKeyFrame`) for the frame with that PTS.

### macOS-only: export as ProRes HQ

```cpp
pbve::ExportProfile profile;
profile.outputPath = "/tmp/output.mov";
profile.video.codec = pbve::VideoCodec::ProRes;
profile.video.proResProfile = pbve::ProResProfile::HQ;
profile.audio.codec = pbve::AudioCodec::PCM_S16LE;  // WAV-style audio
engine.exportRangeSeconds(0.0, 30.0, profile);
```

### Windows-only: decode WMV3 / VC-1 files

On Windows, WMV3 (Windows Media Video 9) and VC-1 input files can be decoded through Media Foundation MFTs.
The engine automatically picks an available decoder via `MFTEnumEx`.

```cpp
// Windows: decode a WMV3 (.wmv) file and transcode it to H.264
pbve::pbVideoEngine engine;
engine.open("C:/path/to/video.wmv");  // WMV3 or VC-1 is detected automatically

auto info = engine.getStreamInfo();
std::cout << "Codec: " << info.videoStreams[0].codecName << "\n";  // e.g. "wmv3"

pbve::ExportProfile profile;
profile.outputPath = "C:/output/converted.mp4";
profile.video.codec = pbve::VideoCodec::H264;
profile.audio.codec = pbve::AudioCodec::AAC;
engine.exportRangeSeconds(0.0, info.durationSec, profile);
```

### Controlling HW/SW fallback

```cpp
// Force HW use (treat HW failure as an error)
pbve::ExportProfile profile;
profile.video.preferredHwAccel = pbve::HwAccelType::D3D11VA;  // Windows: prefer HW
profile.video.allowHwFallback  = false;  // do not fall back to SW on HW failure
profile.outputPath = "/tmp/output.mp4";
profile.video.codec = pbve::VideoCodec::H264;
engine.exportRangeSeconds(0.0, 10.0, profile);

// Explicitly specify the decoder's HW/SW priority order (low-level API)
pbve::VideoDecoder decoder;
std::vector<pbve::HwAccelType> priority = {
    pbve::HwAccelType::VideoToolbox,  // macOS: prefer HW
    pbve::HwAccelType::None           // fall back to SW on failure
};
decoder.init(info.videoStreams[0], &hwAccelMgr, priority);
```

### Thumbnail generation

```cpp
auto thumb = engine.generateThumbnailAtSeconds(5.0, 320, 180);
// thumb.rgbaData: RGBA 8-bit pixel data (320 x 180)
```

---

## Design Principles

| Principle | Description |
|---|---|
| **No frame-number bookkeeping** | All timeline operations use PTS + time_base |
| **Audio master clock** | Video follows the audio PTS to determine display timing |
| **HW-first, automatic SW fallback** | `VideoEncodeSettings::allowHwFallback = true` by default. Falls back to SW automatically on HW init failure |
| **PImpl pattern** | Public headers do not expose implementation details (ABI stability) |
| **Zero FFmpeg** | Only OS APIs are used. No obligation to distribute extra binaries |

---

## Project Layout

```
pbVideoEngine/
├── include/pbVideoEngine/        # Public headers (installed)
│   ├── pbVideoEngine.h           # Main API (shared across Mac/Win)
│   ├── Types.h                   # Common type definitions
│   ├── NativeCodecProvider.h     # OS-native provider abstraction
│   ├── SeekPlanner.h
│   └── HwAccelManager.h
├── src/
│   ├── core/                     # Engine core / Demuxer
│   ├── codec/                    # Encoder / Decoder / Muxer / NativeCodecProvider
│   ├── audio/                    # AudioProcessor
│   ├── filter/                   # FilterGraph (CFR conversion / slow playback)
│   ├── timeline/                 # TimelineController / SeekPlanner / FrameCache
│   ├── hwaccel/                  # HwAccelManager
│   └── providers/
│       ├── mac/                  # macOS: VideoToolboxProvider.cpp
│       └── win/                  # Windows: MediaFoundationProvider.cpp, WinUtils.cpp
├── platform/
│   ├── mac/                      # PlatformMac.cmake
│   └── windows/                  # PlatformWindows.cmake + build_windows.bat
├── build/
│   ├── mac/                      # macOS build output (not under git)
│   └── windows/                  # Windows build output (not under git)
├── docs/
│   ├── API_Reference.md
│   ├── DesignDocument.md
│   └── LibraryComparison.md
└── tests/
    ├── test_basic.cpp
    └── test_seek_regression.cpp
```


---

## DAW / Editing Engine Features

### Phase 1: DAW-focused API

| Feature | API | Description |
|---|---|---|
| Sample-level timeline | `getTotalSamples()` / `ptsToSample()` / `sampleToPts()` | Sample-accurate timeline operations |
| Sample-level decoding | `decodeAudioAtSample()` / `seekToSample()` | Instant access to a specific sample position |
| Sync-accuracy control | `setSyncTolerance()` / `getSyncTolerance()` | Adjustable AV sync tolerance (default 5ms) |
| Scrub optimization | `setPreloadAheadFrames()` / `setPreloadBehindFrames()` | Read-ahead cache for forward/backward scrubbing |
| Non-blocking frame retrieval | `peekFrame()` | Zero-latency retrieval on a cache hit |
| WSOLA time-stretch | `setAudioTimeStretch(ratio, preservePitch)` | Variable-speed playback with optional pitch preservation |
| Video offset correction | `setVideoOffsetSamples()` / `getVideoOffsetSamples()` | Sample-accurate AV correction relative to audio |

### Phase 2: Premiere-class editing engine

| Feature | API / Class | Description |
|---|---|---|
| Multi-track edit timeline | `EditTimeline` — `addTrack()` / `addClip()` / `trimClipIn()` / `splitClip()` | Track/Clip CRUD, trimming, splitting |
| CPU compositor | `CompositorEngine` — `composite()` / `applyTransition()` | 8 blend modes, cross-fade and other transitions |
| Keyframe animation | `KeyframeEngine` — `addKeyframe()` / `evaluate()` | Linear / Bezier / Hold / EaseIn / EaseOut |
| Undo/Redo | `EditHistory` — `undo()` / `redo()` | Operation history management via the Command pattern |
| FCPXML/EDL export | `exportFcpXml()` / `exportEdl()` | FCPXML v1.10 / CMX3600 EDL formats |
| Timeline export | `exportTimeline()` / `exportTimelineRange()` | Composites clips from multiple sources into one H.264/HEVC + AAC file; empty time is black |
| Proxy media | `registerProxyMedia()` / `setUseProxyMedia()` | Improves edit responsiveness using low-resolution proxies |

---

## Documentation

- [`docs/API_Reference.md`](docs/API_Reference.md) — Detailed API reference
- [`docs/DesignDocument.md`](docs/DesignDocument.md) — Design document (detailed design / architecture)
- [`docs/LibraryComparison.md`](docs/LibraryComparison.md) — Backend library comparison table

---

## Known Limitations

- **VP9 / AV1, etc.**: unsupported in the NativeOnly configuration
- **More than 60 audio channels**: untested
- **Text overlay**: full drawtext-style positioning is not supported
- **Windows ProRes**: Media Foundation does not support ProRes (macOS only)

---

## License

Because this library uses only OS-native APIs, it bundles no FFmpeg or other third-party libraries.
Embedding it in a commercial product carries no additional license obligations.

---

## About Codec Patents

pbVideoEngine does not embed any codec implementations; it only calls into the OS's built-in codec
implementations (macOS: VideoToolbox / Windows: Media Foundation).

| Platform | Codec implementation used | Patent license |
|------|------|------|
| macOS | Apple VideoToolbox | Covered by the macOS/iOS license agreement |
| Windows | Microsoft Media Foundation | Covered by the Windows license agreement |

Patent licensing for H.264 / HEVC / AAC, etc. is governed by each OS vendor's license terms.
Consult your legal department before embedding this into a commercial product.
