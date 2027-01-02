import QtQuick
import QtQuick.Controls
import org.kde.kirigami as Kirigami

Kirigami.FormLayout {
    id: root

    property alias cfg_Image: imageUrl.text
    property alias cfg_FillMode: fillModeCombo.currentIndex
    property alias cfg_Crossfade: crossfadeCheckBox.checked

    TextField {
        id: imageUrl
        Kirigami.FormData.label: i18n("macOS wallpaper (.heic):")
        placeholderText: i18n("Path to a macOS dynamic wallpaper")
    }

    ComboBox {
        id: fillModeCombo
        Kirigami.FormData.label: i18n("Fill mode:")
        model: [i18n("Stretch"), i18n("Preserve aspect fit"), i18n("Preserve aspect crop"), i18n("Tile")]
    }

    CheckBox {
        id: crossfadeCheckBox
        Kirigami.FormData.label: i18n("Crossfade:")
        text: i18n("Smoothly blend between adjacent frames")
    }
}
