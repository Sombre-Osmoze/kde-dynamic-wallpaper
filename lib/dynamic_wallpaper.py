"""Decode macOS dynamic wallpaper schedules and extract frames.

A macOS dynamic wallpaper is a multi-image HEIC whose schedule lives in XMP
metadata as `apple_desktop:h24` — a base64-encoded binary plist. The plist has
two keys:

  - `ap`  -> { "d": dark frame index, "l": light frame index }
  - `ti`  -> [ { "t": day fraction 0..1, "i": frame index }, ... ]  (time schedule)

The libheif CLI (`heif-convert`) can only decode the primary image, so frame
extraction is done here via pillow_heif (a Pillow plugin over libheif).

Usage:
    python3 dynamic_wallpaper.py schedule <file.heic>
    python3 dynamic_wallpaper.py extract  <file.heic> <outdir> <index> [index...]

Requires: exiftool (schedule), pillow_heif + Pillow (extract).
"""
import base64
import json
import os
import re
import subprocess
import sys


def read_h24(path: str) -> bytes:
    """Return the decoded bplist bytes from the XMP `apple_desktop:h24` field."""
    out = subprocess.run(["exiftool", "-XMP", "-b", path], capture_output=True).stdout
    xmp = out.decode("utf-8", "replace")
    match = re.search(r'apple_desktop:h24="([^"]+)"', xmp)
    if not match:
        sys.exit(f"no apple_desktop:h24 metadata in {path} — not a macOS dynamic wallpaper?")
    return base64.b64decode(match.group(1))


def schedule(path: str) -> dict:
    """Return the wallpaper schedule as a JSON-friendly dict."""
    import plistlib

    obj = plistlib.loads(read_h24(path))
    return {
        "appearance": {"dark": obj["ap"]["d"], "light": obj["ap"]["l"]},
        "frames": [{"t": e["t"], "index": e["i"]} for e in obj["ti"]],
    }


def extract(path: str, outdir: str, indices: list[int]) -> list[dict]:
    """Extract the given frame indexes to PNG and report their dimensions."""
    from pillow_heif import register_heif_opener
    from PIL import Image

    register_heif_opener()
    os.makedirs(outdir, exist_ok=True)

    im = Image.open(path)
    n = getattr(im, "n_frames", 1)
    results = []
    for idx in indices:
        if idx >= n:
            sys.exit(f"frame index {idx} out of range (0..{n - 1})")
        im.seek(idx)
        frame = im.copy()
        out = os.path.join(outdir, f"{idx}.png")
        frame.save(out, "PNG")
        results.append(
            {"index": idx, "path": out, "width": frame.width, "height": frame.height}
        )
    return results


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "schedule":
        print(json.dumps(schedule(sys.argv[2])))
    elif cmd == "extract":
        print(json.dumps(extract(sys.argv[2], sys.argv[3], [int(i) for i in sys.argv[4:]])))
    else:
        sys.exit(__doc__)
