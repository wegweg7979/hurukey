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
    property var heldByKey: ({})   // computer key code -> note pressed at the time
    property var extNotes: ({})    // notes held via external MIDI (activity signal)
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
    function releaseAllKeys() {
        for (const k in heldNotes)
            synth.noteOff(parseInt(k))
        heldNotes = ({})
        heldByKey = ({})
    }
    function setExtNote(note, on) {
        if (on) extNotes[note] = true
        else delete extNotes[note]
        extNotes = extNotes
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

    // Light the on-screen keys for notes played on a real MIDI keyboard too.
    Connections {
        target: synth
        function onNoteActivity(note, on) { win.setExtNote(note, on) }
    }

    Item {
        id: keyCatcher
        anchors.fill: parent
        focus: true

        // Losing focus while a key is down can swallow the key release;
        // silence everything we are holding instead of droning forever.
        onActiveFocusChanged: if (!activeFocus) win.releaseAllKeys()

        Keys.onPressed: function(event) {
            if (event.isAutoRepeat) return
            const semi = win.keyForCode(event.key)
            if (semi >= 0) {
                const note = win.keyNote(semi)
                // Remember the note for this key code: the octave can be
                // changed while the key is held, and the release must
                // target the note that was actually pressed.
                win.heldByKey[event.key] = note
                win.pressKey(note)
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
                const pressed = win.heldByKey[event.key]
                delete win.heldByKey[event.key]
                win.releaseKey(pressed !== undefined ? pressed : win.keyNote(semi))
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
                            // Choice cells grow with their button count
                            // (label + 2 buttons per row at 26px + spacing);
                            // panel height sums the tallest cell per row.
                            function cellHeight(c) {
                                if (c.kind !== "choice") return 108
                                return 24 + Math.ceil(c.choices.length / 2) * 30
                            }
                            readonly property real contentHeight: {
                                let total = 0
                                for (let r = 0; r < rows; ++r) {
                                    let mx = 108
                                    const end = Math.min((r + 1) * cols, modelData.controls.length)
                                    for (let c = r * cols; c < end; ++c)
                                        mx = Math.max(mx, cellHeight(modelData.controls[c]))
                                    total += mx
                                }
                                return total
                            }
                            width: cols * 118 + 20
                            height: 30 + contentHeight + 8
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
                                        height: groupPanel.cellHeight(cell.c)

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
                                            defValue: cell.c.def !== undefined ? cell.c.def : 0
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
                                                            width: parent.width - 4
                                                            text: modelData
                                                            elide: Text.ElideRight
                                                            horizontalAlignment: Text.AlignHCenter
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

            // ---------------- arpeggiator presets ----------------
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 88
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.bottomMargin: 4
                radius: 4
                color: theme.darkBackground
                border.color: theme.lighterBackground
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: "ARPEGGIATOR PRESETS"
                            font.family: theme.fontFamily
                            font.pixelSize: 11
                            font.letterSpacing: 1.2
                            color: theme.accent
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            objectName: "arpStatus"
                            text: (synth.arpOn ? synth.arpPresetName : "arp off")
                                  + "  ·  held " + synth.arpHeld
                                  + "  ·  " + (synth.arpNote >= 0 ? synth.noteName(synth.arpNote) : "—")
                            font.family: "monospace"
                            font.pixelSize: 11
                            color: theme.brightForeground
                        }
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: 6

                        Repeater {
                            model: synth.arpPresets
                            delegate: Rectangle {
                                objectName: "arpPreset_" + index
                                readonly property bool selected:
                                    synth.arpPresetName === modelData && synth.arpOn
                                width: presetLabel.implicitWidth + 18
                                height: 26
                                radius: 3
                                color: selected ? theme.accent : theme.lighterBackground
                                border.color: selected ? theme.accent : theme.muted
                                border.width: 1
                                Text {
                                    id: presetLabel
                                    anchors.centerIn: parent
                                    text: modelData
                                    font.family: theme.fontFamily
                                    font.pixelSize: 11
                                    color: selected ? theme.darkBackground : theme.foreground
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: synth.applyArpPreset(index)
                                }
                            }
                        }
                    }
                }
            }

            // ---------------- spectrum ----------------
            // The plugin already computes and publishes in/out spectra;
            // draw them instead of throwing the analysis away.
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 54
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.bottomMargin: 4

                Rectangle {
                    anchors.fill: parent
                    color: theme.darkerBackground
                    border.color: theme.lighterBackground
                    radius: 4
                }
                Canvas {
                    id: spectrum
                    objectName: "spectrum"
                    anchors.fill: parent

                    function frac(db) {
                        const f = (db + 120) / 120
                        return Math.max(0, Math.min(1, f))
                    }
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const inB = synth.inSpectrum || []
                        const outB = synth.outSpectrum || []
                        const n = Math.min(inB.length, outB.length)
                        if (n < 1 || width < 2 || height < 2) return
                        const bw = width / n
                        for (let i = 0; i < n; ++i) {
                            const ih = frac(inB[i]) * (height - 6)
                            if (ih > 1) {
                                ctx.fillStyle = theme.muted
                                ctx.fillRect(i * bw, height - ih, bw, ih)
                            }
                            const oh = frac(outB[i]) * (height - 6)
                            if (oh > 1) {
                                ctx.fillStyle = theme.accent
                                ctx.fillRect(i * bw + bw * 0.15, height - oh, bw * 0.7, oh)
                            }
                        }
                    }
                    Connections {
                        target: synth
                        function onMeterChanged() { spectrum.requestPaint() }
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
                        readonly property bool down: win.heldNotes[note] === true || win.extNotes[note] === true || synth.arpNote === note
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
                        readonly property bool down: win.heldNotes[note] === true || win.extNotes[note] === true || synth.arpNote === note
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
                Layout.preferredHeight: 66
                color: theme.darkerBackground
                border.color: theme.lighterBackground
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 32
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
                        spacing: 8
                        Text { text: "in"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted }
                        ComboBox {
                            id: inputPicker
                            objectName: "inputPicker"
                            enabled: !synth.racked
                            opacity: synth.racked ? 0.45 : 1.0
                            Layout.preferredWidth: 250
                            model: synth.inputLabels
                            // The widget writes currentIndex itself on
                            // activation, which kills a plain `currentIndex:`
                            // binding — then a failed switch (or a change made
                            // from the CLI) could never be reflected back. A
                            // Binding object survives that write, so the
                            // picker keeps tracking the model.
                            Binding {
                                target: inputPicker
                                property: "currentIndex"
                                value: synth.inputIndex
                                restoreMode: Binding.RestoreNone
                            }
                            onActivated: synth.setInputIndex(currentIndex)
                            font.family: theme.fontFamily; font.pixelSize: 12
                            background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                            contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: inputPicker.displayText; font.family: theme.fontFamily; font.pixelSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                            popup: Popup { y: inputPicker.height; width: inputPicker.width; padding: 1
                                background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                                contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: inputPicker.delegateModel; currentIndex: inputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                        }
                        Text { text: "out"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.muted }
                        ComboBox {
                            id: outputPicker
                            objectName: "outputPicker"
                            enabled: !synth.racked
                            opacity: synth.racked ? 0.45 : 1.0
                            Layout.preferredWidth: 250
                            model: synth.outputLabels
                            Binding {
                                target: outputPicker
                                property: "currentIndex"
                                value: synth.outputIndex
                                restoreMode: Binding.RestoreNone
                            }
                            onActivated: synth.setOutputIndex(index)
                            font.family: theme.fontFamily; font.pixelSize: 12
                            background: Rectangle { color: theme.lighterBackground; radius: 3; border.color: theme.muted }
                            contentItem: Text { leftPadding: 8; verticalAlignment: Text.AlignVCenter; text: outputPicker.displayText; font.family: theme.fontFamily; font.pixelSize: 12; color: theme.brightForeground; elide: Text.ElideRight }
                            popup: Popup { y: outputPicker.height; width: outputPicker.width; padding: 1
                                background: Rectangle { color: theme.darkBackground; border.color: theme.muted }
                                contentItem: ListView { implicitHeight: Math.min(360, contentHeight); clip: true; model: outputPicker.delegateModel; currentIndex: outputPicker.highlightedIndex; ScrollIndicator.vertical: ScrollIndicator {} } }
                        }
                        Rectangle {
                            objectName: "devicesRefresh"
                            enabled: !synth.racked
                            opacity: synth.racked ? 0.45 : 1.0
                            width: 74; height: 24; radius: 3
                            color: theme.lighterBackground
                            Text { anchors.centerIn: parent; text: "refresh"; font.family: theme.fontFamily; font.pixelSize: 11; color: theme.foreground }
                            MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: synth.refreshDevices() }
                        }
                        Item { Layout.fillWidth: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        Layout.leftMargin: 12
                        Layout.rightMargin: 12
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
                        id: bypassButton
                        objectName: "bypassButton"
                        visible: synth.chainOn
                        width: 104; height: 24; radius: 3
                        color: synth.chainBypassed ? theme.yellow : theme.lighterBackground
                        opacity: synth.chainBusy ? 0.6 : 1
                        Text { anchors.centerIn: parent
                               text: "bypass: " + (synth.chainBypassed ? "on" : "off")
                               font.family: theme.fontFamily; font.pixelSize: 11
                               color: synth.chainBypassed ? theme.darkBackground : theme.foreground }
                        MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor
                            onClicked: synth.toggleChainBypass() }
                    }


                    Text {
                        visible: synth.racked
                        objectName: "rackHint"
                        text: "slot " + (synth.rackSlot + 1) + " — in/out follow the chain (routing is set in hururack)"
                        font.family: theme.fontFamily; font.pixelSize: 11
                        color: theme.yellow
                    }

                    Text {
                        text: (synth.engineRunning ? "● live" : "○ idle")
                        font.family: theme.fontFamily; font.pixelSize: 11
                        color: synth.engineRunning ? theme.green : theme.muted
                    }
                    Text {
                        text: "in " + win.fmtDb(synth.levelIn) + "  out " + win.fmtDb(synth.levelOut) + "  lim " + synth.limiterDb.toFixed(1) + " dB"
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
}
