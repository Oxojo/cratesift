# Cratesift — Lightweight VST3 Sample Manager

Cratesift is a local-first VST3 sample manager written in C++20. It indexes 10,000–100,000+ audio files in the background, searches them in ~1 ms through an `mmap`-backed SoA index, previews samples with DAW tempo/key sync, performs non-destructive trim/fade edits, and supports native drag & drop into DAWs and samplers.

The UI is rendered with Dear ImGui directly on DirectX 11 (Windows) or Metal (macOS), without Electron/CEF.

## Features

- **Fast storage engine**
  - SQLite3 (WAL) as the source of truth for watched folders, files, manual tags and user overrides.
  - `index.bin` SoA + `mmap` runtime cache (64-byte aligned sections, lower-cased string arena).
  - Windows generation-file fallback (`index_<gen>.bin` + `index.current`) so running instances never block updates.
  - `peaks.bin`: 256 min/max pairs (512 bytes) per sample for UI waveforms.
  - Per-sample text bloom signature for fast substring filter pre-check.
- **Hybrid 3-stage classification**
  - Stage 1: path/filename dictionary, CamelCase/separator tokenization, BPM/key extraction, WAV `acid` / `smpl` / `cue` chunks, FLAC Vorbis comments, AIFF metadata.
  - Stage 2: PFFFT spectral-flux onsets, ACF BPM estimation, one-shot vs. loop heuristics, Krumhansl-Schmuckler key detection, silence trim, brightness, peaks.
  - Stage 3: log-Mel `[64, 216]` input + optional local ONNX Runtime batch inference (dynamically loaded DLL/dylib; fused `0.70 * AI + 0.30 * Stage1`). Works without the model/runtime by falling back to Stage 1/2.
  - `is_user_override` is never overwritten by background analysis.
- **Audio / DAW sync**
  - Audio thread never allocates, locks, or touches the filesystem.
  - Lock-free SPSC command and deferred-deallocation garbage queues via `moodycamel::ReaderWriterQueue`.
  - Decoder: `dr_wav` (PCM 8/16/24/32, float 32/64), `dr_flac`, `dr_mp3`, `stb_vorbis`, plus AIFF/AIFC PCM/float.
  - Streaming file decoders (no whole-file read into RAM); analysis decodes the first 10 s head capped at 2M frames while preserving the container's full duration.
  - Preview LRU cache (default 64 MB, configurable) with ±3 neighbour prefetching; preview decode capped (~125 s at 48 kHz) to protect DAW memory.
  - Tempo sync (`Off / Auto / On`) using `ProcessContext` with half/double auto-fit; clean Signalsmith Stretch or low-CPU Repitch (Hermite) mode.
  - Key sync (shortest semitone delta to project key), transport beat/bar quantized start.
  - Non-destructive trim, fade in/out, pitch (±12 st), gain (−24..+12 dB), reverse, mono, loop.
  - Offline processed 32-bit float WAV render with deterministic cache path and LRU pruning (rendered on demand only when processed D&D is requested, never eagerly on every selection).
- **UI / UX**
  - Background engine is shared across all plugin instances in the process, starts lazily only when an editor is opened, and delays the initial folder walk by 1.2 s at lowered thread priority.
  - Top bar with structured search, DAW BPM/transport display, project key, sync modes, and clickable analysis progress (pause/resume).
  - Sidebar with type filters, category tree with counts, watched folders, tags.
  - Virtualized sample list (`ImGuiListClipper`) with favorite, category badge, type, BPM, key, length, mini waveform, right-click category override.
  - Bottom waveform dock: zoom/pan, Start/End/Fade handles, Auto-Trim Silence, transport controls and native D&D grips.
  - Keyboard: `↑/↓` select+preview, `Space` play/stop, `Enter`/`R` retrigger, `F` favorite, `Ctrl+F` search focus, `Esc` clear.
  - Native outbound D&D: Windows OLE `IDataObject` (`CF_HDROP`) / macOS `NSDraggingSession`. `Shift+Drag` uses the processed WAV when ready.
  - Project state (`getState`/`setState`) keeps trim/sync/project key/last selected sample/window size per DAW project; global `settings.json` holds cache/ONNX settings.
- **Platform integration**
  - Folder picker (`IFileOpenDialog` on Windows, native dialog on macOS/Linux).
  - Folder watcher: `ReadDirectoryChangesW` (Windows), FSEvents (macOS), mtime polling fallback.
  - Move/rename detection by `XXH3_64bits(first 64 KiB + size)` preserves IDs, favorites and tags.

## Repository layout

```text
cratesift/
├── CMakeLists.txt
├── cmake/
│   ├── CompilerWarnings.cmake
│   └── Dependencies.cmake          # FetchContent for all third-party libraries
├── core/                           # Plugin-independent static library (libsm_core)
│   ├── common/                     # types, paths, XXH3 helpers, settings.json, music utils
│   ├── index/                      # SQLite DB, index.bin builder, mmap store, search engine
│   ├── audio/                      # decoder, AudioBuffer, preview cache, playback engine, offline renderer
│   ├── analysis/                   # taxonomy, Stage 1/2/3, worker pool / analysis engine
│   └── platform/                   # file watcher, native D&D, folder dialog
├── ui/                             # Dear ImGui 3-pane + waveform dock, DX11/Metal renderers
├── plugin_vst3/                    # VST3 processor, controller, IPlugView, messages, factory
├── tests/                          # core tests, 100k benchmark, host GUI integration test
└── third_party/                    # vendored SQLite amalgamation + ONNX Runtime C API headers
```

## Build

### Requirements

- CMake **3.24+** (tested with 4.5.1)
- Ninja (recommended) or Visual Studio generator
- C++20 compiler:
  - **Windows**: MinGW-w64 GCC 15.2 (tested) or MSVC 2022. When building with MinGW, `cmake/Dependencies.cmake` automatically applies a small idempotent patch to VST3 SDK's `alignedalloc.h` for `_aligned_malloc`.
  - **macOS**: Apple Clang / Xcode (Metal renderer path; not verified in this environment)
- Python 3 (only used by some FetchContent/VST3 SDK helper steps if needed)

All libraries are fetched by CMake `FetchContent`:

- Steinberg VST3 SDK 3.8.1 (`base`, `cmake`, `pluginterfaces`, `public.sdk` submodules)
- Dear ImGui (commit `8dde375683cea5269785c31aa8f9e506f4ecce1d`)
- dr_libs, stb (`stb_vorbis.c`)
- Signalsmith Stretch + Signalsmith Linear
- PFFFT (maintained fork `marton78/pffft`)
- xxHash
- moodycamel::ReaderWriterQueue
- SQLite3 amalgamation (vendored in `third_party/sqlite`)
- ONNX Runtime C API header (vendored in `third_party/onnxruntime/include`; runtime binary is optional and loaded dynamically)

### Windows (MinGW + Ninja)

```powershell
cmake -S . -B build -G Ninja `
  -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ `
  -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

The plugin bundle is produced at:

```text
build/VST3/Cratesift.vst3/Contents/x86_64-win/cratesift.vst3
```

Copy the whole `build/VST3/Cratesift.vst3` folder to `C:\Program Files\Common Files\VST3\` (or your user VST3 folder) and rescan plugins in your DAW.

The MinGW build statically links the GCC/Clang runtime, so the DLL has no non-system runtime dependencies (verified with `objdump -p`: only standard Windows DLLs).

### Windows (MSVC)

```powershell
cmake -S . -B build-vs -G "Visual Studio 17 2022" -A x64
cmake --build build-vs --config Release -j
```

### Offline / local dependency builds

Every FetchContent dependency can be redirected with standard CMake variables:

```powershell
cmake -S . -B build -G Ninja `
  -DFETCHCONTENT_SOURCE_DIR_VST3SDK=C:/deps/vst3sdk `
  -DFETCHCONTENT_SOURCE_DIR_IMGUI=C:/deps/imgui `
  -DFETCHCONTENT_SOURCE_DIR_DR_LIBS=C:/deps/dr_libs `
  -DFETCHCONTENT_SOURCE_DIR_STB=C:/deps/stb `
  -DFETCHCONTENT_SOURCE_DIR_SIGNALSMITH-LINEAR=C:/deps/signalsmith-linear `
  -DFETCHCONTENT_SOURCE_DIR_SIGNALSMITH-STRETCH=C:/deps/signalsmith-stretch `
  -DFETCHCONTENT_SOURCE_DIR_PFFFT=C:/deps/pffft `
  -DFETCHCONTENT_SOURCE_DIR_XXHASH=C:/deps/xxHash `
  -DFETCHCONTENT_SOURCE_DIR_READERWRITERQUEUE=C:/deps/readerwriterqueue
```

### Optional ONNX Runtime bundling

Place `onnxruntime.dll` (or `onnxruntime_directml.dll`) next to `cratesift.vst3` inside the bundle, or configure:

```powershell
cmake -S . -B build ... -DCRATESIFT_ONNX_RUNTIME="C:/path/to/onnxruntime.dll"
```

Model lookup order:

1. `onnx_model_path` / `onnx_runtime_path` in `%LOCALAPPDATA%\SampleManager\settings.json`
2. `%LOCALAPPDATA%\SampleManager\models\classifier.onnx`
3. `%LOCALAPPDATA%\SampleManager\classifier.onnx`

Expected model input: `float32 [BatchSize, 1, 64, 216]` log-Mel; output: `[BatchSize, NumClasses]` probability distribution (30 taxonomy categories in major/minor order). Without runtime/model, Stage 1/2 results are used.

## Data locations (Windows)

- `%LOCALAPPDATA%\SampleManager\library.db` — SQLite WAL source of truth
- `%LOCALAPPDATA%\SampleManager\index\index.bin` — mmap SoA runtime index
- `%LOCALAPPDATA%\SampleManager\index\peaks.bin` — 512-byte mini waveform per sample
- `%LOCALAPPDATA%\SampleManager\cache\renders\` — processed WAV render cache (LRU, default 1 GB)
- `%LOCALAPPDATA%\SampleManager\settings.json` — global settings

On macOS: `~/Library/Application Support/SampleManager` and `~/Library/Caches/SampleManager`.

## Search syntax

- `kick 808` — AND substring search (filename/path, case-insensitive)
- `-loop` — exclusion
- `bpm:120-130`, `bpm:128.5` — BPM range
- `key:Fm`, `key:C#min`, `key:Amaj` — key (scale optional)
- `type:oneshot`, `type:loop`, `type:unknown`
- `fav:1` / `fav:0`
- `cat:drums/kick`, `cat:kick`, `cat:drums`
- `catid:1025` — raw `(major << 10) | minor` category id (minor 0 matches the whole major)
- `folder:3` — watched folder id
- `dur:100-2000` — duration range in ms
- `stage:0..3`, `override:1`
- `tagbit:5`
- Quoted phrases: `"deep bass"`

## Tests & verification

Core tests, search benchmark, VST3 validator and GUI integration test:

```powershell
# Core unit tests (decode, AIFF, Stage1/2, index/search/override, playback tempo/quantize,
# offline render, analysis engine scan/rename detection)
build/tests/cratesift_tests.exe

# 100k-sample benchmark
build/tests/cratesift_bench.exe 100000

# Official VST3 SDK validator (47 tests)
cmake --build build --target validator
build/bin/validator.exe build/VST3/Cratesift.vst3

# Host-side GUI integration test: loads the real bundle, connects processor/controller,
# attaches the ImGui view to a Win32 window and pumps the message loop
build/tests/cratesift_gui_test.exe build/VST3/Cratesift.vst3
```

Measured in this environment (MinGW GCC 15.2, Release, 100k samples):

- `index.bin` build: ~40 ms; `mmap` open (with bloom signatures): ~17 ms
- Attribute filters: 0.15–0.48 ms (worst: `type:oneshot bpm:128-135 fav:1`)
- Text search: `kick` ~1.3 ms, `-loop kick` ~1.8 ms, multi-term ~3.0 ms
- VST3 validator: **47 passed, 0 failed**
- GUI host integration test: view attached and rendered >300 frames over 2 s without crash

## Performance & DAW stability tuning

The plugin is designed to stay quiet unless the editor is visible and to avoid memory spikes on large libraries:

- **Shared background engine**: all controller instances in a DAW process share one SQLite connection, one worker pool, one watcher set and one index coordinator. Loading 4 instances does not quadruple threads/scans.
- **Lazy start**: `Controller::initialize()` only registers parameters/state. The analysis engine starts when an editor view is attached; the initial rescan is delayed 1.2 s and runs on below-normal/lowest-priority threads.
- **Light default worker pool**: 2 workers by default (`settings.json` `"max_workers": 0` = auto `min(hw/4, 2)`; set 1–6 to override). Stage 3 queue is bounded to 128 tensors.
- **No whole-file decoding**: WAV/FLAC/MP3/OGG use streaming file decoders. Background analysis caps decoded frames at 2,000,000 (~42 s @ 48 kHz, still covers 10 s head at 192 kHz); total duration is read from container metadata. Preview decode is capped at 6,000,000 frames (~125 s @ 48 kHz).
- **Index rebuild throttling**: the initial open reuses an existing `index.bin` without rewriting it; full rebuilds happen only on real DB changes, debounced during heavy analysis (5 s).
- **GUI thread friendly**: `Present(0, 0)` never blocks the DAW UI thread on vsync; timer is 16 ms; rendering is skipped when the editor window is hidden/minimized; WM_TIMER/destroy messages are guarded against stale ImGui contexts.
- **Crash-safe native D&D**: OS drag sessions (`DoDragDrop` on Windows) pump a modal message loop. The drag is started only after the ImGui frame has been rendered, and a render reentrancy guard ignores WM_TIMER frames pumped during the drag, preventing recursive `ImGui::NewFrame()`/null-current-window crashes (the Ableton Live crash fixed in this revision).
- **Lifecycle safety**: editor view holds a reference to the controller; shared engine shuts down only after the last controller/view is released; pending offline render requests are coalesced.

Tune via `%LOCALAPPDATA%\SampleManager\settings.json`:

```json
{
  "preview_cache_mb": 64,
  "render_cache_mb": 1024,
  "max_workers": 0,
  "ui_scale": 1.0,
  "onnx_model_path": "",
  "onnx_runtime_path": ""
}
```

If a previous build left a large/old `index.bin` or database, it remains compatible; to reset the library delete `%LOCALAPPDATA%\SampleManager\library.db*` and the `index` folder.

## Architecture notes

- **Threads**
  1. Audio (`Processor::process`): only `PlaybackEngine::process`, atomics and lock-free queues.
  2. UI (DAW main thread): Dear ImGui, search, mmap snapshot swap, native D&D.
  3. Preview/Loader: decodes, prefetches LRU, drains deferred garbage, performs offline renders; the sole producer of audio commands.
  4. Indexer/AI workers: 2 low-priority threads by default (configurable up to 6); Stage 3 batches up to 64 tensors.
- **Real-time memory safety**: buffers retired by the audio thread are moved to a garbage queue and released on the loader thread.
- **Message flow**: UI-originated messages go to the processor on the UI thread; the preview thread never calls host connection points directly. The UI polls processor state/render results via `Cratesift.Poll`.
- **Atomic index updates**: `index.bin.tmp` → `fsync`/`MoveFileExW(MOVEFILE_REPLACE_EXISTING)`; if a mapped file prevents replacement, `index_<gen>.bin` + atomic pointer file `index.current`.

## Known limitations

- macOS Metal renderer, FSEvents watcher and `NSDraggingSession` D&D code paths are implemented and wired in CMake, but were not compiled/verified on macOS in this environment.
- Plugin binaries are not code-signed/notarized.
- Audio processing supports 32-bit float (`kSample32`) only; 64-bit processing is declined via `canProcessSampleSize`.
- ONNX Runtime binary and trained model are not bundled; the plugin runs Stage 1/2 until they are provided.
- Audio preview is mixed on top of the DAW passthrough signal (stereo/dual-mono inputs supported; 1-in→2-out works; 2-in→1-out is not offered).

## Third-party licenses

See `third_party/README.md` for details: VST3 SDK (MIT), Dear ImGui (MIT), dr_libs (Public Domain/MIT), stb_vorbis (MIT/Public Domain), Signalsmith Stretch/Linear (MIT), PFFFT (FFTPACK/BSD-style), xxHash (BSD-2-Clause), ReaderWriterQueue (Simplified BSD), SQLite (Public Domain), ONNX Runtime C API header (MIT).
