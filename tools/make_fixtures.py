#!/usr/bin/env python3
"""Regenerate the x265-based fixtures in tests/data (provenance aid).

This script is NOT needed to build or test the library; the committed
fixtures are used directly. It documents and reproduces the x265/ffmpeg
generation described in tests/data/SOURCES.md. Requires ffmpeg 7.x with
libx265 (tested with ffmpeg 7.1.1).

The HEIC-derived streams (known/heic_*.hevc) and the encoder reference
snapshots (known/enc_*) are not regenerated here; see SOURCES.md for their
origin. The derived corrupt/truncated negative fixtures are recreated from
the x265 32x24 fixture by deterministic byte edits; `container_heic.bin` is a
copy of the upstream HEIC container and can be supplied with --heic-container
when regenerating.

Usage:
  python tools/make_fixtures.py --ffmpeg ffmpeg --out tests/data
"""
from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
from pathlib import Path

X265_PARAMS = ("log-level=error:repeat-headers=1:keyint=1:min-keyint=1:"
               "scenecut=0:no-deblock=1:wpp=0")
X265_KNOWN = [(16, 16, "x265_16x16"), (32, 24, "x265_32x24"),
              (34, 18, "x265_34x18_crop"), (64, 48, "x265_64x48"),
              (72, 40, "x265_72x40"), (130, 66, "x265_130x66_crop")]


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, **kw)


def write_yuv420(path: Path, w: int, h: int, frames: int = 1, frame_offset: int = 0) -> None:
    y = bytearray(); u = bytearray(); v = bytearray()
    for f in range(frames):
        for yy in range(h):
            for x in range(w):
                y.append((x * 5 + yy * 9 + f * 17 + ((x ^ yy) & 15)) & 255)
        for yy in range(h // 2):
            for x in range(w // 2):
                u.append((x * 4 + yy * 7 + f * 9 + 60) & 255)
                v.append((x * 9 + yy * 3 + f * 5 + 120) & 255)
    path.write_bytes(bytes(y) + bytes(u) + bytes(v))


def split_nals(data: bytes):
    starts = []; i = 0
    while i + 3 <= len(data):
        if data[i:i + 4] == b"\x00\x00\x00\x01":
            starts.append((i, 4)); i += 4
        elif data[i:i + 3] == b"\x00\x00\x01":
            starts.append((i, 3)); i += 3
        else:
            i += 1
    out = []
    for k, (pos, sc) in enumerate(starts):
        end = starts[k + 1][0] if k + 1 < len(starts) else len(data)
        nal = data[pos + sc:end]
        while nal and nal[-1] == 0:
            nal = nal[:-1]
        out.append(nal)
    return out


def join_nals(nals) -> bytes:
    return b"".join(b"\x00\x00\x00\x01" + n for n in nals)


def type_of(nal: bytes) -> int:
    return (nal[0] >> 1) & 0x3F


def make_ebsp(rbsp: bytes) -> bytes:
    out = bytearray(); zeros = 0
    for b in rbsp:
        if zeros >= 2 and b <= 3:
            out.append(3); zeros = 0
        out.append(b)
        zeros = zeros + 1 if b == 0 else 0
    return bytes(out)


def make_rbsp(nal: bytes) -> bytes:
    out = bytearray(); i = 0
    while i < len(nal):
        if i + 2 < len(nal) and nal[i] == 0 and nal[i + 1] == 0 and nal[i + 2] == 3:
            out += b"\x00\x00"; i += 3
        else:
            out.append(nal[i]); i += 1
    return bytes(out)


class BitWriter:
    def __init__(self):
        self.bits = []

    def put(self, value, n):
        for i in range(n - 1, -1, -1):
            self.bits.append((value >> i) & 1)

    def ue(self, value):
        x = value + 1; n = x.bit_length() - 1
        self.bits += [0] * n
        self.put(x, n + 1)

    def se(self, value):
        self.ue(2 * value - 1 if value > 0 else -2 * value)

    def trailing(self):
        self.bits.append(1)
        while len(self.bits) % 8:
            self.bits.append(0)

    def bytes(self):
        out = bytearray()
        for i in range(0, len(self.bits), 8):
            b = 0
            for j in range(8):
                b = (b << 1) | self.bits[i + j]
            out.append(b)
        return bytes(out)


def make_derived_negatives(known: Path, neg: Path, heic_container: Path | None) -> None:
    """Derive corrupt/truncated fixtures from known/x265_32x24.hevc."""
    base = split_nals((known / "x265_32x24.hevc").read_bytes())
    vps = [n for n in base if type_of(n) == 32][0]
    sps = [n for n in base if type_of(n) == 33][0]
    pps = [n for n in base if type_of(n) == 34][0]
    sl = [n for n in base if type_of(n) in (19, 20)][0]

    # VPS reserved 0xffff bits corrupted (RBSP byte 2 after the 2-byte header).
    vps_rbsp = bytearray(make_rbsp(vps[2:]))
    vps_rbsp[2] ^= 0x01
    (neg / "corrupt_vps_reserved.hevc").write_bytes(
        join_nals([vps[:2] + make_ebsp(bytes(vps_rbsp)), sps, pps, sl]))
    # SPS payload corruption at 1/3.
    sps_bad = bytearray(sps); sps_bad[len(sps) // 3] ^= 0xFF
    (neg / "corrupt_sps.hevc").write_bytes(join_nals([vps, bytes(sps_bad), pps, sl]))
    # PPS payload corruption (byte 2).
    pps_bad = bytearray(pps); pps_bad[2] ^= 0xFF
    (neg / "corrupt_pps.hevc").write_bytes(join_nals([vps, sps, bytes(pps_bad), sl]))
    # Structurally valid PPS with pps_pic_parameter_set_id = 8.
    bw = BitWriter()
    bw.ue(8); bw.ue(0); bw.put(0, 1); bw.put(0, 1); bw.put(0, 3)
    bw.put(0, 1); bw.put(0, 1); bw.ue(0); bw.ue(0); bw.se(0)
    bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.se(0); bw.se(0)
    bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.put(0, 1)
    bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.put(0, 1); bw.ue(0); bw.put(0, 1); bw.put(0, 1)
    bw.trailing()
    pps8 = b"\x44\x01" + make_ebsp(bw.bytes())
    (neg / "invalid_pps_id.hevc").write_bytes(join_nals([vps, sps, pps8, sl]))
    # Truncations and bad headers.
    (neg / "truncated_sps.hevc").write_bytes(join_nals([vps, sps[:2 + 20], pps, sl]))
    (neg / "truncated_slice.hevc").write_bytes(join_nals([vps, sps, pps, sl[:len(sl) * 2 // 3]]))
    sl_bad = bytearray(sl); sl_bad[2] ^= 0xFF
    (neg / "bad_slice_header.hevc").write_bytes(join_nals([vps, sps, pps, bytes(sl_bad)]))
    (neg / "missing_pps.hevc").write_bytes(join_nals([vps, sps, sl]))
    (neg / "missing_sps.hevc").write_bytes(join_nals([vps, pps, sl]))
    vps_bad = bytearray(vps); vps_bad[0] |= 0x80
    (neg / "bad_nal_header.hevc").write_bytes(join_nals([bytes(vps_bad), sps, pps, sl]))
    (neg / "garbage.bin").write_bytes(b"not an hevc stream at all, just text\x00\x01\x02")
    (neg / "empty.bin").write_bytes(b"")
    if heic_container and heic_container.is_file():
        shutil.copyfile(heic_container, neg / "container_heic.bin")


def encode(ffmpeg: str, src: Path, out: Path, w: int, h: int, params: str | None,
           pix_fmt="yuv420p", frames=1):
    cmd = [ffmpeg, "-hide_banner", "-loglevel", "error", "-y", "-f", "rawvideo",
           "-pix_fmt", pix_fmt, "-s", f"{w}x{h}", "-i", str(src),
           "-frames:v", str(frames), "-c:v", "libx265"]
    if params:
        cmd += ["-x265-params", params]
    cmd += ["-f", "hevc", str(out)]
    run(cmd)


def make_valid_unsupported(ffmpeg: str, work: Path, neg: Path) -> None:
    """Valid x265 streams that use features outside the 8-bit 4:2:0 intra
    subset. They must be classified as UNSUPPORTED (not malformed), so their
    slice headers (including the 4:4:4 colour_plane_id condition) are
    exercised up to feature validation. Provenance: ffmpeg 7.1.1 + libx265
    4.1 default settings, 32x24 (or 256x256 for WPP 4:4:4), one frame."""
    w, h = 32, 24
    y = bytes((x * 5 + yy * 9 + ((x ^ yy) & 15)) & 255
              for yy in range(h) for x in range(w))
    u = bytes((x * 4 + yy * 7 + 60) & 255 for yy in range(h) for x in range(w))
    v = bytes((x * 9 + yy * 3 + 120) & 255 for yy in range(h) for x in range(w))
    (work / "src444.yuv").write_bytes(y + u + v)
    (work / "src422.yuv").write_bytes(y + u + v)
    (work / "srcgray.yuv").write_bytes(y)
    y10 = b"".join(int((x * 20 + yy * 31) & 1023).to_bytes(2, "little")
                   for yy in range(h) for x in range(w))
    u10 = b"".join(int((200 + x * 7 + yy * 3) & 1023).to_bytes(2, "little")
                   for yy in range(h // 2) for x in range(w // 2))
    v10 = b"".join(int((500 + x * 5 + yy * 9) & 1023).to_bytes(2, "little")
                   for yy in range(h // 2) for x in range(w // 2))
    (work / "src420_10.yuv").write_bytes(y10 + u10 + v10)
    (work / "src420_12.yuv").write_bytes(y10 + u10 + v10)
    y256 = bytes((x * 5 + yy * 9 + ((x ^ yy) & 15)) & 255
                 for yy in range(256) for x in range(256))
    u256 = bytes((x * 4 + yy * 7 + 60) & 255 for yy in range(256) for x in range(256))
    v256 = bytes((x * 9 + yy * 3 + 120) & 255 for yy in range(256) for x in range(256))
    (work / "src444_256.yuv").write_bytes(y256 + u256 + v256)

    encode(ffmpeg, work / "src444.yuv", neg / "unsupported_444_main.hevc", w, h, None,
           pix_fmt="yuv444p")
    encode(ffmpeg, work / "src444_256.yuv", neg / "unsupported_444_wpp.hevc", 256, 256,
           None, pix_fmt="yuv444p")
    encode(ffmpeg, work / "src422.yuv", neg / "unsupported_422.hevc", w, h, None,
           pix_fmt="yuv422p")
    encode(ffmpeg, work / "src420_12.yuv", neg / "unsupported_12bit.hevc", w, h, None,
           pix_fmt="yuv420p12le")
    encode(ffmpeg, work / "srcgray.yuv", neg / "unsupported_monochrome.hevc", w, h, None,
           pix_fmt="gray")
    encode(ffmpeg, work / "src420_10.yuv", neg / "unsupported_10bit_main.hevc", w, h,
           None, pix_fmt="yuv420p10le")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--ffmpeg", default="ffmpeg")
    ap.add_argument("--out", default="tests/data")
    ap.add_argument("--work", default=".fixture-work")
    ap.add_argument("--heic-container", default=None,
                    help="optional upstream heic_intra_32x24.heic for negative/container_heic.bin")
    args = ap.parse_args()
    out = Path(args.out).resolve()
    work = Path(args.work).resolve()
    known = out / "known"; neg = out / "negative"
    known.mkdir(parents=True, exist_ok=True)
    neg.mkdir(parents=True, exist_ok=True)
    work.mkdir(parents=True, exist_ok=True)
    ff = args.ffmpeg
    if not shutil.which(ff) and not Path(ff).exists():
        raise SystemExit(f"ffmpeg not found: {ff}")

    # Known x265 streams and ffmpeg references.
    for w, h, name in X265_KNOWN:
        src = work / f"{name}.src.yuv"
        write_yuv420(src, w, h)
        hevc = known / f"{name}.hevc"
        encode(ff, src, hevc, w, h, X265_PARAMS)
        run([ff, "-hide_banner", "-loglevel", "error", "-y", "-i", str(hevc),
             "-f", "rawvideo", "-pix_fmt", "yuv420p", str(known / f"{name}.yuv420p")])
        run([ff, "-hide_banner", "-loglevel", "error", "-y", "-i", str(hevc),
             "-f", "rawvideo", "-pix_fmt", "rgb24", str(known / f"{name}.rgb24")])

    # Unsupported feature streams.
    w, h = 32, 24
    y10 = bytearray(); u10 = bytearray(); v10 = bytearray()
    for yy in range(h):
        for x in range(w):
            y10 += struct.pack("<H", (x * 20 + yy * 31) & 1023)
    for yy in range(h // 2):
        for x in range(w // 2):
            u10 += struct.pack("<H", (200 + x * 7 + yy * 3) & 1023)
            v10 += struct.pack("<H", (500 + x * 5 + yy * 9) & 1023)
    (work / "src_10bit.yuv").write_bytes(bytes(y10) + bytes(u10) + bytes(v10))
    encode(ff, work / "src_10bit.yuv", neg / "unsupported_10bit.hevc", w, h,
           "log-level=error:repeat-headers=1:keyint=1:min-keyint=1:scenecut=0",
           pix_fmt="yuv420p10le")
    y444 = bytearray(); u444 = bytearray(); v444 = bytearray()
    for yy in range(h):
        for x in range(w):
            y444.append((x * 5 + yy * 9) & 255)
            u444.append((x * 4 + yy * 7 + 60) & 255)
            v444.append((x * 9 + yy * 3 + 120) & 255)
    (work / "src_444.yuv").write_bytes(bytes(y444) + bytes(u444) + bytes(v444))
    encode(ff, work / "src_444.yuv", neg / "unsupported_444.hevc", w, h,
           "log-level=error:repeat-headers=1:keyint=1:min-keyint=1:scenecut=0",
           pix_fmt="yuv444p")
    write_yuv420(work / "src_2frames.yuv", w, h, frames=2)
    two = work / "two_frames.hevc"
    encode(ff, work / "src_2frames.yuv", two, w, h,
           "log-level=error:repeat-headers=1:keyint=30:min-keyint=30:scenecut=0:bframes=0",
           frames=2)
    shutil.copyfile(two, neg / "unsupported_two_pictures.hevc")
    nals = split_nals(two.read_bytes())
    vps = [n for n in nals if type_of(n) == 32][0]
    sps = [n for n in nals if type_of(n) == 33][0]
    pps = [n for n in nals if type_of(n) == 34][0]
    vcl = [n for n in nals if type_of(n) <= 31]
    if len(vcl) >= 2:
        (neg / "unsupported_p_slice.hevc").write_bytes(join_nals([vps, sps, pps, vcl[1]]))
    make_derived_negatives(known, neg,
                           Path(args.heic_container) if args.heic_container else None)
    make_valid_unsupported(ff, work, neg)
    print("regenerated x265 fixtures; HEIC/encoder/derived fixtures are not modified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
