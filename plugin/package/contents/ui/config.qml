import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.osmoze.plasma.wallpapers.dynamic 1.0

Kirigami.FormLayout {
    id: root

    property alias cfg_Image: imageUrl.text
    property alias cfg_FillMode: fillModeCombo.currentIndex
    property alias cfg_Crossfade: crossfadeCheckBox.checked

    // Live preview engine — decodes the current frame off the GUI thread.
    DynamicWallpaper {
        id: preview
        source: imageUrl.text
    }

    RowLayout {
        Kirigami.FormData.label: i18n("macOS wallpaper (.heic):")
        spacing: Kirigami.Units.smallSpacing

        TextField {
            id: imageUrl
            Layout.fillWidth: true
            placeholderText: i18n("Path to a macOS dynamic wallpaper")
        }
        Button {
            text: i18n("Choose…")
            onClicked: fileDialog.open()
        }
    }

    Image {
        id: thumbnail
        Kirigami.FormData.label: i18n("Preview:")
        Layout.preferredWidth: 240
        Layout.preferredHeight: 135
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        cache: false
        source: preview.snapshot.bottom
        visible: thumbnail.source.toString() !== ""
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

    FileDialog {
        id: fileDialog
        title: i18n("Choose a macOS dynamic wallpaper")
        nameFilters: [i18n("Dynamic wallpapers (*.heic *.heif)"), i18n("All files (*)")]
        onAccepted: imageUrl.text = fileDialog.selectedFile.toLocalFile()
    }
}
