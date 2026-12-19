#!/usr/bin/env python3
"""Build and verify a local quirewise-hevc release.

Release classes:
  1. source archive      quirewise-hevc-<ver>-src.tar.gz / .zip
  2. static archive      quirewise-hevc-<ver>-<platform>-static.tar.gz / .zip
  3. shared archive      quirewise-hevc-<ver>-<platform>-shared.tar.gz / .zip
  4. public headers      quirewise-hevc-<ver>-headers.tar.gz / .zip
  5. CMake package       quirewise-hevc-<ver>-cmake.tar.gz / .zip
  6. checksums           SHA256SUMS

The static and shared archives each contain a complete install prefix
(include/, lib/, bin/, share/, plus the prefix's own SHA256SUMS). The headers
archive contains only include/quirewise/hevc/hevc.h; the cmake archive contains
only lib/cmake/quirewise-hevc/. Every tar.gz/zip pair is checked to carry the
same files and bytes. The source archive is produced with `git archive HEAD`
and requires a clean working tree. Archives use fixed timestamps and sorted
entries, installed text files are normalized to UTF-8 without BOM and LF, and
the shared library is linked without a PE build timestamp, so the same commit
and toolchain reproduce the release bytes.

Usage:
  python tools/make_release.py build --work <dir> --dist <dir> [--generator Ninja --cc gcc]
  python tools/make_release.py verify --dist <dir>

Only the Python standard library, CMake, a C11 compiler, Git and Ninja (or a
platform generator) are needed.
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

PACKAGE = "quirewise-hevc"
FIXED_EPOCH = 1767225600  # 2026-01-01T00:00:00Z
FIXED_ZIP_TIME = (2026, 1, 1, 0, 0, 0)
TEXT_SUFFIXES = (".c", ".h", ".md", ".txt", ".cmake", ".in", ".json", ".yml",
                 ".yaml", ".py", ".gitignore", ".gitattributes", ".mailmap")
TEXT_NAMES = (".gitignore", ".gitattributes", ".mailmap", "LICENSE",
              "CMakeLists.txt", "SHA256SUMS", "VERSION")
REQUIRED_STATIC = ("include/quirewise/hevc/hevc.h", "lib/cmake/quirewise-hevc/quirewise-hevc-config.cmake",
                   "lib/cmake/quirewise-hevc/quirewise-hevc-targets.cmake",
                   "share/quirewise-hevc/README.md", "share/quirewise-hevc/LICENSE",
                   "share/quirewise-hevc/DEPENDENCIES.md", "SHA256SUMS")
REQUIRED_SHARED = ("include/quirewise/hevc/hevc.h", "lib/cmake/quirewise-hevc/quirewise-hevc-config.cmake",
                   "lib/cmake/quirewise-hevc/quirewise-hevc-targets.cmake",
                   "share/quirewise-hevc/README.md", "SHA256SUMS")


def run(command, cwd=None):
    print("+", " ".join(str(part) for part in command), flush=True)
    subprocess.run([str(part) for part in command], cwd=cwd, check=True)


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def read_version(repo: Path) -> str:
    text = (repo / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"project\s*\(\s*quirewise-hevc\s+VERSION\s+([0-9.]+)", text)
    if not match:
        raise SystemExit("cannot determine version from CMakeLists.txt")
    return match.group(1)


def platform_tag() -> str:
    if sys.platform.startswith("win"):
        os_name = "windows"
    elif sys.platform == "darwin":
        os_name = "macos"
    elif sys.platform.startswith("linux"):
        os_name = "linux"
    else:
        os_name = sys.platform
    machine = platform.machine().lower()
    arch = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(machine, machine or "unknown")
    return "%s-%s" % (os_name, arch)


def is_text_entry(name: str) -> bool:
    base = os.path.basename(name)
    return name.endswith(TEXT_SUFFIXES) or base in TEXT_NAMES


def normalize_text_tree(root: Path) -> int:
    """Rewrite text files under root as UTF-8 without BOM and with LF endings."""
    changed = 0
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(root).as_posix()
        if not is_text_entry(rel):
            continue
        raw = path.read_bytes()
        try:
            raw.decode("utf-8")
        except UnicodeDecodeError:
            continue
        fixed = raw[3:] if raw.startswith(b"\xef\xbb\xbf") else raw
        fixed = fixed.replace(b"\r\n", b"\n")
        if fixed != raw:
            path.write_bytes(fixed)
            changed += 1
    if changed:
        print("normalized line endings/BOM in %d installed text file(s)" % changed)
    return changed


def archive_tree(source_dir: Path, base_name: str, dist: Path, root_prefix: str = "") -> list[Path]:
    """Write a deterministic <base_name>.tar.gz and .zip from a tree."""
    files = sorted(path for path in source_dir.rglob("*") if path.is_file())
    if not files:
        raise SystemExit("archive source is empty: %s" % source_dir)
    tar_path = dist / (base_name + ".tar.gz")
    with open(tar_path, "wb") as raw:
        with gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as gz:
            with tarfile.open(fileobj=gz, mode="w",
                              format=tarfile.PAX_FORMAT) as archive:
                for path in files:
                    rel = path.relative_to(source_dir).as_posix()
                    arc = root_prefix + rel
                    info = archive.gettarinfo(str(path), arcname=arc)
                    info.mtime = FIXED_EPOCH
                    info.uid = info.gid = 0
                    info.uname = info.gname = ""
                    info.mode = 0o644
                    with path.open("rb") as handle:
                        archive.addfile(info, handle)
    zip_path = dist / (base_name + ".zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            rel = path.relative_to(source_dir).as_posix()
            arc = root_prefix + rel
            info = zipfile.ZipInfo(arc, date_time=FIXED_ZIP_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            archive.writestr(info, path.read_bytes())
    print("archived %s (%d files)" % (base_name, len(files)))
    return [tar_path, zip_path]


def extract_tar(archive: Path, target: Path):
    with tarfile.open(archive, "r:gz") as handle:
        handle.extractall(target)


def extract_zip(archive: Path, target: Path):
    with zipfile.ZipFile(archive) as handle:
        handle.extractall(target)


def tree_map(root: Path) -> dict[str, str]:
    """Map relative POSIX path -> sha256 for files under root (ignores dirs)."""
    return {p.relative_to(root).as_posix(): sha256_file(p) for p in sorted(root.rglob("*")) if p.is_file()}


def check_pair_consistency(tar_path: Path, zip_path: Path, work: Path, label: str) -> int:
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        tmp_path = Path(tmp)
        tdir = tmp_path / "tar"; zdir = tmp_path / "zip"
        tdir.mkdir(); zdir.mkdir()
        extract_tar(tar_path, tdir)
        extract_zip(zip_path, zdir)
        tmap = tree_map(tdir); zmap = tree_map(zdir)
        if tmap != zmap:
            only_t = sorted(set(tmap) - set(zmap)); only_z = sorted(set(zmap) - set(tmap))
            print("ARCHIVE MISMATCH %s: tar-only=%s zip-only=%s" % (label, only_t[:5], only_z[:5]), file=sys.stderr)
            return 1
        print("tar/zip consistent: %s (%d files)" % (label, len(tmap)))
        return len(tmap)


def package_install(prefix: Path, base: str, dist: Path, work: Path, kind: str) -> list[Path]:
    """Archive an install prefix and check tar/zip consistency."""
    files = archive_tree(prefix, base, dist)
    count = check_pair_consistency(files[0], files[1], work, base)
    if count is None or count < 0:
        raise SystemExit("archive consistency failed: %s" % base)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        extract_zip(files[1], Path(tmp))
        root = Path(tmp)
        names = set(tree_map(root))
        required = REQUIRED_STATIC if kind == "static" else REQUIRED_SHARED
        missing = [name for name in required if name not in names]
        if kind == "static" and not any(n.startswith("lib/libquirewise_hevc_static.") for n in names):
            missing.append("lib/libquirewise_hevc_static.*")
        if kind == "shared":
            if not any(n.startswith("bin/") and n.endswith(".dll") for n in names) and \
               not any(n.startswith("lib/") and (n.endswith(".so") or ".so." in n) for n in names):
                missing.append("shared runtime library")
        if missing:
            raise SystemExit("%s archive missing: %s" % (kind, missing))
    return files


def write_checksums(dist: Path, files: list[Path]) -> Path:
    lines = []
    for path in sorted(files, key=lambda p: p.name):
        lines.append("%s  %s" % (sha256_file(path), path.name))
    manifest = dist / "SHA256SUMS"
    manifest.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print("wrote %s (%d entries)" % (manifest, len(lines)))
    return manifest


def verify_dist(dist: Path) -> int:
    manifest = dist / "SHA256SUMS"
    if not manifest.is_file():
        print("missing %s" % manifest, file=sys.stderr)
        return 1
    expected = {}
    for line in manifest.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        parts = line.split(None, 1)
        if len(parts) != 2 or len(parts[0]) != 64:
            print("malformed checksum line: %r" % line, file=sys.stderr)
            return 1
        expected[parts[1].strip()] = parts[0].lower()
    actual = {p.name for p in dist.iterdir() if p.is_file() and p.name != "SHA256SUMS"}
    missing = sorted(set(expected) - actual)
    unexpected = sorted(actual - set(expected))
    if missing:
        print("missing files: %s" % ", ".join(missing), file=sys.stderr)
        return 1
    if unexpected:
        print("unexpected files: %s" % ", ".join(unexpected), file=sys.stderr)
        return 1
    for name in sorted(expected):
        digest = sha256_file(dist / name)
        if digest != expected[name]:
            print("CHECKSUM MISMATCH %s: expected %s got %s" % (name, expected[name], digest), file=sys.stderr)
            return 1
    print("OK: %d release files verified" % len(expected))
    return 0


def build(args) -> int:
    repo = Path(__file__).resolve().parent.parent
    work = Path(args.work).resolve()
    dist = Path(args.dist).resolve()
    version = read_version(repo)
    platform = platform_tag()
    git = shutil.which("git")
    if not (repo / ".git").exists() or not git:
        raise SystemExit("source archive requires a git checkout and git on PATH")
    status = subprocess.run([git, "-C", str(repo), "status", "--porcelain"],
                            capture_output=True, text=True, check=True)
    if status.stdout.strip() and not args.allow_dirty:
        raise SystemExit("working tree is dirty; commit before packaging (or pass --allow-dirty for a local draft)")
    commit = subprocess.run([git, "-C", str(repo), "rev-parse", "HEAD"],
                            capture_output=True, text=True, check=True).stdout.strip()
    print("release %s %s (%s), commit %s" % (PACKAGE, version, platform, commit))

    for path in (work, dist):
        if path.exists():
            shutil.rmtree(path)
        path.mkdir(parents=True)

    # 1. Source archives (tracked files only; no cache files or hidden
    #    local-only directories beyond the tracked .github/.git* files).
    src_tar = dist / ("%s-%s-src.tar.gz" % (PACKAGE, version))
    src_zip = dist / ("%s-%s-src.zip" % (PACKAGE, version))
    prefix = "%s-%s/" % (PACKAGE, version)
    run([git, "-C", str(repo), "-c", "core.autocrlf=false", "archive",
         "--format=tar.gz", "--prefix=" + prefix,
         "-o", src_tar, "HEAD"])
    run([git, "-C", str(repo), "-c", "core.autocrlf=false", "archive",
         "--format=zip", "--prefix=" + prefix,
         "-o", src_zip, "HEAD"])
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        tdir = Path(tmp) / "tar"; zdir = Path(tmp) / "zip"
        tdir.mkdir(); zdir.mkdir()
        extract_tar(src_tar, tdir); extract_zip(src_zip, zdir)
        tmap = tree_map(tdir); zmap = tree_map(zdir)
        if tmap != zmap:
            raise SystemExit("source tar/zip mismatch")
        bad = [n for n in tmap
               if "__pycache__" in n or n.endswith((".pyc", ".pyo"))
               or any(part.startswith(".") and part not in
                      (".github", ".gitignore", ".gitattributes")
                      for part in n.split("/"))]
        if bad:
            raise SystemExit("source archive contains forbidden entries: %s" % bad[:5])
        print("source tar/zip consistent: %d files" % len(tmap))

    generator = ["-G", args.generator] if args.generator else []
    compiler = ["-DCMAKE_C_COMPILER=" + args.cc] if args.cc else []
    base_cmake = ["cmake", "-S", repo, "-DCMAKE_BUILD_TYPE=Release"] + generator + compiler

    # 2/3. Static and shared builds, tests, installs and archives.
    builds = {"static": (True, False), "shared": (False, True)}
    for kind, (static_on, shared_on) in builds.items():
        bdir = work / ("build-" + kind)
        idir = work / ("install-" + kind)
        run(base_cmake + ["-B", bdir,
                          "-DQUIREWISE_HEVC_BUILD_STATIC=" + ("ON" if static_on else "OFF"),
                          "-DQUIREWISE_HEVC_BUILD_SHARED=" + ("ON" if shared_on else "OFF"),
                          "-DBUILD_TESTING=ON"])
        run(["cmake", "--build", bdir])
        run(["ctest", "--test-dir", bdir, "--output-on-failure"])
        run(["cmake", "--install", bdir, "--prefix", idir])
        normalize_text_tree(idir)
        run([sys.executable, repo / "tools" / "sha256sums.py", "generate", idir])
        run([sys.executable, repo / "tools" / "sha256sums.py", "verify", idir])
        base = "%s-%s-%s-%s" % (PACKAGE, version, platform, kind)
        package_install(idir, base, dist, work, kind)

    # 4. Public header archive.
    header_src = work / "install-static" / "include"
    header_base = "%s-%s-headers" % (PACKAGE, version)
    header_files = archive_tree(header_src, header_base, dist, root_prefix="include/")
    check_pair_consistency(header_files[0], header_files[1], work, header_base)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        extract_zip(header_files[1], Path(tmp))
        names = set(tree_map(Path(tmp)))
        if names != {"include/quirewise/hevc/hevc.h"}:
            raise SystemExit("headers archive unexpected content: %s" % sorted(names))

    # 5. CMake package archive.
    cmake_src = work / "install-static" / "lib" / "cmake" / "quirewise-hevc"
    cmake_base = "%s-%s-cmake" % (PACKAGE, version)
    cmake_files = archive_tree(cmake_src, cmake_base, dist, root_prefix="lib/cmake/quirewise-hevc/")
    check_pair_consistency(cmake_files[0], cmake_files[1], work, cmake_base)
    with tempfile.TemporaryDirectory(dir=work) as tmp:
        extract_zip(cmake_files[1], Path(tmp))
        names = set(tree_map(Path(tmp)))
        required = {"lib/cmake/quirewise-hevc/quirewise-hevc-config.cmake",
                    "lib/cmake/quirewise-hevc/quirewise-hevc-config-version.cmake",
                    "lib/cmake/quirewise-hevc/quirewise-hevc-targets.cmake"}
        if not required <= names:
            raise SystemExit("cmake archive missing: %s" % sorted(required - names))

    # 6. Top-level checksums.
    release_files = [p for p in sorted(dist.iterdir()) if p.is_file()]
    write_checksums(dist, release_files)
    code = verify_dist(dist)
    if code != 0:
        return code
    print("release build complete: %s (%d files + SHA256SUMS)" % (dist, len(release_files)))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="command", required=True)
    b = sub.add_parser("build")
    b.add_argument("--work", required=True)
    b.add_argument("--dist", required=True)
    b.add_argument("--generator", default="Ninja")
    b.add_argument("--cc", default="gcc")
    b.add_argument("--allow-dirty", action="store_true")
    v = sub.add_parser("verify")
    v.add_argument("--dist", required=True)
    args = ap.parse_args(argv)
    if args.command == "verify":
        return verify_dist(Path(args.dist).resolve())
    return build(args)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
