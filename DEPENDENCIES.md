# Dependencies

`quirewise-hevc` is self-contained.

## Runtime dependencies

| Dependency | Version | Notes |
|---|---|---|
| C11 standard library (`<stdint.h>`, `<stddef.h>`, `<stdlib.h>`, `<string.h>`) | ISO/IEC 9899:2011 | Only libc is required. No third-party library, no network, no filesystem, no threading. |

The shared library links only the C runtime; the static library links nothing
beyond libc. No Quirewise Image, HEIF, PDF, SDK, CLI or local-only internal
material or design notes are used at build time or runtime.

## Build-time tools

| Tool | Minimum | Notes |
|---|---|---|
| CMake | 3.18 | Build, install and CMake package generation |
| C11 compiler | GCC 15.2 / MSVC 2022 (CI) / Zig CC 0.17.1 | Tested locally with GCC 15.2 (MinGW-w64), CMake 3.29 and Zig CC 0.17.1 |
| Python | 3.8 | Optional: `tools/sha256sums.py` for release checksums; tests are pure C |

## Test fixtures

`tests/data/` contains small binary fixtures:

- `known/*.hevc` — raw Annex-B HEVC streams extracted from the existing
  Quirewise Image HEIC fixtures (which were produced by libheif's `heif-enc`
  with the x265 backend from synthetic gradients/plasma patterns), plus
  x265/libx265 streams generated locally by `tools/make_fixtures.py` from
  deterministic synthetic patterns. Provenance and SHA-256 values are in
  `tests/data/SOURCES.md` and `tests/data/SHA256SUMS`.
- `negative/` — truncated/corrupt/unsupported variants derived from the
  fixtures (or synthetic header bitstreams) for negative tests.

The fixtures are data only; they are not linked into the library and no
third-party code or tables are included in the product.

## Included standard tables

The transform bases, CABAC LPS/state-transition tables, context
initialisation tables, intra prediction angle tables and scan/context
derivation rules are constants of the ITU-T H.265 specification
(ISO/IEC 23008-2). The original first-party Quirewise HEVC implementation
(commit `96f97aa` of `quirewise-image`) is the source of the migrated decoder
code; see `README.md` and `docs/PROVENANCE.md`.
