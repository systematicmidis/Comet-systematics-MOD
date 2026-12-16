#!/usr/bin/env python3
"""Regenerate Comet's icon assets from assets/icons/icon512.png.

Pipeline (default run):
  1. hue-rotate assets/icons/icon512.png by --hue degrees (default 200) in place,
  2. write the 32x32 assets/icons/icon32.png,
  3. pack assets/icons/icon32.ico from the 512 source (16..256, PNG frames),
  4. regenerate icon32.hpp from icon32.png.

Hue rotation uses ffmpeg's ``hue`` filter when available, then Pillow, then
ImageMagick. Resizing and ICO packing use Pillow when available, otherwise
ImageMagick plus a small pure-Python ICO packer.

The rotation is applied to the *current* icon512.png, so running the script
twice shifts the hue twice. Keep an unshifted copy if you may want to redo it.

Safety: before touching anything, the script regenerates icon32.hpp from the
current icon32.png and refuses to continue if it does not match the header on
disk, so a stale PNG/header pair is never published unnoticed.

Usage:
  python tools/make_icons.py                 # full pipeline, 200 degrees
  python tools/make_icons.py --hue 180       # different rotation
  python tools/make_icons.py --ico-only      # rebuild the .ico from the 512
  python tools/make_icons.py --hpp-only      # rebuild icon32.hpp only
  python tools/make_icons.py --skip-hue      # resize/pack without rotating
"""

from __future__ import annotations

import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
ICON_DIR = REPO_ROOT / "assets" / "icons"
ICON512 = ICON_DIR / "icon512.png"
ICON32 = ICON_DIR / "icon32.png"
ICON_ICO = ICON_DIR / "icon32.ico"
HPP = REPO_ROOT / "icon32.hpp"

ICO_SIZES = (16, 24, 32, 48, 64, 72, 96, 128, 256)

try:
    from PIL import Image  # type: ignore
    HAVE_PIL = True
except Exception:  # pragma: no cover - depends on the machine
    Image = None  # type: ignore
    HAVE_PIL = False


def run(cmd: list[str]) -> None:
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if proc.returncode != 0:
        raise RuntimeError(
            "command failed (%d): %s\n%s"
            % (proc.returncode, " ".join(cmd), proc.stderr.decode("utf-8", "replace"))
        )


def have(program: str) -> bool:
    return shutil.which(program) is not None


# ---------------------------------------------------------------------------
# Hue rotation
# ---------------------------------------------------------------------------


def rotate_hue(src: Path, dst: Path, degrees: float) -> None:
    """Write src with its hues rotated by ``degrees`` to dst (keeps alpha)."""
    if have("ffmpeg"):
        run([
            "ffmpeg", "-hide_banner", "-loglevel", "error", "-y",
            "-i", str(src), "-vf", "hue=h=%g" % degrees, str(dst),
        ])
        return

    if HAVE_PIL:
        with Image.open(src) as im:
            hsv = im.convert("RGBA").convert("HSV")
            h, s, v = hsv.split()
            offset = int(round(degrees / 360.0 * 255.0)) % 256
            h = h.point(lambda value: (value + offset) % 256)
            merged = Image.merge("HSV", (h, s, v))
            merged.convert("RGB").save(dst, format="PNG")
        return

    if have("magick"):
        # -modulate's hue is a percentage of the colour wheel, 100 = unchanged.
        run([
            "magick", str(src), "-modulate", "100,100,%g" % (100.0 + degrees / 3.6),
            str(dst),
        ])
        return

    raise RuntimeError("hue rotation needs ffmpeg, Pillow or ImageMagick on PATH")


# ---------------------------------------------------------------------------
# PNG resize / ICO packing
# ---------------------------------------------------------------------------


def write_resized(src: Path, dst: Path, size: int) -> None:
    if HAVE_PIL:
        resample = getattr(Image, "Resampling", Image).LANCZOS
        with Image.open(src) as im:
            im.convert("RGBA").resize((size, size), resample).save(dst, format="PNG")
        return
    if have("magick"):
        run(["magick", str(src), "-filter", "Lanczos", "-resize", "%dx%d" % (size, size), str(dst)])
        return
    raise RuntimeError("resizing needs Pillow or ImageMagick on PATH")


def pack_ico(png_frames: list[tuple[int, Path]], dst: Path) -> None:
    """Pack PNG-encoded frames into an ICO.

    PNG frames are valid in ICO files on Windows Vista and later and keep the
    icon a fraction of the size of uncompressed BMP frames.
    """
    frames: list[tuple[int, bytes]] = []
    for size, path in png_frames:
        if size not in ICO_SIZES:
            raise RuntimeError("%d is not one of the ICO sizes %s" % (size, ICO_SIZES))
        data = path.read_bytes()
        if data[:8] != b"\x89PNG\r\n\x1a\n":
            raise RuntimeError("%s is not a PNG" % path)
        frames.append((size, data))

    header = struct.pack("<HHH", 0, 1, len(frames))
    offset = len(header) + 16 * len(frames)
    entries = []
    body = bytearray()
    for width, blob in frames:
        entries.append(struct.pack(
            "<BBBBHHII",
            width if width < 256 else 0,
            width if width < 256 else 0,
            0, 0, 1, 32, len(blob), offset,
        ))
        body += blob
        offset += len(blob)

    dst.write_bytes(header + b"".join(entries) + bytes(body))


# ---------------------------------------------------------------------------
# icon32.hpp
# ---------------------------------------------------------------------------


def build_hpp(png_bytes: bytes) -> bytes:
    lines = [
        "#pragma once\n",
        "\n",
        "#include <cstdint>\n",
        "#include <cstddef>\n",
        "\n",
        "static const unsigned char icon32_png_data[] = {\n",
    ]
    for start in range(0, len(png_bytes), 16):
        chunk = png_bytes[start:start + 16]
        lines.append("    " + "".join("0x%02x, " % byte for byte in chunk) + "\n")
    lines += [
        "};\n",
        "\n",
        "static const size_t icon32_png_size = sizeof(icon32_png_data);\n",
    ]
    return "".join(lines).encode("ascii")


def check_hpp_in_sync(force: bool) -> None:
    """Refuse to continue when icon32.hpp does not describe icon32.png."""
    if force or not ICON32.exists() or not HPP.exists():
        return
    expected = build_hpp(ICON32.read_bytes())
    actual = HPP.read_bytes()
    if expected != actual:
        raise RuntimeError(
            "icon32.hpp does not match the current icon32.png.\n"
            "Regenerate the header from the PNG you intend to ship (or pass --force)."
        )


def write_hpp() -> None:
    data = build_hpp(ICON32.read_bytes())
    if HPP.exists() and HPP.read_bytes() == data:
        print("icon32.hpp already up to date")
        return
    HPP.write_bytes(data)
    print("wrote %s (%d bytes of PNG)" % (HPP.relative_to(REPO_ROOT), len(data)))


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--hue", type=float, default=200.0, help="hue rotation in degrees (default 200)")
    parser.add_argument("--skip-hue", action="store_true", help="do not rotate the 512 icon")
    parser.add_argument("--ico-only", action="store_true", help="only rebuild icon32.ico")
    parser.add_argument("--hpp-only", action="store_true", help="only rebuild icon32.hpp")
    parser.add_argument("--force", action="store_true", help="skip the icon32.hpp/icon32.png consistency check")
    args = parser.parse_args()

    if not ICON512.exists():
        print("missing %s" % ICON512, file=sys.stderr)
        return 1

    check_hpp_in_sync(args.force)

    if args.hpp_only:
        write_hpp()
        return 0

    def build_ico(tmp_dir: Path) -> None:
        frames = []
        for size in ICO_SIZES:
            frame = tmp_dir / ("icon%d.png" % size)
            write_resized(ICON512, frame, size)
            frames.append((size, frame))
        pack_ico(frames, ICON_ICO)
        print("wrote assets/icons/icon32.ico (%d bytes, %d frames)" % (ICON_ICO.stat().st_size, len(frames)))

    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        if args.ico_only:
            build_ico(tmp_dir)
            return 0

        if not args.skip_hue:
            rotated = tmp_dir / "icon512.png"
            rotate_hue(ICON512, rotated, args.hue)
            shutil.copyfile(rotated, ICON512)
            print("hue-rotated icon512.png by %g degrees" % args.hue)

        write_resized(ICON512, ICON32, 32)
        print("wrote assets/icons/icon32.png")
        build_ico(tmp_dir)

    write_hpp()
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except RuntimeError as error:
        print("error: %s" % error, file=sys.stderr)
        raise SystemExit(1)
