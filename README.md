# kde-dynamic-wallpaper

Convert macOS dynamic wallpapers (`.heic`) into KDE Plasma 6.5+ native day/night
wallpapers.

A macOS dynamic wallpaper is a multi-image HEIC whose schedule lives in XMP
metadata as `apple_desktop:h24` — a base64-encoded binary plist with two keys:

- `ap` → `{ "d": dark frame index, "l": light frame index }`
- `ti` → `[ { "t": day fraction 0..1, "i": frame index }, ... ]` (time schedule)

Plasma 6.5+ ships native day/night wallpaper support (no plugin needed): a folder
with `metadata.json` plus `contents/images/` and `contents/images_dark/`, keyed to
the light/dark theme and cross-faded across the day. This tool extracts the macOS
light/dark frames and emits that folder.

## Requirements

- `nushell`
- `python3` (3.10+)
- `exiftool` — reads the XMP schedule
- `pillow-heif` + `Pillow` — extracts HEIC frames (the `libheif` CLI can only
  decode the primary image)

Void Linux:

```bash
sudo xbps-install nushell exiftool python3-Pillow python3-pillow_heif
```

## Usage

```bash
nu converter.nu "City Anime.heic"                  # -> out/City Anime/
nu converter.nu "City Anime.heic" --out ~/.local/share/wallpapers
```

The `--name` flag overrides the wallpaper name (defaults to the input stem).

## Output

```
<name>/
├── metadata.json           {"KPlugin": {"Id": "<slug>", "Name": "<name>"}}
└── contents/
    ├── images/             <WxH>.png   (light / day frame)
    └── images_dark/        <WxH>.png   (dark / night frame)
```

## Install & apply

```bash
mkdir -p ~/.local/share/wallpapers
cp -r "out/City Anime" ~/.local/share/wallpapers/
```

Then right-click the desktop → **Configure Desktop and Wallpaper…**, choose the
**Image** wallpaper type, select the wallpaper, and set the **"Switch dynamic
wallpapers"** mode to **"Based on the day-night cycle"**.

## Roadmap

- [x] Convert macOS `.heic` → Plasma 6.5 day/night folder (2 frames)
- [ ] Native Plasma wallpaper plugin that loads the full macOS 16-frame schedule
      (`ti` / solar `si`) for true all-day dynamics — see the C++/QML plugin plan
- [ ] Solar (sun-position) scheduling via QtPositioning
- [ ] Swift converter using `Foundation.PropertyListSerialization`

## License

GPL-2.0-or-later — see [LICENSE](LICENSE).
