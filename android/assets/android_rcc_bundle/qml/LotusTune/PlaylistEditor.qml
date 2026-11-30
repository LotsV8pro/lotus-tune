import QtQuick
import QtQuick.Layouts
import "theme.js" as Theme

// List editor: create or edit (name + privacy), in Sonora's style.
// It is self contained: it receives the state through properties and emits
// `submitted` / 
// `deleteRequested`; Main talks to `catalog`.
Item {
    id: pel

    property bool open: false
    property bool createMode: true
    property string playlistId: ""
    property string initialTitle: ""
    property bool initialPrivate: false
    property string pendingVideoId: ""

    signal submitted(var data)
    signal deleteRequested(string id, string title)
    signal canceled()

    visible: opacity > 0
    opacity: open ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Theme.medMs } }

    // Once the user edits a field, a late reply from fetchPlaylistInfo must
    // not overwrite what they typed (or silently flip privacy back).
    property bool userEdited: false

    onOpenChanged: if (open) {
        userEdited = false
        Qt.callLater(function() {
            nameField.text = pel.createMode ? "" : String(pel.initialTitle || "")
            privToggle.priv = pel.initialPrivate
            nameField.forceActiveFocus()
            userEdited = false
        })
    }
    onInitialTitleChanged: if (open && !pel.createMode && !userEdited)
        nameField.text = String(pel.initialTitle || "")
    onInitialPrivateChanged: if (open && !pel.createMode && !userEdited)
        privToggle.priv = pel.initialPrivate

    // Dark background: a click outside cancels.
    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (typeof sfx !== "undefined") sfx.play("tap")
            pel.canceled()
        }
    }

    // Floating island: `Panel` gives the rounded corners and the bright edge
    // that lifts the editor off the background, without shadows nor effects.
    Panel {
        id: card
        anchors.centerIn: parent
        width: Math.min(440, parent.width - 60)
        height: body.implicitHeight + Theme.s6 + Theme.s2
        radius: Theme.rPanel
        antialiasing: true
        scale: pel.open ? 1 : 0.96
        Behavior on scale { NumberAnimation { duration: Theme.medMs; easing.type: Easing.OutCubic } }

        ColumnLayout {
            id: body
            anchors.fill: parent
            anchors.margins: Theme.s5
            spacing: Theme.s4

            // ---- header ----
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2
                Glyph {
                    Layout.preferredWidth: 18
                    Layout.preferredHeight: 18
                    kind: pel.createMode ? "plus" : "pencil"
                    color: Theme.accentOn(Sys.accent, Sys.bg)
                }
                Text {
                    Layout.fillWidth: true
                    text: pel.createMode ? qsTr("Nueva lista") : qsTr("Editar lista")
                    color: Sys.text
                    font.pixelSize: Theme.tLg
                    font.weight: Font.DemiBold
                }
            }

            // ---- name ----
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 42
                radius: Theme.rPill
                antialiasing: true
                color: Sys.bg
                border.width: 1
                border.color: nameField.activeFocus ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.line(Sys.bg, Sys.text)
                Behavior on border.color { ColorAnimation { duration: Theme.fastMs } }

                TextInput {
                    id: nameField
                    anchors.fill: parent
                    anchors.leftMargin: Theme.s3
                    anchors.rightMargin: Theme.s3
                    verticalAlignment: Text.AlignVCenter
                    color: Sys.text
                    font.pixelSize: Theme.tBase
                    clip: true
                    selectByMouse: true
                    onTextChanged: if (pel.open) pel.userEdited = true
                    Keys.onReturnPressed: (e) => { e.accepted = true; pel.submit() }
                    Keys.onEnterPressed: (e) => { e.accepted = true; pel.submit() }
                }
                Text {
                    visible: nameField.text.length === 0
                    anchors.left: parent.left
                    anchors.leftMargin: Theme.s3
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Nombre de la lista")
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.tBase
                }
            }

            // ---- privacy ----
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2

                Text {
                    text: qsTr("Privacidad")
                    color: Theme.tDim(Sys.bg, Sys.text)
                    font.pixelSize: Theme.tMd
                }
                Item { Layout.fillWidth: true }

                Rectangle {
                    id: privToggle
                    property bool priv: false
                    Layout.preferredHeight: Theme.pillH
                    implicitWidth: privLabel.implicitWidth + 26
                    radius: Theme.rPill
                    antialiasing: true
                    color: privToggle.priv ? Sys.accentDim : Theme.sAlt(Sys.bg, Sys.text)
                    border.width: 1
                    border.color: privToggle.priv ? Theme.accentOn(Sys.accent, Sys.bg) : Sys.border
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fastMs } }

                    RowLayout {
                        anchors.centerIn: parent
                        spacing: 7
                        Glyph {
                            width: 13; height: 13
                            kind: privToggle.priv ? "lock" : "user"
                            color: privToggle.priv ? Theme.accentOn(Sys.accent, Sys.bg) : Theme.tDim(Sys.bg, Sys.text)
                        }
                        Text {
                            id: privLabel
                            text: privToggle.priv ? qsTr("Privada") : qsTr("Pública")
                            color: privToggle.priv ? Theme.accentOn(Sys.accent, Sys.bg) : Sys.text
                            font.pixelSize: Theme.tMd
                            font.weight: Font.DemiBold
                        }
                    }
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); pel.userEdited = true; privToggle.priv = !privToggle.priv } }
                }
            }

            // ---- actions ----
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.s2

                Rectangle {
                    visible: !pel.createMode
                    Layout.preferredHeight: 34
                    implicitWidth: delLabel.implicitWidth + 34
                    radius: Theme.rPill
                    antialiasing: true
                    color: delHov.hovered
                           ? Qt.rgba(Sys.danger.r, Sys.danger.g, Sys.danger.b, 0.14)
                           : "transparent"
                    border.width: 1
                    border.color: delHov.hovered ? Sys.danger : Sys.border
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Behavior on border.color { ColorAnimation { duration: Theme.fastMs } }
                    RowLayout {
                        anchors.centerIn: parent
                        spacing: 7
                        Glyph {
                            width: 14; height: 14
                            kind: "trash"
                            color: delHov.hovered ? Sys.danger : Theme.tDim(Sys.bg, Sys.text)
                        }
                        Text {
                            id: delLabel
                            text: qsTr("Eliminar")
                            color: delHov.hovered ? Sys.danger : Theme.tDim(Sys.bg, Sys.text)
                            font.pixelSize: Theme.tMd
                            font.weight: Font.DemiBold
                        }
                    }
                    HoverHandler { id: delHov; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); pel.deleteRequested(pel.playlistId, pel.initialTitle) }
                    }
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    Layout.preferredHeight: 34
                    implicitWidth: cancelLabel.implicitWidth + 34
                    radius: Theme.rPill
                    antialiasing: true
                    color: cancelHov.hovered ? Theme.hover(Sys.surface) : "transparent"
                    border.width: 1
                    border.color: Sys.border
                    Text {
                        id: cancelLabel
                        anchors.centerIn: parent
                        text: qsTr("Cancelar")
                        color: Sys.text
                        font.pixelSize: Theme.tMd
                    }
                    HoverHandler { id: cancelHov; cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: { if (typeof sfx !== "undefined") sfx.play("tap"); pel.canceled() } }
                }

                Rectangle {
                    Layout.preferredHeight: 34
                    implicitWidth: saveLabel.implicitWidth + 40
                    radius: Theme.rPill
                    antialiasing: true
                    enabled: nameField.text.trim().length > 0
                    color: !enabled ? Theme.sAlt(Sys.bg, Sys.text)
                           : (saveHov.hovered ? Qt.lighter(Sys.accent, 1.12) : Sys.accent)
                    Behavior on color { ColorAnimation { duration: Theme.fastMs } }
                    Text {
                        id: saveLabel
                        anchors.centerIn: parent
                        text: pel.createMode ? qsTr("Crear") : qsTr("Guardar")
                        // Legible over ANY accent (on Android it comes from
                        // the wallpaper and can be dark - see theme.js).
                        color: enabled ? Theme.onAccentOf(Sys.accent, Theme.onAccent(Sys.accent))
                                       : Theme.tDim(Sys.bg, Sys.text)
                        font.pixelSize: Theme.tMd
                        font.weight: Font.DemiBold
                    }
                    HoverHandler { id: saveHov; cursorShape: Qt.PointingHandCursor }
                    TapHandler { enabled: nameField.text.trim().length > 0; onTapped: { if (typeof sfx !== "undefined") sfx.play("success"); pel.submit() } }
                }
            }
        }
    }

    function submit() {
        const t = nameField.text.trim()
        if (t.length === 0)
            return
        pel.submitted({
            create: pel.createMode,
            id: pel.playlistId,
            title: t,
            isPrivate: privToggle.priv,
            videoId: pel.pendingVideoId
        })
    }
}
