# quirewise-hevc

Standalone HEVC (H.265) 8-bit intra-frame codec for Quirewise: a pure C11
library with a public C API, built-in encoder and decoder, Annex-B stream
parsing, static and shared libraries, an installable CMake package and
reproducible tests. It is self-contained: no third-party runtime dependency
and no dependency on Quirewise Image, HEIF, PDF, the SDK, the CLI or local-only
internal material or design notes.

- Version: **0.1.0** · ABI: **1**
- License: Apache-2.0 (see [LICENSE](LICENSE))
- Dependencies: [DEPENDENCIES.md](DEPENDENCIES.md) (C11 libc only)

## Scope

| Direction | Supported in 0.1.0 |
|---|---|
| Probe / stream parse | Annex-B VPS/SPS/PPS/slice headers; 8-bit 4:2:0 intra pictures; single slice per picture; WPP entry points; conformance window; SAO/deblocking flags; profile/level/size/bit-depth/chroma reporting; rejects malformed, truncated and unsupported input with distinct status codes |
| Decode | HEVC Main-compatible 8-bit 4:2:0 **intra** pictures: 16/32/64 CTBs, 8x8 minimum coding blocks, intra NxN/2Nx2N, 4x4–32x32 transforms (DCT and 4x4 luma DST), CABAC, sign data hiding, per-CU QP deltas, deblocking, SAO, WPP; output planar YUV420 or packed RGB24 (BT.601 limited range) |
| Encode | Real 8-bit 4:2:0 intra frame encoding: Main profile, VPS+SPS+PPS+IDR_W_RADL slice, 16x16 CTBs split to 8x8 CUs, 2Nx2N intra modes chosen by SAD over 9 candidates, DM chroma, 8x8 luma / 4x4 chroma DCT+quantisation, CABAC; QP 0–51; closed-loop reconstruction; YUV420 or RGB24 input |
| Not supported | 10/12-bit, 4:2:2, 4:4:4, monochrome, inter P/B slices, multiple slices per picture, multiple pictures per stream, tiles, dependent slice segments, PCM, transform skip, constrained intra prediction, transquant bypass, scaling lists, range/SCC extensions, VUI interpretation, HEIF containers |

Error classification: a **well-formed** stream that uses a feature outside
the supported subset returns `QWHEVC_ERR_UNSUPPORTED` (for example valid
10/12-bit, 4:2:2, 4:4:4 or monochrome x265 streams, P/B slices, or multiple
pictures); structurally malformed data returns `QWHEVC_ERR_INVALID_DATA`;
a stream that ends before the required data is complete returns
`QWHEVC_ERR_TRUNCATED`; limit breaches return `QWHEVC_ERR_RESOURCE`.
The decoder never turns an unsupported-but-valid feature into a malformed
data error, and never silently decodes a different subset.

## Public API

Header: `include/quirewise/hevc/hevc.h` (the only header needed by consumers).

| Function / type | Purpose |
|---|---|
| `qwhevc_version_string/number`, `qwhevc_abi_version`, `qwhevc_status_string` | Library identity and error text |
| `qwhevc_probe(data, size)` | Cheap Annex-B HEVC probe (1/0) |
| `qwhevc_parse_stream(data, size, &info)` | Parse and validate stream structure and the supported subset |
| `qwhevc_decode(data, size, options, &frame)` | Decode the single intra picture to planar YUV420 |
| `qwhevc_decode_rgb24(data, size, options, &image)` | Decode and convert to packed RGB24 |
| `qwhevc_frame_to_rgb24(frame, matrix, &image)` | Convert an already decoded frame (BT.601 limited range) |
| `qwhevc_encode_yuv420(image, options, &out, &out_size)` | Encode an 8-bit 4:2:0 frame to an Annex-B stream |
| `qwhevc_encode_rgb24(view, options, &out, &out_size)` | Convert packed RGB24 (BT.601 limited) and encode |
| `qwhevc_frame_free`, `qwhevc_rgb_image_free`, `qwhevc_free` | Release library-allocated memory |

`QwHevcDecodeOptions` (optional) accepts `max_dimension` (default 8192,
maximum 16384) and `max_pixels` (default 64M, maximum 256M); `struct_size`
must equal `sizeof(QwHevcDecodeOptions)` when a non-NULL options pointer is
passed. `QwHevcEncodeOptions.qp` is in `[0, 51]` (default 26).

Memory ownership is explicit: every buffer returned by the library is freed
only with the matching free function; failed calls leave output structures
empty/zeroed and clear `*out_data`/`*out_size`; freeing a zeroed structure or
passing `NULL` is safe. See the header comments for the complete contract.

### Encoder output

`qwhevc_encode_yuv420` / `qwhevc_encode_rgb24` return a newly allocated
Annex-B stream containing, in order: VPS (NAL 32), SPS (NAL 33), PPS (NAL
34), IDR_W_RADL slice (NAL 19). The stream is self-contained and can be
written to a `.hevc` file and decoded by standard HEVC decoders. Coded
dimensions are rounded up to a multiple of 8 and a conformance window crops
to the requested even display dimensions (e.g. 130x66 → coded 136x72).
Deblocking and SAO are disabled in encoder output for deterministic
closed-loop reconstruction; the decoder still supports streams that use
them.

## Standard coverage

Decoded syntax and tools (H.265 / ISO/IEC 23008-2):

- NAL unit types: VPS (32), SPS (33), PPS (34), IDR_W_RADL (19), IDR_N_LP
  (20); AUD/EOS/EOB/filler/SEI are skipped.
- Parameter sets: full fields needed for reconstruction, including profile
  tier level, conformance window, bit depths, chroma format, coding/transform
  block sizes, transform hierarchy, SAO/PCM flags, RPS (non-inter-predicted),
  long-term reference flags, temporal MVP and strong intra smoothing.
- Slice header: first slice segment, slice type I, SAO flags, QP delta,
  deblocking override/default handling, loop-filter-across-slices flag
  (including the `!slice_deblocking_filter_disabled_flag` condition), WPP
  entry-point offsets, slice header extension skip, byte alignment.
- Coding tools: CTB quadtree, 2Nx2N/NxN intra partition, luma MPM/rem mode
  derivation (incl. the above-CTB candidate rule), DM chroma mode, transform
  tree and CBF flags, residual coding (last significant prefix/suffix, CSBF,
  significance contexts, greater1/greater2, signs, Golomb-Rice remainders),
  dequantisation, inverse DCT/DST, intra reference smoothing and filtering,
  deblocking (luma/chroma), SAO (band offset and edge offset), WPP context
  synchronisation.
- Encoder subset: VPS/SPS/PPS/IDR I-slice, 16x16 CTBs, 8x8 CUs, 2Nx2N intra,
  9-mode SAD selection (planar, DC, horizontal, vertical and diagonals),
  DM chroma, 8x8/4x4 DCT, per-picture QP, CABAC encoder with E1/E2/E3
  interval coding.

## Capability matrix

Status labels: **tested（已实现并实测）** = implemented and exercised by an
automated test with committed fixtures; **untested（已实现未实测）** =
implemented in code but not covered by a committed fixture; **probe only
（仅探测）**; **unsupported（不支持）**; **placeholder（占位）** (none in this
release).

| Item | Status | Evidence |
|---|---|---|
| Probe: Annex-B HEVC vs non-HEVC | tested | `hevc_known`, `hevc_negative` (probe 1 on known streams; 0 on garbage/empty/HEIC container) |
| Parse: VPS/SPS/PPS/slice headers, sizes, profile/level, bit depth, chroma, SAO/WPP/deblock/entry-point flags | tested | `hevc_known` checks all 8 known fixtures; `hevc_negative` checks info fields on unsupported inputs |
| Decode: 8-bit 4:2:0 intra, 16x16 CTB | tested | `known/x265_16x16.hevc`, `heic_32x24.hevc` (YUV & RGB byte-exact vs ffmpeg references) |
| Decode: 8-bit 4:2:0 intra, CTB 32 / 64, conformance-cropped display sizes | tested | `x265_32x24`, `x265_64x48`, `x265_72x40`, `x265_34x18_crop`, `x265_130x66_crop` (byte-exact YUV/RGB) |
| Decode: WPP (5 entry points), SAO, deblocking, sign data hiding, per-CU QP delta | tested | `heic_128x96_wpp.hevc` (YUV & RGB byte-exact) |
| Decode: SAO enabled / disabled | tested | HEIC and x265 known fixtures (SAO on); `x265` streams with `no-deblock=1` (SAO on) |
| Decode: deblocking disabled stream flag | tested | `x265_*` known fixtures (PPS disabled flag honoured; byte-exact) |
| Decode: deblocking-enabled x265 streams (CTB 32/64, TU > 16) | known limitation | small rounding differences vs ffmpeg (max 2–3 per sample) observed on x265 default streams; HEIC fixtures with CTB 16 match exactly; not in automated fixture set (see Known limitations) |
| Decode: RGB24 BT.601 limited-range conversion | tested | 8 known fixtures byte-exact vs ffmpeg RGB24; manual grey/black/white vectors in `hevc_api` |
| Decode: 4:2:0 with odd/even dimensions, conformance window | tested | known crop fixtures + encoder boundary round trips (10x10, 18x10, 34x18, 66x130, 130x66) |
| Decode: 10-bit (Main10) | unsupported (rejected) | `unsupported_10bit.hevc` and default-settings `unsupported_10bit_main.hevc` (ffmpeg-decodable) → `UNSUPPORTED`; info reports 10-bit |
| Decode: 12-bit (Main12) | unsupported (rejected) | `unsupported_12bit.hevc` (valid x265 stream) → `UNSUPPORTED`; info reports 12-bit |
| Decode: 4:4:4 | unsupported (rejected) | `unsupported_444.hevc`, `unsupported_444_main.hevc`, `unsupported_444_wpp.hevc` (valid x265 Main 4:4:4 streams; the WPP variant has 3 entry points) → `UNSUPPORTED`; info reports chroma 3 |
| Decode: 4:2:2 | unsupported (rejected) | `unsupported_422.hevc` (valid x265 Main 4:2:2 stream) → `UNSUPPORTED`; info reports chroma 2 |
| Decode: monochrome | unsupported (rejected) | `unsupported_monochrome.hevc` (valid x265 monochrome stream) → `UNSUPPORTED`; info reports chroma 0 |
| Inter P/B slices, multiple slices/pictures | unsupported (rejected) | `unsupported_p_slice.hevc` (slice type 1), `unsupported_two_pictures.hevc` (slice count 2) |
| Tiles, dependent slice segments, PCM, transform skip, constrained intra, transquant bypass, scaling lists, range/SCC extensions | unsupported (validation rejects; no dedicated fixture) | code paths in `hevc_stream.c` / `hevc_headers.c`; untested |
| Encode: 8-bit 4:2:0 intra frame | tested | `hevc_roundtrip` encoder snapshots (`enc_32x24_q26`, `enc_72x40_q26`: output decodes identically with ffmpeg) |
| Encode: boundaries and QPs | tested | `hevc_roundtrip` 11 sizes × QP 10/26/40 with registered PSNR/max-diff bounds; `hevc_boundary` 6 boundary sizes |
| Encode: RGB24 input | tested | `hevc_roundtrip` RGB round trips (16x16, 32x24, 72x40; PSNR ≥ 32, max diff ≤ 24) |
| Encode: Coded 8x8–8192x4320, even dimensions, level selection | tested (limits) | `hevc_roundtrip`, `hevc_boundary`; 10-bit/4:4:4/inter encoding not offered |
| Animation / multi-page | N/A | still-image codec; HEIF/container framing is the responsibility of a separate HEIF container package |
| 10/12-bit decode, inter decode, tiles decode | unsupported | see above |

## Future extension list (后续扩展清单)

This section is maintained alongside the capability matrix so that unsupported
standard features are not lost at release close-out. It is a planning list for
future releases; it does not change the 0.1.0 claims above. Priorities:
**P1** = next planned work / highest value; **P2** = medium-term;
**P3** = low priority or optional. States use the capability-matrix
vocabulary (`not supported`, `known limitation`, `implemented, untested`,
`N/A`). "Not supported" items are currently rejected by the validation layer
(or not offered by the encoder).

### Decoder and parser: H.265 standard features

| Area | Standard clause group | 0.1.0 state | Priority | Planned extension |
|---|---|---|---|---|
| Main10 / 10-bit 4:2:0 decode | SPS bit depth/chroma (7.4.3.2.1), profile/level (Annex A) | not supported (rejected; rejection fixtures `unsupported_10bit.hevc`, `unsupported_10bit_main.hevc`) | P1 | 10-bit SPS/transform/dequant path and 10-bit output (e.g. P010/YUV420P10) |
| 12-bit decode | 7.4.3.2.1, RExt profiles | not supported (rejected; `unsupported_12bit.hevc`) | P2 | 12-bit sample path after 10-bit |
| 4:2:2 decode | 7.4.3.2.1 | not supported (rejected; `unsupported_422.hevc`) | P2 | chroma-format-aware prediction/recon/deblock/SAO |
| 4:4:4 decode | 7.4.3.2.1 | not supported (rejected; `unsupported_444*.hevc`, including a WPP 4:4:4 fixture) | P2 | 4:4:4 chroma path; the existing 4:4:4 fixtures remain rejection controls |
| Monochrome decode | 7.4.3.2.1 | not supported (rejected; `unsupported_monochrome.hevc`) | P2 | luma-only reconstruction/output |
| Inter P/B slices, RPS, reference lists | RPS (7.3.7), inter prediction (8.5) | not supported (rejected) | P2 | inter decoder (motion compensation, merge/AMVP, weighted prediction, temporal MVP, long-term refs); still-image HEVC does not require it |
| Multiple slices per picture | Slice segment header (7.3.6.1) | not supported (rejected) | P1 | multi-slice IDR assembly, entry-point/slice boundary handling |
| Tiles (uniform/non-uniform), tile entry points | PPS partition syntax (7.3.2.3), slice header (7.3.6.1) | not supported (rejected) | P1 | tile grid parse, per-tile substreams, tile-boundary loop filter control |
| Dependent slice segments | 7.3.6.1 | not supported (rejected) | P2 | context/parameter inheritance across segments |
| PCM sample coding | 7.3.8.5 | not supported (rejected) | P2 | IPCM block syntax and raw-sample reconstruction |
| Transform skip (and rotation) | Transform unit syntax (7.3.8.11), transform process (8.6) | not supported (rejected) | P2 | transform-skip flag and residual reconstruction; useful for screen content |
| Constrained intra prediction | Intra prediction (8.4.4.2) | not supported (rejected) | P3 | neighbour availability restricted to intra neighbours |
| Transquant bypass / lossless coding | Transform/quantisation (8.6) | not supported (rejected) | P1 | bypass transform/quantisation for lossless still images |
| Scaling lists | PPS/SPS scaling list syntax (7.3.4 / 7.4.5) | not supported (rejected) | P3 | default/explicit scaling list application |
| AMP, weighted prediction, temporal MVP, long-term refs | Inter prediction (8.5) | not supported (inter-only tools) | P2 | with the inter decoder |
| Range extensions (RExt) | RExt tool syntax and profiles | not supported (rejected) | P2 | high bit depth and non-4:2:0 chroma; reject unknown extension flags explicitly |
| Screen Content Coding (SCC) extension | HEVC-SCC extension syntax/tools (separate profile family) | not supported (rejected) | P3 | palette, intra block copy, adaptive colour transform if in scope |
| VUI interpretation (colour/range/timing/HRD) | VUI (7.4.3.2.1 / Annex E) | not interpreted (streams with VUI decode; fields skipped) | P2 | expose colour primaries/transfer/matrix/range and validate against RGB conversion assumptions |

### Decoder quality, coverage and platform

| Area | 0.1.0 state | Priority | Planned extension |
|---|---|---|---|
| Deblocking precision on CTB 32/64 and large-TU x265 streams | known limitation (small rounding difference; see Known limitations) | P1 | align deblocking decisions/rounding with reference behaviour and add deblocking-enabled CTB32/64 fixtures |
| WPP on CTB 32/64 and other entry-point layouts | implemented, untested (WPP tested on CTB16 HEIC fixture only) | P1 | WPP fixtures for CTB 32/64; validate entry-point counts/offsets beyond rows-1 if required |
| Tiles/PCM/transform-skip/constrained-intra/transquant-bypass/scaling-list/dependent-slice rejection | implemented, untested (validation only; no committed fixtures) | P1 | dedicated rejection fixtures for each tool |
| B-slice, same-picture multi-slice and tiles/PCM/etc. rejection fixtures | not supported / untested | P2 | negative fixtures for each unsupported feature plus positive fixtures when implemented (10-bit, 12-bit, 4:2:2, 4:4:4, monochrome fixtures now exist) |
| Linux/macOS/MSVC builds and symbol visibility | unverified locally (CI workflow provided) | P1 | run remote CI and record results; check exported symbol list on ELF/DLL |
| Sanitizers, leak detection, peak memory | unverified | P1 | Linux GCC LeakSanitizer/ASan runs and peak-memory measurement |

### Encoder extensions

| Area | 0.1.0 state | Priority | Planned extension |
|---|---|---|---|
| Rate-distortion optimisation, more CU/TU sizes, richer mode search | not offered (fixed 8x8 CU, SAD mode decision, no RDO) | P1 | RDO mode/partition decision, larger CUs/TUs, better chroma modes |
| WPP/tiles, deblocking/SAO in encoder output | not offered (disabled in output) | P2 | enable/control in encoder with closed-loop reconstruction |
| 10-bit / 4:4:4 / lossless encoding | not offered | P2 | match decode extensions; lossless still-image path via transquant bypass |
| RGB colour matrices (BT.709, full-range) and RGB output options | not offered (BT.601 limited only) | P2 | matrix/range options shared by encode/decode RGB helpers |
| Rate control / target bitrate | not offered (constant QP only) | P3 | QP adaptation and rate control |
| Inter/video encoding | not offered (still-image scope) | P3 | out of current still-image scope; revisit only if product requires video |

### Out of scope for this repository

- HEIF/HEIC container framing, item properties, multiple images and derived
  images: owned by a separate HEIF container package (`quirewise-heif`), which
  calls this package's public API.
- Animation, multi-page, APNG/WebP animation, TIFF pages, PDF image
  embedding: owned by the corresponding format packages.
- Hardware acceleration, GPU paths, streaming/network I/O, rate-control
  feedback loops: outside the standalone still-image codec scope.

## Build

Requirements: CMake ≥ 3.18, a C11 compiler (tested with GCC 15.2 MinGW-w64
and Zig CC 0.17.1; CI also targets MSVC and GCC/Clang on Linux), and
optionally Python 3.8+ for checksums.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Options: `QUIREWISE_HEVC_BUILD_STATIC` (default ON),
`QUIREWISE_HEVC_BUILD_SHARED` (default ON),
`QUIREWISE_HEVC_BUILD_EXAMPLES` (default ON),
`QUIREWISE_HEVC_BUILD_TESTS` (default ON when `BUILD_TESTING`).

Build targets: `quirewise_hevc_static` (static library
`quirewise_hevc_static.lib` / `libquirewise_hevc_static.a`),
`quirewise_hevc` (shared library `quirewise_hevc.dll` /
`libquirewise_hevc.so`, ABI major 0 for 0.1.x), `quirewise_hevc_tests`,
`quirewise_hevc_example`.

## Install and consume

```powershell
$prefix = Join-Path $PWD 'install-prefix'
cmake --install build --prefix $prefix
```

Installed layout:

```
bin/quirewise_hevc.dll            (shared library; MSVC name; MinGW uses bin/libquirewise_hevc.dll; Linux uses lib/libquirewise_hevc.so*)
lib/quirewise_hevc.lib            (MSVC import library; MinGW lib/libquirewise_hevc.dll.a; Linux .so symlink)
lib/quirewise_hevc_static.lib     (MSVC static library; MinGW/Linux lib/libquirewise_hevc_static.a)
include/quirewise/hevc/hevc.h     (public header)
lib/cmake/quirewise-hevc/quirewise-hevc-config.cmake
lib/cmake/quirewise-hevc/quirewise-hevc-targets.cmake
share/quirewise-hevc/{README.md,LICENSE,DEPENDENCIES.md,PROVENANCE.md,examples/}
```

A downstream project only needs the installed header and package:

```cmake
find_package(quirewise-hevc CONFIG REQUIRED)
add_executable(my_app main.c)
target_link_libraries(my_app PRIVATE Quirewise::HevcStatic)  # or Quirewise::Hevc
```

`Quirewise::HevcStatic` propagates `QWHEVC_STATIC` on Windows; manual static
linking must define `QWHEVC_STATIC` before including the header. The minimal
consumer in `tests/consumer/` is used to verify clean installs for both link
modes:

```powershell
$prefix = Join-Path $PWD 'install-prefix'
cmake -S tests/consumer -B build-consumer-static -G Ninja `
  -DCMAKE_PREFIX_PATH="$prefix" -DQWHEVC_CONSUMER_TARGET=Quirewise::HevcStatic
cmake --build build-consumer-static
.\build-consumer-static\qwhevc_consumer.exe
```

The example in `examples/example_decode.c` can be built directly or installed
under `share/quirewise-hevc/examples/`; run it with no arguments for an
in-memory encode/parse/decode demo, or pass a `.hevc` path.

## Tests and fixtures

`tests/test_hevc.c` is a dependency-free C test program with five groups
registered in CTest:

| Group | Content |
|---|---|
| `hevc_known` | 8 independent known streams (2 HEIC/libheif-x265, 6 ffmpeg/x265 boundary/CTB/crop streams): probe, parse metadata, byte-exact YUV420 and RGB24 against committed independent references |
| `hevc_roundtrip` | Encoder snapshots vs ffmpeg decodes; 11 sizes × QP 10/26/40 with PSNR/max-diff bounds; RGB encode round trips; determinism |
| `hevc_boundary` | Minimum/boundary sizes and conformance crop; decode resource limits; encode argument validation |
| `hevc_negative` | Corrupt/truncated/missing parameter sets, bad NAL/slice header, garbage/container/empty input, valid 10/12-bit, 4:2:2, 4:4:4 (incl. WPP) and monochrome streams rejected as `UNSUPPORTED`, P-slice/two-picture rejection; API misuse and error-clearing contracts |
| `hevc_api` | Version/ABI, status strings, init/free idempotence, option validation, manual BT.601 vectors, padded source strides, RGB argument validation |

Run one group: `build/bin/quirewise_hevc_tests <group> tests/data`.
Fixture provenance is documented in [tests/data/SOURCES.md](tests/data/SOURCES.md);
hashes are in [tests/data/SHA256SUMS](tests/data/SHA256SUMS). Tests do not
invoke ffmpeg or any external program.

## Release checksums and tamper detection

`tools/sha256sums.py` generates and verifies a `SHA256SUMS` manifest for an
installed release tree (`sha256sum -c`-compatible format, standard library
only):

```powershell
$prefix = Join-Path $PWD 'install-prefix'
python tools/sha256sums.py generate $prefix
python tools/sha256sums.py verify   $prefix
```

`verify` exits 0 only when every listed file is present with the recorded
hash; a modified/missing file produces a nonzero exit and a diagnostic.

## Release packaging (six artifact classes)

`tools/make_release.py` builds, tests, installs and archives a local release
from a clean Git checkout (it uses `git archive HEAD` for the source archive).
It produces the six release classes:

```powershell
python tools/make_release.py build --work release-work --dist dist `
  --generator Ninja --cc gcc
python tools/make_release.py verify --dist dist   # non-zero on tamper/missing
```

| Class | Files (per platform tag, e.g. `windows-x64`) | Contents |
|---|---|---|
| Source archive | `quirewise-hevc-<ver>-src.tar.gz` / `.zip` | tracked source, tests, fixtures, tools, docs, CMake and CI files (no untracked/ignored files, no `__pycache__`/`.pyc`) |
| Static archive | `quirewise-hevc-<ver>-<platform>-static.tar.gz` / `.zip` | complete static install prefix: `include/`, `lib/libquirewise_hevc_static.*`, `lib/cmake/quirewise-hevc/`, `share/quirewise-hevc/`, prefix `SHA256SUMS` |
| Shared archive | `quirewise-hevc-<ver>-<platform>-shared.tar.gz` / `.zip` | complete shared install prefix: `include/`, runtime + import libraries, `lib/cmake/quirewise-hevc/`, `share/quirewise-hevc/`, prefix `SHA256SUMS` |
| Public headers | `quirewise-hevc-<ver>-headers.tar.gz` / `.zip` | `include/quirewise/hevc/hevc.h` only |
| CMake package | `quirewise-hevc-<ver>-cmake.tar.gz` / `.zip` | `lib/cmake/quirewise-hevc/*` only (config, version, targets) |
| Checksums | `SHA256SUMS` | top-level manifest for every release file (`sha256sum -c` format) |

Static and shared configurations are configured, built and tested separately
(CTest runs in both). Every `.tar.gz`/`.zip` pair is extracted and checked to
contain the same files with the same bytes. Archives use fixed timestamps and
sorted entries, installed text files are normalized to UTF-8 without BOM and
LF, and the shared library is linked without a PE build timestamp when the
active linker accepts the flag (MinGW GCC `-Wl,--no-insert-timestamp`, MSVC
`/Brepro`; CMake probes with `CheckLinkerFlag`, and linkers that reject it
such as Zig CC build without it), so rebuilding the same commit with the same
toolchain reproduces the archive bytes. The source archive is expected to
rebuild on its own; the release verification records cover checksum
verification, tamper rejection, source rebuild in an empty directory,
extraction + consumer build and header-only compile.

## CI

`.github/workflows/ci.yml` builds and tests on `ubuntu-latest` and
`windows-latest`, installs both libraries into a clean prefix, and builds and
runs the minimal consumer against the installed package in static and shared
link modes. The workflow only references files in this repository.

## Known limitations and risks

The unsupported features listed here are tracked as planned work in the
[Future extension list](#future-extension-list-后续扩展清单) above; they are not
silently accepted by this release.

- **Deblocking on x265 streams:** the migrated deblocking filter matches
  ffmpeg byte-for-byte on the HEIC fixtures (CTB 16) but shows small
  rounding differences (observed max 2–3 per sample, a few percent of
  samples) on some ffmpeg/x265 streams with deblocking enabled and CTB 32/64
  or larger transform blocks. Streams with deblocking disabled (including
  all streams produced by this encoder) and the HEIC corpus decode exactly.
  This is a pre-existing limitation of the migrated decoder; it is tracked
  for follow-up. Consumers of a separate HEIF container layer should validate
  against their fixture corpus.
- **Supported decode subset is narrow:** 8-bit 4:2:0 intra only, single
  slice/picture, no tiles/PCM/transform-skip/constrained-intra/scaling
  lists/inter. Streams outside this subset are rejected rather than decoded
  approximately. Well-formed 10-bit, 12-bit, 4:2:2, 4:4:4 (including a WPP
  4:4:4 stream) and monochrome x265 streams are committed as rejection
  fixtures and return `UNSUPPORTED`; a malformed or truncated stream is
  reported as `INVALID_DATA`/`TRUNCATED` instead.
- Encoder quality is a simple SAD mode decision with fixed 8x8 CUs and no
  RDO; it is a real conformant intra encoder but not a competitive
  rate-distortion encoder. Registered tolerances are in `hevc_roundtrip`
  (e.g. QP 26 luma PSNR ≥ 34 dB, QP 10 ≥ 48 dB, QP 40 ≥ 22 dB on the test
  patterns). Encoder reconstruction is closed-loop and deterministic.
- Deblocking and SAO are disabled by the encoder; consumers wanting smaller
  files at higher quality should decode/treat output accordingly.
- `max_dimension`/`max_pixels` defaults are conservative (8192 / 64M); decode
  beyond them returns `QWHEVC_ERR_RESOURCE` unless raised (up to 16384 /
  256M). Encoder limits are 8192x4320 and 35,651,584 luma samples (level 6.2).
- Resource/leak sanitizers are not part of the committed test suite; the
  release verification records state which checks were run locally.
- Not verified: Linux/macOS builds at delivery time (CI workflow is provided
  but remote CI was not executed), MSVC build, tiles/PCM/transform-skip
  rejection fixtures, 4:2:2/monochrome streams, 10/12-bit encode.

## Provenance

The decoder was migrated from the first-party HEVC implementation that
Quirewise Image introduced in commit `96f97aa` ("image: decode AVIF (AV1
intra), JXL lossless modular and HEIC (HEVC intra)"), split into focused
modules and extended with VPS parsing, stream validation, API, encoder, RGB
path, CMake packaging, tests and fixtures. See
[docs/PROVENANCE.md](docs/PROVENANCE.md) for the old-file → new-file and
function mapping and the license/table provenance notes. All code in this
repository is Apache-2.0-licensed Quirewise code; no external project source,
library, port or generated table was added. `tests/data/` holds only small
binary fixture data with the provenance described in
[tests/data/SOURCES.md](tests/data/SOURCES.md).
