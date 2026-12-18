import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1280
    height: 900
    minimumWidth: 980
    minimumHeight: 720
    visible: true
    title: "hurukey — synth"
    color: theme.background
    property var synthRef: synth
    property var heldNotes: ({})
    property int keyVelocity: 100

    function fmtDb(v) { return (v > -95 ? v.toFixed(1) : "-inf") + " dB" }

    function keyNote(semi) { return 12 * (synth.octave + 1) + semi }

    function pressKey(note, vel) {
        if (heldNotes[note]) return
        heldNotes[note] = true
        heldNotes = heldNotes
        synth.noteOn(note, vel !== undefined ? vel : keyVelocity)
    }
    function releaseKey(note) {
        if (!heldNotes[note]) return
        delete heldNotes[note]
        heldNotes = heldNotes
        synth.noteOff(note)
    }

    function keyForCode(code) {
        switch (code) {
        case Qt.Key_Z: return 0
        case Qt.Key_S: return 1
        case Qt.Key_X: return 2
        case Qt.Key_D: return 3
        case Qt.Key_C: return 4
        case Qt.Key_V: return 5
        case Qt.Key_G: return 6
        case Qt.Key_B: return 7
        case Qt.Key_H: return 8
        case Qt.Key_N: return 9
        case Qt.Key_J: return 10
        case Qt.Key_M: return 11
        case Qt.Key_Q: return 12
        case Qt.Key_2: return 13
        case Qt.Key_W: return 14
        case Qt.Key_3: return 15
        case Qt.Key_E: return 16
        case Qt.Key_R: return 17
        case Qt.Key_5: return 18
        case Qt.Key_T: return 19
        case Qt.Key_6: return 20
        case Qt.Key_Y: return 21
        case Qt.Key_7: return 22
        case Qt.Key_U: return 23
        }
        return -1
    }

    onClosing: function(close) { synth.allNotesOff() }

    Item {
        id: keyCatcher
        anchors.fill: parent
        focus: true

        Keys.onPressed: function(event) {
            if (event.isAutoRepeat) return
            const semi = win.keyForCode(event.key)
            if (semi >= 0) {
                win.pressKey(win.keyNote(semi))
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_Minus) {
                synth.octave = Math.max(0, synth.octave - 1)
                event.accepted = true
            } else if (event.key === Qt.Key_Equal) {
                synth.octave = Math.min(8, synth.octave + 1)
                event.accepted = true
            }
        }
        Keys.onReleased: function(event) {
            if (event.isAutoRepeat) return
            const semi = win.keyForCode(event.key)
            if (semi >= 0) {
                win.releaseKey(win.keyNote(semi))
                event.accepted = true
            }
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // ---------------- header ----------------
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 52
                color: theme.darkerBackground
                border.color: theme.lighterBackground
                border.width: 1

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 12
                    spacing: 10

                    Text {
                        text: "hurukey"
                        font.family: theme.pixelFontFamily
                        font.pixelSize: 20
                        color: theme.accent
                    }
                    Text {
                        text: "polyphonic synth"
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        color: theme.muted
                    }

                    Item { Layout.preferredWidth: 10 }

                    Text {
                        text: "octave"
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        color: theme.muted
                    }
                    Rectangle {
                        objectName: "octaveDown"
                        width: 28; height: 28; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "−"
                               font.family: theme.fontFamily; font.pixelSize: 16; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: synth.octave = Math.max(0, synth.octave - 1) }
                    }
                    Text {
                        objectName: "octaveLabel"
                        text: "C" + synth.octave
                        font.family: "monospace"
                        font.pixelSize: 13
                        color: theme.brightForeground
                        Layout.preferredWidth: 30
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Rectangle {
                        objectName: "octaveUp"
                        width: 28; height: 28; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "+"
                               font.family: theme.fontFamily; font.pixelSize: 16; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: synth.octave = Math.min(8, synth.octave + 1) }
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        text: "keys: Z S X D C V G B H N J M  ·  Q 2 W 3 E R 5 T 6 Y 7 U"
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        color: theme.muted
                        elide: Text.ElideRight
                        Layout.maximumWidth: 430
                    }

                    Rectangle {
                        objectName: "resetButton"
                        width: 92; height: 28; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "init patch"
                               font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: synth.resetParams() }
                    }
                }
            }

            // ---------------- parameter groups ----------------
            Flickable {
                id: flick
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: flow.implicitHeight + 16
                boundsBehavior: Flickable.StopAtBounds

                Flow {
                    id: flow
                    x: 8
                    y: 8
                    width: flick.width - 16
                    spacing: 12

                    Repeater {
                        model: synth.groups
                        delegate: Rectangle {
                            id: groupPanel
                            readonly property int cols: Math.min(4, modelData.controls.length)
                            readonly property int rows: Math.ceil(modelData.controls.length / 4)
                            width: cols * 118 + 20
                            height: 30 + rows * 108 + 8
                            radius: 4
                            color: theme.darkBackground
                            border.color: theme.lighterBackground
                            border.width: 1

                            Text {
                                x: 10; y: 8
                                text: modelData.name
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                                font.letterSpacing: 1.2
                                color: theme.accent
                            }

                            GridLayout {
                                x: 10; y: 30
                                columns: 4
                                columnSpacing: 0
                                rowSpacing: 0

                                Repeater {
                                    model: modelData.controls
                                    delegate: Item {
                                        id: cell
                                        readonly property var c: modelData
                                        width: 118
                                        height: 108

                                        Knob {
                                            objectName: "knob_" + cell.c.key
                                            visible: cell.c.kind === "knob"
                                            label: cell.c.label
                                            from: cell.c.min
                                            to: cell.c.max
                                            decimals: cell.c.decimals
                                            unit: cell.c.unit
                                            logScale: cell.c.log
                                            value: cell.c.value
                                            onEdited: function(v) { synth.setParam(cell.c.key, v) }
                                        }

                                        Column {
                                            visible: cell.c.kind === "choice"
                                            width: parent.width
                                            spacing: 6
                                            anchors.top: parent.top

                                            Text {
                                                width: parent.width
                                                text: cell.c.label
                                                horizontalAlignment: Text.AlignHCenter
                                                font.family: theme.fontFamily
                                                font.pixelSize: 11
                                                color: theme.foreground
                                            }
                                            Flow {
                                                width: parent.width - 14
                                                x: 7
                                                spacing: 4
                                                Repeater {
                                                    model: cell.c.choices
                                                    delegate: Rectangle {
                                                        objectName: "choice_" + cell.c.key + "_" + index
                                                        readonly property bool selected:
                                                            Math.round(cell.c.value) === index
                                                        width: Math.min(96, (cell.width - 14 - 4) / 2)
                                                        height: 26
                                                        radius: 3
                                                        color: selected ? theme.accent : theme.lighterBackground
                                                        border.color: selected ? theme.accent : theme.muted
                                                        Text {
                                                            anchors.centerIn: parent
                                                            text: modelData
                                                            font.family: theme.fontFamily
                                                            font.pixelSize: 10
                                                            color: selected ? theme.darkBackground : theme.foreground
                                                        }
                                                        MouseArea {
                                                            anchors.fill: parent
                                                            cursorShape: Qt.PointingHandCursor
                                                            onClicked: synth.setParam(cell.c.key, index)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ---------------- keyboard ----------------
            Item {
                id: keyboard
                objectName: "keyboard"
                Layout.fillWidth: true
                Layout.preferredHeight: 156
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.bottomMargin: 6

                readonly property int octaves: 2
                readonly property int whiteCount: 7 * octaves
                readonly property real kw: width / whiteCount
                property var whiteSemis: [0, 2, 4, 5, 7, 9, 11]
                property var blackSemis: [1, 3, 6, 8, 10]
                property var blackAfter: [0, 1, 3, 4, 5]

                Rectangle {
                    anchors.fill: parent
                    color: theme.darkerBackground
                    border.color: theme.lighterBackground
                    radius: 4
                }

                // white keys
                Repeater {
                    model: keyboard.whiteCount
                    delegate: Rectangle {
                        readonly property int oct: Math.floor(index / 7)
                        readonly property int semi: keyboard.whiteSemis[index % 7] + 12 * oct
                        readonly property int note: win.keyNote(semi)
                        readonly property bool down: win.heldNotes[note] === true
                        objectName: "key_" + note
                        x: index * keyboard.kw
                        y: 0
                        width: keyboard.kw - 1
                        height: keyboard.height
                        radius: 2
                        color: down ? theme.accent : (mouse.pressed ? theme.lighterBackground : theme.brightForeground)
                        border.color: theme.darkerBackground

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 5
                            text: (semi % 12 === 0) ? synth.noteName(note) : ""
                            font.family: theme.fontFamily
                            font.pixelSize: 10
                            color: down ? theme.darkBackground : theme.muted
                        }
                        MouseArea {
                            id: mouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onPressed: win.pressKey(note)
                            onReleased: win.releaseKey(note)
                            onCanceled: win.releaseKey(note)
                        }
                    }
                }

                // black keys
                Repeater {
                    model: keyboard.octaves * 5
                    delegate: Rectangle {
                        readonly property int oct: Math.floor(index / 5)
                        readonly property int slot: index % 5
                        readonly property int semi: keyboard.blackSemis[slot] + 12 * oct
                        readonly property int note: win.keyNote(semi)
                        readonly property bool down: win.heldNotes[note] === true
                        objectName: "key_" + note
                        x: (oct * 7 + keyboard.blackAfter[slot] + 1) * keyboard.kw
                           - keyboard.kw * 0.3
                        y: 0
                        width: keyboard.kw * 0.6
                        height: keyboard.height * 0.62
                        radius: 2
                        color: down ? theme.accent : (bmouse.pressed ? theme.lighterBackground : theme.darkBackground)
                        border.color: theme.lighterBackground

                        MouseArea {
                            id: bmouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onPressed: win.pressKey(note)
                            onReleased: win.releaseKey(note)
                            onCanceled: win.releaseKey(note)
                        }
                    }
                }
            }

            // ---------------- footer ----------------
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 34
                color: theme.darkerBackground
                border.color: theme.lighterBackground
                border.width: 1

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 12

                    Rectangle {
                        id: chainButton
                        objectName: "chainButton"
                        width: 100; height: 24; radius: 3
                        color: synth.chainOn ? theme.accent : theme.lighterBackground
                        opacity: synth.chainBusy ? 0.6 : 1
                        Text {
                            anchors.centerIn: parent
                            text: "chain: " + (synth.chainBusy ? "…" : (synth.chainOn ? "on" : "off"))
                            font.family: theme.fontFamily; font.pixelSize: 11
                            color: synth.chainOn ? theme.darkBackground : theme.foreground
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: synth.toggleChain()
                        }
                    }

                    Rectangle {
                        visible: synth.racked
                        width: 74; height: 24; radius: 3
                        color: theme.lighterBackground
                        Text { anchors.centerIn: parent; text: "rack slot"
                               font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                    }

                    Text {
                        text: (synth.engineRunning ? "● live" : "○ idle")
                        font.family: theme.fontFamily; font.pixelSize: 11
                        color: synth.engineRunning ? theme.green : theme.muted
                    }
                    Text {
                        text: "out " + win.fmtDb(synth.levelOut) + "  lim " + synth.limiterDb.toFixed(1) + " dB"
                        font.family: "monospace"; font.pixelSize: 11
                        color: theme.brightForeground
                    }
                    Text {
                        text: "voices " + synth.voices
                        font.family: "monospace"; font.pixelSize: 11
                        color: theme.foreground
                    }
                    Text {
                        objectName: "midiStatus"
                        text: synth.midiStatus
                        elide: Text.ElideRight
                        font.family: theme.fontFamily; font.pixelSize: 11
                        color: theme.foreground
                        Layout.maximumWidth: 380
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        objectName: "statusText"
                        text: synth.status !== "" ? synth.status
                            : "click keys or play MIDI · every edit applies live"
                        elide: Text.ElideRight
                        font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted
                        Layout.maximumWidth: 360
                    }
                }
            }
        }
    }
}
