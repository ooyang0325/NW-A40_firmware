#!/usr/bin/env python3
"""Fail closed on unexpected binaries or unsafe members in a release bundle."""

import argparse
import os
from pathlib import Path, PurePosixPath
import stat
import sys
import tarfile
import zipfile
import zlib

MAX_FILE_SIZE = 1048576
FORBIDDEN_EXTENSIONS = {".upg", ".img", ".ko", ".exe", ".msi", ".cab", ".dcfg", ".bin"}
FORBIDDEN_NAMES = {
    "hgrmmediaplayerapp", "libsoundservicefw.so", "libbttransmitterservice.so",
    "libbtmw.so", "libeffectctrldmp.so", "libfraunhoferaac.so", "hagodaemon.real",
    "system.img", "boot.img", "logwrapper.real",
}
ELF_ALLOWLIST = {
    "libCustomDsp.so",
    "libCustomDspHook.so",
    "libOggOpusVfs.so",
    "test_custom_dsp_arm",
    "logwrapper",
    "uac2_kpatch",
}
SONY_MARKERS = (b"pst::services", b"Sony Corporation", b"HgrmMediaPlayerApp")
ARCHIVE_SUFFIXES = {".zip", ".tar", ".gz", ".xz", ".bz2", ".7z", ".rar", ".tgz"}


class ScanError(ValueError):
    """A bundle violated release policy."""


def _member_name(name, seen, is_dir=False):
    parts = name.rstrip("/").split("/")
    if any(part in {"", ".", ".."} or part != part.rstrip(" .")
           or any(c in ":\\\x00" for c in part) for part in parts):
        raise ScanError(f"{name!r}: unsafe bundle path")
    key = "/".join(parts).casefold()
    if key in seen:
        raise ScanError(f"{name!r}: duplicate or case-colliding path")
    seen.add(key)
    if not is_dir:
        base = parts[-1]
        if (base.casefold() in FORBIDDEN_NAMES
                or any(base.casefold().endswith(ext) for ext in FORBIDDEN_EXTENSIONS)):
            raise ScanError(f"{name!r}: forbidden name or extension")
        if PurePosixPath(base).suffix.lower() in ARCHIVE_SUFFIXES:
            raise ScanError(f"{name!r}: nested archives are not permitted")
        return base
    return None


def _scan_file(name, basename, size, stream):
    magic = stream.read(4)
    if magic != b"\x7fELF":
        if basename == "logwrapper":
            raise ScanError(f"{name!r}: logwrapper is not an ELF")
        if size > MAX_FILE_SIZE:
            raise ScanError(f"{name!r}: file exceeds {MAX_FILE_SIZE} bytes")
        if magic.startswith((b"PK\x03\x04", b"PK\x05\x06", b"\x1f\x8b", b"MZ")):
            raise ScanError(f"{name!r}: unexpected executable or nested archive")
        return
    if basename not in ELF_ALLOWLIST:
        raise ScanError(f"{name!r}: ELF is not on the DSP allowlist")
    markers = SONY_MARKERS
    if basename == "logwrapper":
        header = magic + stream.read(16)
        if len(header) != 20 or header[4:6] != b"\x01\x01" or header[18:20] != b"\x28\x00":
            raise ScanError(f"{name!r}: logwrapper is not little-endian ARM ELF32")
        markers += (b"libglibc_bridge.so", b"libc++.so.1")
    tail_size = max(map(len, markers)) - 1
    tail = b""
    for chunk in iter(lambda: stream.read(65536), b""):
        block = tail + chunk
        if any(marker in block for marker in markers):
            raise ScanError(f"{name!r}: Sony proprietary marker in allowlisted ELF")
        tail = block[-tail_size:]


def _walk_error(exc):
    raise exc


def scan(target):
    """Inspect regular files without extracting archives; return the number scanned."""
    seen = set()
    count = 0
    if target.is_symlink() or getattr(target, "is_junction", lambda: False)():
        raise ScanError(f"{target}: links are not allowed")
    if target.is_dir():
        for root, dirs, files in os.walk(target, onerror=_walk_error):
            for entry in sorted(dirs + files):
                path = Path(root) / entry
                name = path.relative_to(target).as_posix()
                kind = path.lstat()
                if getattr(path, "is_junction", lambda: False)():
                    raise ScanError(f"{name!r}: junctions are not allowed")
                if stat.S_ISDIR(kind.st_mode):
                    _member_name(name, seen, is_dir=True)
                    continue
                if not stat.S_ISREG(kind.st_mode):
                    raise ScanError(f"{name!r}: not a regular file")
                base = _member_name(name, seen)
                with path.open("rb") as stream:
                    _scan_file(name, base, kind.st_size, stream)
                count += 1
    elif target.is_file() and target.name.lower().endswith(".zip"):
        with zipfile.ZipFile(target) as archive:
            for member in archive.infolist():
                file_type = stat.S_IFMT(member.external_attr >> 16)
                is_dir = member.is_dir()
                if file_type not in (0, stat.S_IFDIR if is_dir else stat.S_IFREG):
                    raise ScanError(f"{member.orig_filename!r}: unsupported ZIP member type")
                base = _member_name(member.orig_filename, seen, is_dir)
                if is_dir:
                    continue
                with archive.open(member) as stream:
                    _scan_file(member.orig_filename, base, member.file_size, stream)
                count += 1
            corrupt = archive.testzip()
            if corrupt is not None:
                raise ScanError(f"{corrupt!r}: invalid ZIP CRC")
    elif target.is_file() and target.name.lower().endswith(".tar.gz"):
        with tarfile.open(target, "r:gz") as archive:
            for member in archive:
                if not (member.isdir() or member.isfile()):
                    raise ScanError(f"{member.name!r}: unsupported TAR member type")
                base = _member_name(member.name, seen, member.isdir())
                if member.isdir():
                    continue
                with archive.extractfile(member) as stream:
                    _scan_file(member.name, base, member.size, stream)
                count += 1
    else:
        raise ScanError("Target must be a directory, ZIP or .tar.gz archive")
    if not count:
        raise ScanError("Bundle has no regular files to scan")
    return count


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", required=True, type=Path, help="directory, ZIP or .tar.gz")
    args = parser.parse_args(argv)
    try:
        count = scan(args.target)
    except (OSError, ValueError, EOFError, RuntimeError, tarfile.TarError,
            zipfile.BadZipFile, zlib.error) as exc:
        print(f"Release leak scan FAILED: {exc}", file=sys.stderr)
        return 1
    print(f"Release leak scan passed: {count} files in {args.target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
