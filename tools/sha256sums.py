#!/usr/bin/env python3
"""Generate or verify a SHA-256 manifest (SHA256SUMS) for a release tree.

Usage:
  python tools/sha256sums.py generate <directory> [--output SHA256SUMS]
  python tools/sha256sums.py verify   <directory> [--manifest SHA256SUMS]

The manifest uses the familiar "sha256sum -c" format:
  <64 hex digits><two spaces><relative/path/with/forward/slashes>

Generate excludes the manifest file itself. Verify reports missing files,
hash mismatches and malformed manifest lines; it exits 0 only when every
listed file is present with the recorded hash. Only the Python standard
library is used.
"""
from __future__ import annotations

import argparse
import hashlib
import sys
from pathlib import Path

CHUNK = 1 << 20


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            block = f.read(CHUNK)
            if not block:
                break
            h.update(block)
    return h.hexdigest()


def generate(root: Path, output: str) -> int:
    root = root.resolve()
    if not root.is_dir():
        print(f"error: not a directory: {root}", file=sys.stderr)
        return 2
    manifest = root / output
    entries = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        if path.resolve() == manifest.resolve():
            continue
        rel = path.relative_to(root).as_posix()
        if path.is_symlink():
            print(f"error: refusing to hash symlink: {rel}", file=sys.stderr)
            return 2
        entries.append((sha256_file(path), rel))
    manifest.write_text("".join(f"{digest}  {rel}\n" for digest, rel in entries),
                        encoding="utf-8", newline="\n")
    print(f"wrote {manifest} ({len(entries)} files)")
    return 0


def verify(root: Path, manifest_name: str) -> int:
    root = root.resolve()
    manifest = root / manifest_name
    if not manifest.is_file():
        print(f"error: manifest not found: {manifest}", file=sys.stderr)
        return 2
    checked = 0
    problems = 0
    for lineno, raw in enumerate(manifest.read_text(encoding="utf-8").splitlines(), 1):
        if not raw.strip():
            continue
        if len(raw) < 67 or raw[64:66] != "  ":
            print(f"line {lineno}: malformed entry", file=sys.stderr)
            problems += 1
            continue
        digest, rel = raw[:64], raw[66:]
        try:
            int(digest, 16)
        except ValueError:
            print(f"line {lineno}: malformed digest", file=sys.stderr)
            problems += 1
            continue
        target = (root / rel)
        if not target.is_file():
            print(f"MISSING  {rel}")
            problems += 1
            continue
        got = sha256_file(target)
        checked += 1
        if got != digest.lower():
            print(f"MISMATCH {rel}: expected {digest}, got {got}")
            problems += 1
    if problems:
        print(f"FAILED: {problems} problem(s), {checked} file(s) checked")
        return 1
    print(f"OK: {checked} file(s) verified")
    return 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["generate", "verify"])
    parser.add_argument("directory")
    parser.add_argument("--output", default="SHA256SUMS")
    parser.add_argument("--manifest", default="SHA256SUMS")
    args = parser.parse_args(argv)
    if args.command == "generate":
        return generate(Path(args.directory), args.output)
    return verify(Path(args.directory), args.manifest)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
