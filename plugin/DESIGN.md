# Native dynamic wallpaper plugin — design

A Plasma 6.5+ **wallpaper plugin** that loads a macOS dynamic wallpaper
(`.heic`) directly and cross-fades through the full day schedule — the "all-day
dynamic" behaviour macOS has, which the 2-frame day/night folder cannot express.

## Why the split (KPackage + C++ QML plugin)

A Plasma wallpaper is a **QML plugin**. The QML-facing type must be a `QObject`
with MOC metadata — that boundary is C++-only (Swift can't produce it). So:

- `package/` — the KPackage (`Plasma/Wallpaper`): `metadata.json` + QML.
- `src/` — the C++ QML extension exposing `DynamicWallpaper` to QML.

## macOS format (what we parse)

The schedule lives in XMP `apple_desktop:h24` (base64 bplist):

- `ti` → `[ { "t": day fraction 0..1, "i": frame index }, ... ]` (time schedule)
- `si` → solar azimuth/elevation pairs (solar wallpapers)
- `ap` → `{ "d": dark index, "l": light index }`

The HEIC is multi-image (typically 16 frames). The libheif CLI can only decode
the primary image, so frames are decoded via the libheif C/C++ API.

## Engine (`DynamicWallpaper`)

1. `reload()` — open HEIC, decode N frames, parse `h24`, emit schedule.
2. `advance()` — map "now" to a frame pair + blend factor, emit snapshot.
   - **Time** mode: clock → day fraction → interpolate `ti`.
   - **Solar** mode (TODO): QtPositioning → sun az/el → interpolate `si`.
3. QML cross-fades `snapshot.bottom` → `snapshot.top` by `snapshot.blendFactor`.

## Dependencies

- Qt6 (Core/Gui/Qml/Quick) — QML plugin host. Plasma 6 only; no libplasma link
  (the `WallpaperItem` base comes from libplasma's runtime QML plugin).
- `libheif` — HEIC decode.
- `libplist` — parse the `h24` binary plist.
- Qt6 Positioning — solar mode only (not yet implemented).

## Install layout (mirrors `org.kde.image`)

```
~/.local/share/plasma/wallpapers/org.osmoze.dynamic/   # KPackage
~/.local/share/plasma/wallpapers/org.osmoze.dynamic/contents/ui/   # main.qml, config.qml
${KDE_INSTALL_QMLDIR}/org/osmoze/plasma/wallpapers/dynamic/  # libdynamicplugin.so, libdynamicpluginplugin.so, qmldir, qmltypes
```

## Status

- [x] KPackage + QML skeleton (`main.qml` cross-fade, `config.qml` + `config/main.xml`)
- [x] C++ class API (`DynamicWallpaper`) + `QML_ELEMENT` registration + CMake install
- [x] `reload()`: read HEIC frame count + parse `h24` bplist schedule (libheif + libplist)
- [x] frame decode on demand (`decodeFrame`/`frameUrl`, screen-aware cap, file cache)
- [x] colour profile handling (ICC/nclx → QColorSpace → sRGB; Display P3, BT.2020, linear/PQ/HLG)
- [x] cache reuse + atomic PNG writes; serialised single-worker decode (one frame at a time)
- [x] cache pruning (LRU, 512 MB cap across wallpapers)
- [x] `advance()`: time-mode schedule interpolation (t-sorted, midnight wrap)
- [x] worker-thread decode (`QtConcurrent`, generation-guarded)
- [ ] Solar mode (QtPositioning)
