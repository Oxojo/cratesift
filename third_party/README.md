# Third-party components

## Vendored in this directory

- `sqlite/sqlite3.c`, `sqlite/sqlite3.h` — SQLite 3.50.4 amalgamation, Public Domain.
- `onnxruntime/include/onnxruntime_c_api.h`, `onnxruntime_float16.h` — ONNX Runtime 1.16.3 C API headers, MIT License (Microsoft Corporation). The runtime shared library is not bundled and is loaded dynamically at run time.

## Fetched by CMake FetchContent

| Library | Version / commit | License |
| --- | --- | --- |
| Steinberg VST3 SDK (`vst3sdk`, submodules `base`, `cmake`, `pluginterfaces`, `public.sdk`) | `v3.8.1_build_84` | MIT |
| Dear ImGui (`ocornut/imgui`) | `8dde375683cea5269785c31aa8f9e506f4ecce1d` | MIT |
| dr_libs (`mackron/dr_libs`) | `dfbebc36e7a17a0f9511798c1bd77d96f0e74413` | Public Domain / MIT |
| stb (`nothings/stb`, `stb_vorbis.c`) | `21866938dc8288aec83f31bb02e655a0d3847cd7` | MIT / Public Domain |
| Signalsmith Stretch | `88061fd4eda56a2353c5d65c74aa3f4ccf76f9da` | MIT |
| Signalsmith Linear | `0.6.6` | MIT |
| PFFFT (`marton78/pffft`) | `993f43fe6d7ed46e1d4055fee1725fccab3918f3` | FFTPACK / BSD-style |
| xxHash (`Cyan4973/xxHash`) | `2ec67caeb18ec15ae60c0853174331089acddfc0` | BSD-2-Clause |
| ReaderWriterQueue (`cameron314/readerwriterqueue`) | `07abad57d6dfb95926f29498318d566161603278` | Simplified BSD |

SQLite is vendored to keep builds deterministic and offline-friendly; all other dependencies can be overridden with `FETCHCONTENT_SOURCE_DIR_<NAME>`.
