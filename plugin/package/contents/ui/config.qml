import QtQuick
import QtQuick.Controls
import org.kde.kirigami as Kirigami

Kirigami.FormLayout {
    id: root

    property alias cfg_Image: imageUrl.text
    property alias cfg_Mode: modeCombo.currentIndex

    TextField {
        id: imageUrl
        Kirigami.FormData.label: i18n("macOS wallpaper (.heic):")
        placeholderText: i18n("Path to a macOS dynamic wallpaper")
    }

    ComboBox {
        id: modeCombo
        Kirigami.FormData.label: i18n("Schedule mode:")
        model: [i18n("Time of day"), i18n("Solar (sun position)")]
    }
}
