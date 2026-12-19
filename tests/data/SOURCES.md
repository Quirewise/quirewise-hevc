# Test data provenance

All files in `tests/data/` are small binary fixtures. The SHA-256 of every
file is recorded in `tests/data/SHA256SUMS` (verified by `tools/sha256sums.py`).
The fixtures are data only; they are not embedded in the library and no
third-party code, tables or libraries are included in the product.

## 1. Known streams derived from the Quirewise Image HEIC fixtures

The two HEIC fixtures in `quirewise-image` are synthetic (a deterministic
gradient / plasma pattern, no third-party imagery). They were produced by
libheif's `heif-enc` (x265 backend) and their RGB24 references by ffmpeg; see
the Quirewise Image repository's `tools/make_codec_fixtures.py` for the
upstream generator.

| Fixture in this repo | Source HEIC (quirewise-image) | Source HEIC SHA-256 | RGB reference |
|---|---|---|---|
| `known/heic_32x24.hevc` | `tests/data/formats/heic_intra_32x24.heic` | `fc0cf6f155a8e74ac3ea044d788d43a27203a082aac743ceb550d3630abf3837` | `known/heic_32x24.rgb24` = upstream `heic_intra_32x24.heic.rgb24` (`bc63a19e10993d812b61cfb714788327116c8086d3d3da796fe1940465ef6228`) |
| `known/heic_128x96_wpp.hevc` | `tests/data/formats/heic_rows_128x96.heic` | `5c165f47e24dbb39ee4d793243dc8e06a2999804f596b5fe689afe190a4e33c6` | `known/heic_128x96_wpp.rgb24` = upstream `heic_rows_128x96.heic.rgb24` (`27b7d73b87f36d8456d8ab930255d606d3ec4cfdd4880f6529b1b008bca2c4bf`) |

The `.hevc` files are raw Annex-B streams extracted from the HEIC files:
the `hvcC` arrays (VPS/SPS/PPS NAL units, 2-byte NAL headers) followed by the
length-prefixed slice NAL unit(s) from `mdat`, each prefixed with a
`00 00 00 01` start code. The `.yuv420p` references were produced with:

```
ffmpeg -hide_banner -loglevel error -y -i <fixture>.hevc -f rawvideo -pix_fmt yuv420p <fixture>.yuv420p
```

and match the upstream RGB24 reference through this library's BT.601
limited-range conversion byte for byte.

The 128x96 stream exercises WPP (5 entry points), SAO, deblocking, sign data
hiding and per-CU QP deltas.

## 2. x265-generated streams (`known/x265_*.hevc`)

Produced with ffmpeg 7.1.1 (`libx265`) from deterministic synthetic 4:2:0
sources written by `tools/make_fixtures.py` (Y = `(x*5 + y*9 + ((x^y)&15)) & 255`,
Cb = `(x*4 + y*7 + 60) & 255`, Cr = `(x*9 + y*3 + 120) & 255`). Command:

```
ffmpeg -hide_banner -loglevel error -y -f rawvideo -pix_fmt yuv420p -s WxH \
  -i src.yuv -frames:v 1 -c:v libx265 \
  -x265-params "log-level=error:repeat-headers=1:keyint=1:min-keyint=1:scenecut=0:no-deblock=1:wpp=0" \
  -f hevc out.hevc
```

Deblocking is disabled in these streams so the reference decoder and the
migrated deblocking implementation can be compared without the pre-existing
deblocking rounding difference documented in the README. SAO remains enabled.
`known/x265_16x16.hevc` (16x16, CTB 16), `x265_32x24`, `x265_34x18_crop`
(coded 40x24, conformance window), `x265_64x48` (CTB 32), `x265_72x40`
(CTB 32), `x265_130x66_crop` (coded 136x72, conformance window, CTB 64).
Their `.yuv420p` and `.rgb24` references are ffmpeg decodes of the committed
`.hevc` streams.

## 3. Encoder reference snapshots (`known/enc_*.yuv`, `known/enc_*.rgb`)

For `enc_32x24_q26` and `enc_72x40_q26`:

- `*.src.yuv` — deterministic 4:2:0 input:
  Y = `(x*7 + y*11 + ((x*x + y*y) >> 3)) & 255`,
  Cb = `(x*5 + y*3 + 64) & 255`, Cr = `(x*3 + y*7 + 128) & 255`.
- `*.hevc` — output of `qwhevc_encode_yuv420()` at QP 26.
- `*.ffmpeg.yuv` / `*.ffmpeg.rgb` — independent ffmpeg 7.1.1 decodes of
  `*.hevc`. The test suite asserts that this library's decoder reproduces
  these bytes exactly, so encoder output is checked against an independent
  decoder at test time without requiring ffmpeg to be installed.

## 4. Negative fixtures (`negative/`)

| File | Construction | Expected |
|---|---|---|
| `corrupt_vps_reserved.hevc` | VPS RBSP reserved `0xffff` bits corrupted | parse/decode `INVALID_DATA` |
| `corrupt_sps.hevc` | SPS payload bytes corrupted | `INVALID_DATA` |
| `invalid_pps_id.hevc` | Structurally valid PPS with `pps_pic_parameter_set_id = 8` (outside supported range) | `INVALID_DATA` |
| `corrupt_pps.hevc` | PPS payload byte flipped (byte 2) | `TRUNCATED` |
| `truncated_sps.hevc` | SPS payload cut to 20 bytes | `TRUNCATED` |
| `truncated_slice.hevc` | Slice NAL payload cut to 2/3 | parse OK; decode `TRUNCATED` |
| `bad_slice_header.hevc` | Slice header byte flipped | `INVALID_DATA` |
| `missing_pps.hevc` | VPS + SPS + slice | `INVALID_DATA` |
| `missing_sps.hevc` | VPS + PPS + slice | `INVALID_DATA` |
| `bad_nal_header.hevc` | `forbidden_zero_bit` set in the VPS NAL header | `INVALID_DATA` |
| `garbage.bin` | ASCII text | probe 0; `INVALID_DATA` |
| `empty.bin` | 0 bytes | probe 0; `TRUNCATED` |
| `container_heic.bin` | copy of the upstream 561-byte HEIC container (starts with `ftyp`) | probe 0; `INVALID_DATA` |
| `unsupported_10bit.hevc` | x265 10-bit Main10 stream (32x24) | `UNSUPPORTED`; info reports 10-bit |
| `unsupported_444.hevc` | x265 4:4:4 stream (32x24) | `UNSUPPORTED`; info reports chroma 3 |
| `unsupported_10bit_main.hevc` | x265 Main10 stream (32x24, default settings) | `UNSUPPORTED`; info reports 10-bit |
| `unsupported_12bit.hevc` | x265 Main12 stream (32x24, default settings) | `UNSUPPORTED`; info reports 12-bit |
| `unsupported_422.hevc` | x265 Main 4:2:2 stream (32x24, default settings) | `UNSUPPORTED`; info reports chroma 2 |
| `unsupported_444_main.hevc` | x265 Main 4:4:4 stream (32x24, default settings; `separate_colour_plane_flag=0`) | `UNSUPPORTED`; info reports chroma 3 |
| `unsupported_444_wpp.hevc` | x265 Main 4:4:4 stream (256x256, default settings; WPP enabled, 3 entry points) | `UNSUPPORTED`; info reports chroma 3, WPP/entry points |
| `unsupported_monochrome.hevc` | x265 monochrome stream (32x24, default settings) | `UNSUPPORTED`; info reports chroma 0 |
| `unsupported_p_slice.hevc` | VPS/SPS/PPS from a 2-frame x265 stream + the P slice | `UNSUPPORTED`; slice type 1 |
| `unsupported_two_pictures.hevc` | full 2-frame x265 stream | `UNSUPPORTED`; slice count 2 |

`unsupported_10bit.hevc`, `unsupported_444.hevc` and the two-picture source
were generated with ffmpeg 7.1.1/libx265. The derived corrupt/truncated files
were produced from `x265_32x24.hevc` by deterministic byte/bit edits;
`tools/make_fixtures.py` (without running ffmpeg for these) regenerates them
and reproduces the committed bytes exactly (`make_derived_negatives`).
`container_heic.bin` is a verbatim copy of the upstream
`heic_intra_32x24.heic` (SHA-256
`fc0cf6f155a8e74ac3ea044d788d43a27203a082aac743ceb550d3630abf3837`);
pass `--heic-container` to regenerate it.

The "main"/"wpp"/"422"/"12bit"/"monochrome"/"10bit_main" streams were produced
with ffmpeg 7.1.1 + libx265 4.1 default settings (one frame; no x265-params),
using the synthetic 32x24 (or 256x256 for `unsupported_444_wpp.hevc`) sources
written by `tools/make_fixtures.py::make_valid_unsupported`; ffmpeg decodes
each of them successfully. They exist to verify the error contract: a
well-formed stream that uses a feature outside the supported subset must
return `QWHEVC_ERR_UNSUPPORTED` (not `INVALID_DATA`). `separate_colour_plane_flag`
is 0 in the 4:4:4 fixtures; the slice-header parser reads `colour_plane_id`
only when that flag is set, so both variants are parsed correctly up to
feature validation.

Tiles, PCM, transform-skip, constrained intra prediction and dependent slice
segments are rejected by the validation layer but do not have committed
fixtures; they are listed as untested in the README capability matrix.
