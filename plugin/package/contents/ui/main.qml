import QtQuick
import org.kde.plasma.plasmoid
import org.osmoze.plasma.wallpapers.dynamic 1.0

WallpaperItem {
    id: root

    // Engine: loads the macOS HEIC, parses the `apple_desktop:h24` schedule,
    // and advances the snapshot as the day progresses.
    DynamicWallpaper {
        id: engine
        source: root.configuration.Image
        crossfade: root.configuration.Crossfade
    }

    // Two image layers cross-fade via the engine's blend factor,
    // mirroring the Plasma `DayNightWallpaper` approach but for N frames.
    Image {
        id: bottomLayer
        anchors.fill: parent
        source: engine.snapshot.bottom
        fillMode: root.configuration.FillMode
        asynchronous: true
        cache: false
    }
    Image {
        id: topLayer
        anchors.fill: parent
        source: engine.snapshot.top
        fillMode: root.configuration.FillMode
        opacity: engine.snapshot.blendFactor
        asynchronous: true
        cache: false
    }
}
