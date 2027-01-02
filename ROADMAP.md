# Roadmap

Ordered next steps for `kde-dynamic-wallpaper`.

## 1. Solar mode

The engine only implements the time-of-day (`ti`) schedule today.

- Parse the **`si`** schedule (solar azimuth/elevation pairs) from the
  `apple_desktop:h24` bplist alongside `ti`.
- Use **QtPositioning** to compute the sun's azimuth/elevation at the user's
  location; map to the nearest `si` entries + blend factor.
- Fall back to time mode when no location is available.
- Re-expose the `Mode` setting (stored as an `int`, mapped to `enum class Mode`)
  in the config UI once solar works.

## 2. Wallpaper selection UI

Config currently exposes a plain text field for the path.

- Replace it with a real file picker (`FileDialog` / `Kirigami`), scoped to
  `.heic`/`.heif`.
- Persist the chosen file as a `file://` URL in `Image` (KConfig `main.xml`).
- Add a live preview / thumbnail and validation feedback (surface the engine's
  `error` property).

## 3. Other dynamic wallpaper formats

Research done via browse (DuckDuckGo, 2027-01): besides macOS HEIC, the main
dynamic-wallpaper ecosystems are:

| Format | Notes | Relevance |
|---|---|---|
| GNOME slideshow XML | `<background>` with timed `<static>`/`<transition>` entries | importer or a GNOME port |
| GNOME day/night | `picture-uri` + `picture-uri-dark` | two-frame, analogous to Plasma day/night |
| Windows | no native time-of-day; Windows Spotlight / Bing daily image | niche |
| Live wallpapers (video) | `.mov`/`.mp4` via Wallpaper Engine, iOS/Android live wallpapers | out of scope (needs video decode) |
| KDE slideshow / POTD | `org.kde.slideshow`, `org.kde.potd` | already native |

Decision point: add a **converter/importer** for GNOME XML (and optionally a
generic "multi-image + schedule" KPackage) so the plugin isn't HEIC-only.

## 4. Publishing

- KDE Store: metadata polish (preview image, long description), license already
  `GPL-2.0-or-later`.
- Packaging: an install script and a `kpackagetool6` (`Plasma/Wallpaper`) flow;
  document user (`~/.local/share/plasma/wallpapers/`) vs system install.
- Tag a release + GitHub release notes; README install/usage polish.

## 5. HDR (deferred, conditional)

True HDR wallpaper is gated on **KWin running in HDR mode** on an HDR output
(Wayland `color-management` protocol + per-output HDR profile). Even then, the
whole plasmashell surface must be HDR (one colour space per window — no
per-`Image` HDR), so the desktop itself must switch to HDR rendering.

When that lands it needs, in this plugin:
- decode 16-bit (`heif_chroma_interleaved_RRGGBB_LE` → `QImage::Format_RGBA16FPx4`/`RGBX64`),
- keep `QColorSpace(Bt2020, St2084/Hlg)` instead of converting to sRGB,
- request an HDR surface via `QSurfaceFormat::setColorSpace`.

Until then the plugin outputs sRGB SDR (KWin tone-maps it), which is what the
rest of the SDR desktop does too.

