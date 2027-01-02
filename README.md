# kde-dynamic-wallpaper

Native KDE Plasma 6 wallpaper plugin that loads macOS dynamic wallpapers
(`.heic`) directly and cross-fades through the full day schedule.

A macOS dynamic wallpaper is a multi-image HEIC (typically 16 frames) whose
schedule lives in XMP metadata as `apple_desktop:h24` — a base64-encoded
binary plist:

- `ti` → `[ { "t": day fraction 0..1, "i": frame index }, ... ]` (time schedule)
- `si` → solar azimuth/elevation pairs (solar wallpapers)
- `ap` → `{ "d": dark frame index, "l": light frame index }`

Plasma's built-in day/night support only switches between *two* frames keyed to
the theme. This plugin reads the macOS HEIC directly and cross-fades through
all frames across the day, matching macOS's all-day dynamics.

## Build

Dependencies (Plasma 6 / Qt6 / C++17):

```bash
sudo xbps-install extra-cmake-modules libheif-devel libplist-devel
```

```bash
cmake -S plugin/src -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
```

## Install

Two parts: the KPackage (`plugin/package/`) and the QML module
(`libdynamicplugin.so` + `qmldir`). Exact layout in [`plugin/DESIGN.md`](plugin/DESIGN.md).

Then right-click the desktop → **Configure Desktop and Wallpaper…** → choose
the **"Dynamic (HEIC)"** wallpaper type → point it at a macOS `.heic` and pick
a schedule mode (time-of-day / solar).

## Architecture

```
plugin/
├── package/                     KPackage (Plasma/Wallpaper)
│   ├── metadata.json
│   └── contents/ui/
│       ├── main.qml             two-layer cross-fade
│       └── config.qml           pick .heic + mode
└── src/                         C++ QML plugin
    ├── dynamicwallpaper.h/.cpp  DynamicWallpaper engine (QObject)
    ├── plugin.cpp               QQmlExtensionPlugin
    └── CMakeLists.txt
```

Full design in [`plugin/DESIGN.md`](plugin/DESIGN.md).

## Status

- [x] Read HEIC frame count + parse the `h24` schedule (libheif + libplist)
- [x] Frame decode (on demand, screen-aware cap; cache reuse, serialised worker, atomic writes)
- [x] Colour profile handling (HEIC ICC/nclx → QColorSpace → sRGB, e.g. Display P3)
- [x] Cache pruning (LRU, 512 MB cap across wallpapers)
- [x] `advance()` time-mode interpolation (t-sorted, midnight wrap)
- [x] Worker-thread decode (QtConcurrent, generation-guarded)
- [ ] Solar mode (QtPositioning)

## License

GPL-2.0-or-later — see [LICENSE](LICENSE).
