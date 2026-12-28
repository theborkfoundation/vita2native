#!/usr/bin/env python3
"""Build a minimal static armhf FFmpeg with zig cc.

The loader decodes SceAvPlayer movies (H.264 + AAC in MP4) through a small,
statically linked FFmpeg. Only the MOV demuxer, the H.264 and AAC decoders and
parsers, and libswresample are enabled: no network, programs, filters, device
drivers or other codecs. That keeps the archive small and LGPL-only instead of
pulling Debian's full libavcodec and its external library dependencies.

The release is pinned below and unpacked/built under build/ffmpeg-armhf, beside
the armhf sysroot from tools/debian-sysroot.py. Re-running skips the build when
the prefix is already populated for this release.

    tools/ffmpeg-armhf.py             # build once
    tools/ffmpeg-armhf.py --rebuild   # force a clean rebuild
"""

import argparse
import hashlib
import os
import pathlib
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import urllib.request

FFMPEG_VERSION = "8.1.4"
FFMPEG_SHA256 = "8155bdaf6640bfcec206d543a152832d1737a225eb64edf7d9e4f912f0f04bac"
FFMPEG_URL = "https://ffmpeg.org/releases/ffmpeg-%s.tar.xz" % FFMPEG_VERSION

ROOT = pathlib.Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
CACHE = BUILD / "ffmpeg-cache"
SRC_ROOT = BUILD / "ffmpeg-src"
SRC = SRC_ROOT / ("ffmpeg-%s" % FFMPEG_VERSION)
PREFIX = BUILD / "ffmpeg-armhf"
SYSROOT = BUILD / "sysroot-armhf"
TOOLCHAIN = BUILD / "ffmpeg-toolchain"
MARKER = PREFIX / (".ffmpeg-%s" % FFMPEG_VERSION)


def log(message):
    print(message, flush=True)


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def fetch(url, dest):
    if dest.exists() and dest.stat().st_size > 0:
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    partial = dest.with_suffix(dest.suffix + ".part")
    log("downloading %s" % url)
    with urllib.request.urlopen(url, timeout=120) as response, open(partial, "wb") as out:
        shutil.copyfileobj(response, out)
    os.replace(partial, dest)


def ensure_source(rebuild):
    if rebuild and SRC.exists():
        shutil.rmtree(SRC)
    if (SRC / "configure").is_file():
        return

    tarball = CACHE / ("ffmpeg-%s.tar.xz" % FFMPEG_VERSION)
    fetch(FFMPEG_URL, tarball)
    actual = sha256(tarball)
    if actual != FFMPEG_SHA256:
        raise SystemExit("ffmpeg tarball SHA-256 mismatch: %s (expected %s)" % (actual, FFMPEG_SHA256))

    if SRC_ROOT.exists():
        shutil.rmtree(SRC_ROOT)
    SRC_ROOT.mkdir(parents=True, exist_ok=True)
    log("unpacking ffmpeg-%s" % FFMPEG_VERSION)
    with tarfile.open(tarball, "r:xz") as archive:
        archive.extractall(SRC_ROOT)


def write_wrapper(zig):
    TOOLCHAIN.mkdir(parents=True, exist_ok=True)
    wrapper = TOOLCHAIN / "cc"
    # FFmpeg's ARM configure spells the CPU cortex-a7; zig cc expects
    # cortex_a7. Rotate the argument list once to translate it without bash.
    script = (
        "#!/bin/sh\n"
        "n=$#\n"
        "i=0\n"
        'while [ "$i" -lt "$n" ]; do\n'
        '    arg=$1\n'
        "    shift\n"
        '    drop=0\n'
        '    case "$arg" in\n'
        '        -mcpu=cortex-*) arg="-mcpu=cortex_${arg#-mcpu=cortex-}" ;;\n'
        "        -march=armv7-a) drop=1 ;;\n"
        "    esac\n"
        '    if [ "$drop" -eq 0 ]; then\n'
        '        set -- "$@" "$arg"\n'
        "    fi\n"
        "    i=$((i + 1))\n"
        "done\n"
        "exec %s cc -target arm-linux-gnueabihf --sysroot=%s -mcpu=cortex_a7 \"$@\"\n"
        % (shlex.quote(zig), shlex.quote(str(SYSROOT)))
    )
    wrapper.write_text(script)
    wrapper.chmod(0o755)
    return wrapper


def configure_rebuild():
    if MARKER.exists():
        log("armhf FFmpeg %s already built at %s" % (FFMPEG_VERSION, PREFIX))
        return False

    if not (SYSROOT / "usr/include/SDL2/SDL.h").is_file():
        raise SystemExit(
            "No armhf sysroot at %s; run tools/debian-sysroot.py first." % SYSROOT
        )

    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig is not on PATH")
    return True


def run(args, cwd=None):
    log(" ".join(args))
    subprocess.run(args, cwd=str(cwd) if cwd else None, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rebuild", action="store_true", help="discard the cached source and build")
    args = parser.parse_args()

    if not configure_rebuild() and not args.rebuild:
        return
    if args.rebuild:
        for path in (PREFIX, SRC):
            if path.exists():
                shutil.rmtree(path)

    zig = shutil.which("zig")
    if not zig:
        raise SystemExit("zig is not on PATH")
    if not (SYSROOT / "usr/include/SDL2/SDL.h").is_file():
        raise SystemExit("No armhf sysroot at %s; run tools/debian-sysroot.py first." % SYSROOT)

    ensure_source(args.rebuild)
    wrapper = write_wrapper(zig)

    configure = [
        "./configure",
        "--prefix=%s" % PREFIX,
        "--target-os=linux",
        "--arch=arm",
        "--cpu=cortex-a7",
        "--enable-cross-compile",
        "--cc=%s" % wrapper,
        "--ar=zig ar",
        "--ranlib=zig ranlib",
        "--nm=zig nm",
        "--strip=zig strip",
        "--enable-static",
        "--disable-shared",
        "--disable-programs",
        "--disable-doc",
        "--disable-debug",
        "--disable-autodetect",
        "--disable-everything",
        "--disable-avdevice",
        "--disable-avfilter",
        "--disable-swscale",
        "--disable-network",
        "--enable-avformat",
        "--enable-avcodec",
        "--enable-avutil",
        "--enable-swresample",
        "--enable-demuxer=mov",
        "--enable-decoder=h264,aac",
        "--enable-parser=h264,aac",
    ]
    run(configure, cwd=SRC)

    # The sysroot's glibc exports the legacy sysctl symbol but has no
    # <sys/sysctl.h>, so FFmpeg's link-only check wrongly enables it.
    config_h = SRC / "config.h"
    text = config_h.read_text()
    patched = re.sub(r"(?m)^#define HAVE_SYSCTL 1$", "#define HAVE_SYSCTL 0", text)
    if patched != text:
        config_h.write_text(patched)

    jobs = str(max(1, os.cpu_count() or 4))
    run(["make", "-j", jobs], cwd=SRC)
    run(["make", "install"], cwd=SRC)

    license_src = SRC / "COPYING.LGPLv2.1"
    if license_src.is_file():
        shutil.copy2(license_src, PREFIX / "COPYING.LGPLv2.1")

    MARKER.write_text("ffmpeg %s\n" % FFMPEG_VERSION)
    log("built FFmpeg %s at %s" % (FFMPEG_VERSION, PREFIX))


if __name__ == "__main__":
    main()
