# Provenance and migration mapping

## Source

The decoder in `quirewise-hevc` was migrated from the first-party HEVC
implementation in `quirewise-image` at commit
`2a3c34121142dd0a7f355fdda22af525e07bc408` (files introduced in
`96f97aa8b1491b764ad386438e95c48484f66310`, "image: decode AVIF (AV1 intra),
JXL lossless modular and HEIC (HEVC intra)"). That repository, like this one,
is Apache-2.0-licensed Quirewise code. Its README states the v0.9 codecs are
implemented in tree with no bundled third-party decoder; the commit adds no
third-party headers or license notices. Comments in the original files that
mention libde265/ffmpeg describe behavioural comparisons made while validating
the decoder; no libde265/ffmpeg source, library, or generated table was added
to the product. External decoders (`ffmpeg` 7.1.1) are used only offline to
produce independent reference outputs for tests and release verification; no test or
build step invokes them.

No external project source, library, port, generated table or font package
was introduced in this repository. The H.265 constant tables are specification
constants (see below). The encoder, VPS parser, stream validator, writers,
CMake packaging, tests and fixtures are new work for this package.

## File mapping

Old paths are relative to the Quirewise Image tree
`src/v03/image/src/formats/image/`; new paths are relative to the repository
root.

| Old file | New file(s) | Notes |
|---|---|---|
| `hevc_decoder.h` | `src/hevc_internal.h` | Internal types/prototypes; public types moved to `include/quirewise/hevc/hevc.h` |
| `hevc_decoder.c` | `src/hevc_bitstream.c`, `src/hevc_headers.c`, `src/hevc_headers_write.c` | Bit reader/RBSP/Annex-B split out; SPS/PPS/slice parsing extended (VPS, status codes, spec deblocking override and loop-filter conditions); writers added |
| `hevc_cabac.h`, `hevc_cabac.c` | `src/hevc_cabac.c` | Decoder migrated; `fl_bypass` now decodes fixed-length bypass as repeated one-bit bypass (semantically equivalent, removes the batch-refill corner case); CABAC encoder added |
| `hevc_contexts.h`, `hevc_contexts.c` | `src/hevc_internal.h`, `src/hevc_contexts.c` | Context struct moved; init tables unchanged |
| `hevc_idct_matrix.h` | `src/hevc_idct_matrix.h` | Basis table copied verbatim; included by `src/hevc_tables.c` |
| `hevc_decode.h`, `hevc_decode.c` | `src/hevc_decode.c`, `src/hevc_tables.c` | CU/TU/residual syntax decoder migrated; scan/sig-context table generation and `intra_scan_idx` moved to `hevc_tables.c`; luma candidate and mode helpers exposed for the encoder; reconstruction TU calls go through `qwhevc_recon_tu` |
| `hevc_recon.h`, `hevc_recon.c` | `src/hevc_recon.c`, `src/hevc_intra.c`, `src/hevc_transform.c` | Intra prediction split into shared `qwhevc_intra_predict`; dequant/IDCT split into `hevc_transform.c` and shared with the encoder; deblocking and reconstruction pass retained; SAO moved here from `image_heic.c`; forward DCT/quantisation added |
| `image_heic.c` | `src/hevc_stream.c`, `src/hevc_decode_pipeline.c`, `src/hevc_api.c`, `src/hevc_recon.c` | `heic_headers` → parameter-set collection in stream parsing; `heic_decode_slice` → `decode_slice` with error propagation; `heic_sao_apply` → `qwhevc_sao_apply`; `heic_picture_to_rgb` → `qwhevc_frame_to_rgb24`; HEIF container access (`qwimage_heif_*`) is not part of this repo (it stays with the Image/HEIF container layer) |
| `heif_item.c`, `heif_item.h`, `heif_parser.c` | — (not migrated) | HEIF/HEIC container parsing belongs to a separate HEIF container package; this package does not depend on HEIF |
| `image_avif.c`, `av1_*`, `jxl_*`, other formats | — (not part of this package) | Other format packages |

## Function mapping (selected)

| Old symbol | New symbol / location |
|---|---|
| `qwhevc_nal_to_rbsp` | `qwhevc_nal_to_rbsp` (`hevc_bitstream.c`; capacity/truncation parameter added) |
| `qwhevc_reader_init`, `qwhevc_read_bits/ue/se`, `qwhevc_bits_read` | same names (`hevc_bitstream.c`); EOF tracked separately from malformed data |
| `hevc_profile_tier_level` | `parse_ptl` (`hevc_headers.c`) |
| `qwhevc_parse_sps`, `qwhevc_parse_pps`, `qwhevc_parse_slice_header` | same names (`hevc_headers.c`), returning `QwHevcStatus`; VPS parse and header writers added |
| `qwhevc_cabac_init/bin/bypass/term/fl_bypass/init_ctx` | same names (`hevc_cabac.c`); `qwhevc_cabac_enc_*` added; unused `qwhevc_cabac_tu` removed in the governance cleanup |
| `fill_candidates` | `qwhevc_luma_candidates` (`hevc_decode.c`; kept exact above-CTB rule) |
| `store_intra_mode`, `load_intra_mode` | `store_intra_mode` (static in `hevc_decode.c`), `load_intra_mode` (static) |
| `map_rem_mode` | `map_rem_mode` (static) and `qwhevc_mode_to_rem` (encoder helper); unused `qwhevc_rem_to_mode` removed in the governance cleanup |
| `qw_build_scan`, `qw_sbscan_index`, `qw_build_tables`, `qw_sigctx`, `qw_sbscan` | `qwhevc_scan_order`, `qwhevc_scan_index`, `qwhevc_sig_ctx`, internal tables (`hevc_tables.c`) |
| `intra_scan_idx` | `qwhevc_intra_scan_idx` (`hevc_tables.c`) |
| `decode_residual`, `decode_cu`, `decode_transform_tree`, `decode_quadtree`, `decode_sao*`, `decode_cu_qp_delta`, `decode_last_sig_prefix`, `decode_abs_remaining` | same logic in `hevc_decode.c`; `qwhevc_recon_tu_int` replaced by `record_tu` → `qwhevc_recon_tu` |
| `predict_luma` | `qwhevc_intra_predict` (`hevc_intra.c`, shared by decoder and encoder) |
| `qw_mark_cell`, `qw_cell_decoded` | `qwhevc_mark_cells`, `qwhevc_cell_decoded` |
| `dequant`, `idct_1d`, `idct_block`, `tu_residual` | `qwhevc_dequant_level`, `qwhevc_dequant_block`, `qwhevc_idct_block`, `tu_residual` (`hevc_transform.c` / `hevc_recon.c`) |
| `qw_db_*` (deblocking) | same algorithms in `hevc_recon.c`; now gated by the effective `deblocking_filter_disabled` flag (new `qwhevc_recon_set_deblocking`) |
| `heic_sao_apply` | `qwhevc_sao_apply` (`hevc_recon.c`) |
| `heic_decode_slice` | `decode_slice` (`hevc_decode_pipeline.c`) |
| `heic_picture_to_rgb` | `qwhevc_frame_to_rgb24` (`hevc_api.c`), coefficients unchanged |
| `qwimage_heic_probe/decode_page` | not migrated; replaced by public `qwhevc_probe`/`qwhevc_parse_stream`/`qwhevc_decode` (Annex-B, no HEIF) |

## Constant tables

| Table | New location | Origin |
|---|---|---|
| 32x32 inverse transform basis | `src/hevc_idct_matrix.h` | H.265 inverse transform basis (ISO/IEC 23008-2); existing Quirewise Image table, migrated verbatim |
| 4x4 DST basis | `src/hevc_tables.c` (`qw_dst4`) | H.265 4x4 DST inverse transform |
| CABAC LPS range and state transition tables | `src/hevc_cabac.c` | H.265 Tables 9-44/9-45/9-46 |
| CABAC context initialisation tables | `src/hevc_contexts.c` | H.265 Tables 9-5 … 9-38 |
| Intra prediction angle parameters | `src/hevc_tables.c` | H.265 intra prediction angle parameters |
| Scan orders and significance-map context derivation | `src/hevc_tables.c` (generated at first use from the scan definitions) | H.265 clause 9.3.3.1 / Table 9-41 |
| Deblocking beta/tC tables and chroma QP mapping | `src/hevc_recon.c` | H.265 deblocking/QP mapping constants |

These are specification constants; the repository does not vendor any
third-party generated table file or generator output for HEVC.

## Migration fixes made while preserving the verified corpus

1. **Last-significant-coefficient syntax order:** the encoder now writes
   both prefixes before both suffixes (and derives prefix/suffix from the
   coordinate), matching the decoder/spec.
2. **Deblocking override:** the slice header parser only reads
   `deblocking_filter_override_flag` when
   `pps_deblocking_filter_override_enabled_flag` is set, and the
   `slice_loop_filter_across_slices_enabled_flag` condition uses
   `!slice_deblocking_filter_disabled_flag` as specified.
3. **Deblocking disabled:** the reconstruction pass honours the slice-level
   disabled flag (previously deblocking was always applied). This fixes
   streams with deblocking disabled, including all encoder output.
4. **Truncation reporting:** the CABAC decoder tracks EOF separately from
   malformed state, so truncated slices report `QWHEVC_ERR_TRUNCATED`.
5. **Fixed-length bypass:** implemented as repeated one-bit bypass; verified
   byte-identical to the old batch decoder on both HEIC fixtures.
6. **Governance cleanup (no behavior change):** removed unused internal
   helpers (`qwhevc_annexb_reset`, `qwhevc_bw_finish`, `qwhevc_cabac_tu`,
   `qwhevc_cabac_enc_tu`, `qwhevc_cabac_enc_pending_bits`,
   `qwhevc_rem_to_mode`, `qwhevc_parsed_vps`, the unused `active_vps` field);
   made file-local helpers `static` (`qwhevc_buf_reserve`,
   `qwhevc_bw_align_zero`, `qwhevc_cell_decoded`, `qwhevc_recon_height`,
   `store_intra_mode`); removed the two `const` casts in `hevc_recon.c`.
   The full test suite and byte-identical known-sample checks were rerun after
   this cleanup.
7. **4:4:4 slice header and error classification:** `colour_plane_id` is now
   read only when `separate_colour_plane_flag` is set, and `sao_chroma` /
   slice chroma QP offsets follow `ChromaArrayType` (0 for separate planes).
   Previously any `chroma_format_idc == 3` stream consumed two extra bits in
   the slice header, so a valid x265 Main 4:4:4 stream could be reported as
   `INVALID_DATA` instead of `UNSUPPORTED`. Valid-but-outside-subset streams
   (10/12-bit, 4:2:2, 4:4:4 including WPP, monochrome) now reach feature
   validation and return `UNSUPPORTED` as documented; rejection fixtures were
   added for each.

The HEIC fixtures (`heic_32x24`, `heic_128x96_wpp`) remain byte-identical in
YUV and RGB before and after the migration. Known remaining limitation: small
deblocking rounding differences on some x265 streams with deblocking enabled
and larger CTB/TU configurations (documented in README).
