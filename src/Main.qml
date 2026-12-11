import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 680
    minimumWidth: 460
    minimumHeight: 180
    visible: true
    title: backend.fileName.length > 0
           ? (backend.dirty ? backend.fileName + " • OmaCue" : backend.fileName + " — OmaCue")
           : (backend.dirty ? qsTr("Untitled") + " • OmaCue" : "OmaCue")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // 0 = Prompt mode, 1 = Edit mode.
    property int mode: 0
    onModeChanged: {
        if (mode === 0) {
            editorArea.focus = false
            promptPage.forceActiveFocus()
        } else {
            editorArea.forceActiveFocus()
        }
    }
    // Pending action after confirming unsaved changes: "", "quit", "open", "new".
    property string pendingAction: ""
    property bool allowClose: false
    property int savedNormalWidth: 960
    property int savedNormalHeight: 680

    readonly property bool typing: win.mode === 1 || unsavedDialog.opened || help.opened || micPopup.opened
    readonly property color surfaceColor: theme.colors.lighter_background || theme.background
    readonly property color borderColor: theme.colors.selection || theme.foreground
    readonly property color mutedColor: Qt.alpha(theme.foreground, 0.62)
    readonly property color dangerColor: theme.colors.red || "#e06c75"

    readonly property real guideRatio: backend.compactMode ? 0.08 : 0.30
    readonly property real sideMarginFraction: backend.marginLevel === 0 ? 0.06
                                              : (backend.marginLevel === 1 ? 0.14 : 0.24)
    readonly property real maxScroll: Math.max(0, prompterFlick.contentHeight - prompterFlick.height)
    readonly property real progress: maxScroll > 0 ? Math.min(1, Math.max(0, prompterFlick.contentY / maxScroll)) : 0
    readonly property int remainingSeconds: Math.max(0, Math.round(backend.estimatedSeconds * (1 - progress)))

    function formatClock(totalSeconds, langTag) {
        // Reading langTag ensures bindings re-evaluate when the language changes.
        const _ = langTag
        const mins = Math.floor(totalSeconds / 60)
        const secs = totalSeconds % 60
        const loc = Qt.locale()
        const secStr = secs < 10 ? "0" + secs.toLocaleString(loc, 'f', 0) : secs.toLocaleString(loc, 'f', 0)
        return mins.toLocaleString(loc, 'f', 0) + ":" + secStr
    }

    function requestAction(action) {
        if (backend.dirty) {
            win.pendingAction = action
            unsavedDialog.open()
            return
        }
        runAction(action)
    }

    function runAction(action) {
        if (action === "quit") {
            win.allowClose = true
            Qt.quit()
        } else if (action === "open") {
            backend.openFile()
        } else if (action === "new") {
            backend.newScript()
            win.mode = 1
        }
    }

    function nudgeScroll(deltaPx) {
        prompterFlick.contentY = Math.max(0, Math.min(win.maxScroll, prompterFlick.contentY + deltaPx))
    }

    onClosing: function(close) {
        if (!win.allowClose && backend.dirty) {
            close.accepted = false
            win.pendingAction = "quit"
            unsavedDialog.open()
        }
    }

    Connections {
        target: backend
        function onResetRequested() {
            prompterFlick.contentY = 0
        }
        function onCompactModeChanged() {
            // On Hyprland, Backend manages floating/tiling geometry via hyprctl
            // so QML does not fight the compositor and cause flutter.
            if (backend.hyprlandManaged)
                return
            if (backend.compactMode) {
                win.savedNormalWidth = win.width
                win.savedNormalHeight = win.height
                win.width = 520
                win.height = 210
            } else {
                win.width = Math.max(640, win.savedNormalWidth)
                win.height = Math.max(460, win.savedNormalHeight)
            }
        }
        function onScriptChanged() {
            if (editorArea.text !== backend.script)
                editorArea.text = backend.script
        }
    }

    FrameAnimation {
        id: scrollAnimation
        running: backend.playing && win.mode === 0
        onTriggered: {
            if (win.maxScroll <= 0) {
                backend.pause()
                return
            }
            if (backend.wordTrackingActive) {
                const targetRect = scriptText.positionToRectangle(backend.currentCharOffset)
                const targetY = Math.max(0, Math.min(win.maxScroll, targetRect.y))
                const diff = targetY - prompterFlick.contentY
                if (Math.abs(diff) > 0.5)
                    prompterFlick.contentY += diff * Math.min(1.0, frameTime * 7.5)
                return
            }
            const spokenHeight = Math.max(1, scriptText.implicitHeight)
            const durationSec = Math.max(1, backend.estimatedSeconds)
            const pxPerSec = spokenHeight / durationSec
            const nextY = prompterFlick.contentY + pxPerSec * backend.scrollFactor * frameTime
            if (nextY >= win.maxScroll) {
                prompterFlick.contentY = win.maxScroll
                backend.pause()
            } else {
                prompterFlick.contentY = nextY
            }
        }
    }

    // Prompt-mode single-key shortcuts (disabled while typing in editor or dialogs).
    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: backend.togglePlay() }
    Shortcut { sequence: "R"; enabled: !win.typing; onActivated: backend.reset() }
    Shortcut { sequence: "V"; enabled: !win.typing; onActivated: backend.toggleVoiceFollow() }
    Shortcut { sequence: "I"; enabled: !win.typing; onActivated: micPopup.opened ? micPopup.close() : micPopup.open() }
    Shortcut { sequence: "C"; enabled: !win.typing; onActivated: backend.toggleCompactMode() }
    Shortcut { sequence: "G"; enabled: !win.typing; onActivated: backend.toggleGuide() }
    Shortcut { sequence: "M"; enabled: !win.typing; onActivated: backend.cycleMargins() }
    Shortcut { sequence: "+"; enabled: !win.typing; onActivated: backend.increaseWpm() }
    Shortcut { sequence: "="; enabled: !win.typing; onActivated: backend.increaseWpm() }
    Shortcut { sequence: "-"; enabled: !win.typing; onActivated: backend.decreaseWpm() }
    Shortcut { sequence: "]"; enabled: !win.typing; onActivated: backend.increaseFontSize() }
    Shortcut { sequence: "["; enabled: !win.typing; onActivated: backend.decreaseFontSize() }
    Shortcut { sequence: "Up"; enabled: !win.typing; onActivated: win.nudgeScroll(-80) }
    Shortcut { sequence: "Down"; enabled: !win.typing; onActivated: win.nudgeScroll(80) }
    Shortcut { sequence: "E"; enabled: !win.typing; onActivated: { backend.pause(); win.mode = 1; editorArea.forceActiveFocus() } }
    Shortcut { sequence: "O"; enabled: !win.typing; onActivated: win.requestAction("open") }
    Shortcut { sequence: "S"; enabled: !win.typing; onActivated: backend.saveFile() }
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: win.requestAction("quit") }

    // Global / editor-safe shortcuts.
    Shortcut { sequence: "Ctrl+O"; enabled: !unsavedDialog.opened; onActivated: win.requestAction("open") }
    Shortcut { sequence: "Ctrl+S"; enabled: !unsavedDialog.opened; onActivated: backend.saveFile() }
    Shortcut { sequence: "Ctrl+Shift+S"; enabled: !unsavedDialog.opened; onActivated: backend.saveFileAs() }
    Shortcut { sequence: "Ctrl+N"; enabled: !unsavedDialog.opened; onActivated: win.requestAction("new") }
    Shortcut { sequence: "Ctrl+Q"; enabled: !unsavedDialog.opened; onActivated: win.requestAction("quit") }
    Shortcut { sequence: "F1"; enabled: !unsavedDialog.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; enabled: !unsavedDialog.opened; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Escape"; enabled: win.mode === 1 && !unsavedDialog.opened && !help.opened; onActivated: win.mode = 0 }
    Shortcut { sequence: "Ctrl+Return"; enabled: win.mode === 1 && !unsavedDialog.opened && !help.opened; onActivated: win.mode = 0 }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Error banner (only shown when something fails, such as mic or file I/O).
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: errorRow.implicitHeight + 16
                visible: backend.errorMessage.length > 0
                color: Qt.alpha(win.dangerColor, 0.18)

                RowLayout {
                    id: errorRow
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 12

                    Label {
                        objectName: "errorLabel"
                        Layout.fillWidth: true
                        text: backend.errorMessage
                        color: win.dangerColor
                        wrapMode: Text.Wrap
                    }

                    Button {
                        text: qsTr("Dismiss")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.clearError()
                    }
                }
            }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: win.mode

                // Page 0: Teleprompter Mode
                Item {
                    id: promptPage

                    HoverHandler {
                        id: promptHover
                    }

                    readonly property bool hideTopChrome: backend.compactMode && backend.playing && !promptHover.hovered
                    readonly property real chromeOpacity: !backend.playing || promptHover.hovered
                                                          ? 1.0
                                                          : (backend.compactMode ? 0.14 : 0.28)

                    // Subtle reading guide band across the eye-line.
                    Rectangle {
                        id: readingGuide
                        objectName: "readingGuide"
                        visible: backend.showGuide
                        anchors.left: parent.left
                        anchors.right: parent.right
                        y: Math.round(prompterFlick.y + prompterFlick.height * win.guideRatio - height * 0.08)
                        height: Math.round((backend.compactMode ? Math.max(24, Math.round(backend.fontSize * 0.72)) : backend.fontSize) * 1.65)
                        color: Qt.alpha(theme.accent, theme.light ? 0.14 : 0.11)
                        z: 1

                        // Subtle center lens-alignment marker in compact camera-line mode.
                        Label {
                            visible: backend.compactMode
                            anchors.top: parent.top
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.topMargin: -2
                            text: "▲"
                            font.pixelSize: 9
                            color: Qt.alpha(theme.accent, 0.85)
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.verticalCenter: parent.verticalCenter
                            width: 5
                            height: parent.height
                            color: theme.accent
                        }

                        Rectangle {
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 5
                            height: parent.height
                            color: theme.accent
                        }
                    }

                    Flickable {
                        id: prompterFlick
                        objectName: "prompterFlick"
                        anchors.top: topStrip.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: controlBar.top
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        contentWidth: width
                        contentHeight: scriptColumn.implicitHeight

                        Column {
                            id: scriptColumn
                            width: prompterFlick.width

                            // Top spacer places line 1 right at the reading guide line.
                            Item {
                                width: 1
                                height: backend.compactMode
                                        ? Math.max(8, Math.round(prompterFlick.height * win.guideRatio))
                                        : Math.max(24, Math.round(prompterFlick.height * win.guideRatio))
                            }

                            TextEdit {
                                id: scriptText
                                objectName: "scriptText"
                                width: backend.compactMode
                                       ? Math.min(410, Math.max(240, prompterFlick.width - 48))
                                       : Math.max(240, prompterFlick.width * (1 - 2 * win.sideMarginFraction))
                                anchors.horizontalCenter: parent.horizontalCenter
                                readOnly: true
                                selectByMouse: false
                                activeFocusOnPress: false
                                text: backend.renderedHtml
                                textFormat: TextEdit.RichText
                                wrapMode: TextEdit.Wrap
                                color: theme.foreground
                                font.pixelSize: backend.compactMode
                                                ? Math.max(24, Math.round(backend.fontSize * 0.72))
                                                : backend.fontSize
                                horizontalAlignment: backend.compactMode ? TextEdit.AlignHCenter : TextEdit.AlignLeft
                            }

                            // Bottom spacer lets the final line scroll up to the reading guide.
                            Item {
                                width: 1
                                height: Math.max(48, Math.round(prompterFlick.height * (1 - win.guideRatio)))
                            }
                        }

                        // Empty script state.
                        Label {
                            anchors.centerIn: parent
                            visible: backend.wordCount === 0
                            text: qsTr("Press E to write a script or O to open one")
                            color: win.mutedColor
                            font.pixelSize: 18
                        }
                    }

                    // Top edge fade for comfortable eye tracking.
                    Rectangle {
                        anchors.top: prompterFlick.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: backend.compactMode ? 22 : 48
                        z: 2
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: theme.background }
                            GradientStop { position: 1.0; color: "transparent" }
                        }
                    }

                    // Bottom edge fade.
                    Rectangle {
                        anchors.bottom: prompterFlick.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: backend.compactMode ? 22 : 56
                        z: 2
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: "transparent" }
                            GradientStop { position: 1.0; color: theme.background }
                        }
                    }

                    // Top status bar (collapses out of the way in Compact mode while prompting
                    // so the active line sits flush beneath the webcam).
                    Rectangle {
                        id: topStrip
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: promptPage.hideTopChrome ? 0 : (backend.compactMode ? 32 : 44)
                        clip: true
                        color: "transparent"
                        opacity: promptPage.hideTopChrome ? 0.0 : promptPage.chromeOpacity
                        z: 3

                        Behavior on height { NumberAnimation { duration: 180 } }
                        Behavior on opacity { NumberAnimation { duration: 180 } }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 16
                            anchors.rightMargin: 16
                            spacing: 12

                            Label {
                                objectName: "scriptTitle"
                                text: backend.fileName.length > 0
                                      ? (backend.dirty ? backend.fileName + " •" : backend.fileName)
                                      : (backend.dirty ? qsTr("Untitled") + " •" : qsTr("Sample script"))
                                color: win.mutedColor
                                font.pixelSize: 13
                                elide: Text.ElideRight
                                Layout.maximumWidth: 260
                            }

                            Label {
                                objectName: "remainingLabel"
                                text: qsTr("%1 left").arg(win.formatClock(win.remainingSeconds, translator.language))
                                color: win.mutedColor
                                font.pixelSize: 13
                            }

                            Item { Layout.fillWidth: true }

                            Button {
                                objectName: "compactButton"
                                text: backend.compactMode ? qsTr("Full") : qsTr("Compact")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.toggleCompactMode()
                            }

                            Button {
                                objectName: "editButton"
                                text: qsTr("Edit")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: {
                                    backend.pause()
                                    win.mode = 1
                                    editorArea.forceActiveFocus()
                                }
                            }
                        }

                        // Thin progress bar along the bottom of the top strip.
                        Rectangle {
                            anchors.bottom: parent.bottom
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 2
                            color: Qt.alpha(win.borderColor, 0.35)

                            Rectangle {
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.left: parent.left
                                width: parent.width * win.progress
                                color: theme.accent
                            }
                        }
                    }

                    // Bottom control bar.
                    Rectangle {
                        id: controlBar
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: backend.compactMode ? 52 : 64
                        color: win.surfaceColor
                        opacity: promptPage.chromeOpacity
                        z: 3

                        Behavior on opacity { NumberAnimation { duration: 180 } }

                        Rectangle {
                            anchors.top: parent.top
                            anchors.left: parent.left
                            anchors.right: parent.right
                            height: 1
                            color: Qt.alpha(win.borderColor, 0.4)
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: backend.compactMode ? 6 : 10

                            Button {
                                id: playButton
                                objectName: "playButton"
                                text: backend.playing ? qsTr("Pause") : qsTr("Prompt")
                                highlighted: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.togglePlay()
                                contentItem: Label {
                                    text: playButton.text
                                    font: playButton.font
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }

                            Button {
                                objectName: "resetButton"
                                text: qsTr("Reset")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: backend.reset()
                            }

                            // Voice Follow pill + live mic activity meter.
                            Rectangle {
                                Layout.preferredHeight: 34
                                Layout.preferredWidth: voiceRow.implicitWidth + 18
                                radius: Math.min(4, theme.radius)
                                color: backend.voiceFollow
                                       ? Qt.alpha(theme.accent, backend.speaking ? 0.28 : 0.14)
                                       : "transparent"
                                border.width: 1
                                border.color: backend.voiceFollow ? theme.accent : Qt.alpha(win.borderColor, 0.5)

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.toggleVoiceFollow()
                                }

                                RowLayout {
                                    id: voiceRow
                                    anchors.centerIn: parent
                                    spacing: 8

                                    // Voice activity dot.
                                    Rectangle {
                                        Layout.preferredWidth: 8
                                        Layout.preferredHeight: 8
                                        radius: 4
                                        color: !backend.voiceFollow
                                               ? win.mutedColor
                                               : (backend.speaking ? theme.accent : Qt.alpha(theme.accent, 0.45))
                                    }

                                    Label {
                                        objectName: "voiceLabel"
                                        text: {
                                            const _ = translator.language
                                            if (!backend.voiceFollow)
                                                return qsTr("Steady")
                                            if (!backend.playing)
                                                return qsTr("Voice")
                                            if (backend.wordTrackingActive && !backend.sttReady)
                                                return qsTr("Loading…")
                                            if (backend.speaking && backend.liveWpm > 0)
                                                return qsTr("%1 WPM").arg(backend.liveWpm.toLocaleString(Qt.locale(), 'f', 0))
                                            return backend.speaking ? qsTr("Speaking") : qsTr("Listening")
                                        }
                                        font.pixelSize: 13
                                        color: backend.voiceFollow ? theme.foreground : win.mutedColor
                                    }

                                    // Compact audio level meter (only active when voice follow is on).
                                    Row {
                                        visible: backend.voiceFollow && !backend.compactMode
                                        spacing: 2
                                        Repeater {
                                            model: 5
                                            delegate: Rectangle {
                                                required property int index
                                                width: 3
                                                height: 12
                                                radius: 1
                                                color: backend.audioLevel >= (index + 1) * 0.18
                                                       ? theme.accent
                                                       : Qt.alpha(win.mutedColor, 0.3)
                                            }
                                        }
                                    }
                                }
                            }

                            Button {
                                objectName: "micButton"
                                visible: !backend.compactMode
                                text: qsTr("Mic")
                                flat: true
                                leftPadding: 10
                                rightPadding: 10
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: micPopup.opened ? micPopup.close() : micPopup.open()
                            }

                            Item { Layout.fillWidth: true }

                            // WPM pace control.
                            RowLayout {
                                spacing: 2

                                Button {
                                    text: "−"
                                    flat: true
                                    leftPadding: 10
                                    rightPadding: 10
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.decreaseWpm()
                                }

                                Label {
                                    objectName: "wpmLabel"
                                    text: {
                                        const _ = translator.language
                                        return qsTr("%1 WPM").arg(backend.wpm.toLocaleString(Qt.locale(), 'f', 0))
                                    }
                                    font.pixelSize: 13
                                    horizontalAlignment: Text.AlignHCenter
                                    Layout.minimumWidth: 68
                                }

                                Button {
                                    text: "+"
                                    flat: true
                                    leftPadding: 10
                                    rightPadding: 10
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.increaseWpm()
                                }
                            }

                            // Font size control (hidden in compact mode to keep the strip clean; shortcuts still work).
                            RowLayout {
                                visible: !backend.compactMode
                                spacing: 2

                                Button {
                                    text: "A−"
                                    flat: true
                                    leftPadding: 10
                                    rightPadding: 10
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.decreaseFontSize()
                                }

                                Button {
                                    text: "A+"
                                    flat: true
                                    leftPadding: 10
                                    rightPadding: 10
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.increaseFontSize()
                                }
                            }

                            Button {
                                visible: !backend.compactMode
                                text: qsTr("Open")
                                flat: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.requestAction("open")
                            }
                        }
                    }
                }

                // Page 1: Script Editor Mode
                Item {
                    id: editPage

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 0

                        // Editor toolbar.
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 52
                            color: win.surfaceColor

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16
                                anchors.rightMargin: 16
                                spacing: 8

                                Label {
                                    text: backend.fileName.length > 0
                                          ? (backend.dirty ? backend.fileName + " •" : backend.fileName)
                                          : (backend.dirty ? qsTr("Untitled") + " •" : qsTr("New script"))
                                    font.pixelSize: 14
                                    font.bold: true
                                    elide: Text.ElideRight
                                    Layout.maximumWidth: 240
                                }

                                Label {
                                    objectName: "wordCountLabel"
                                    text: {
                                        const _ = translator.language
                                        return qsTr("%Ln words", "", backend.wordCount)
                                               + " · " + win.formatClock(backend.estimatedSeconds, translator.language)
                                    }
                                    color: win.mutedColor
                                    font.pixelSize: 13
                                }

                                Item { Layout.fillWidth: true }

                                Button {
                                    text: qsTr("New")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: win.requestAction("new")
                                }

                                Button {
                                    text: qsTr("Open")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: win.requestAction("open")
                                }

                                Button {
                                    text: qsTr("Save")
                                    flat: true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.saveFile()
                                }

                                Button {
                                    id: doneEditButton
                                    objectName: "doneEditButton"
                                    text: qsTr("Prompt")
                                    highlighted: true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: win.mode = 0
                                    contentItem: Label {
                                        text: doneEditButton.text
                                        font: doneEditButton.font
                                        color: theme.accentForeground
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }
                            }

                            Rectangle {
                                anchors.bottom: parent.bottom
                                anchors.left: parent.left
                                anchors.right: parent.right
                                height: 1
                                color: Qt.alpha(win.borderColor, 0.4)
                            }
                        }

                        ScrollView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true

                            TextArea {
                                id: editorArea
                                objectName: "editorArea"
                                text: backend.script
                                wrapMode: TextEdit.Wrap
                                padding: 28
                                font.pixelSize: 17
                                color: theme.foreground
                                selectionColor: theme.colors.selection || theme.accent
                                background: Rectangle { color: theme.background }
                                onTextChanged: {
                                    if (text !== backend.script)
                                        backend.setScript(text)
                                }

                                Label {
                                    anchors.top: parent.top
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.margins: 28
                                    visible: editorArea.text.length === 0
                                    text: qsTr("Write or paste your script here. Use # for headings and [PAUSE] for cues.")
                                    color: win.mutedColor
                                    font.pixelSize: 17
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Unsaved changes confirmation dialog.
    Dialog {
        id: unsavedDialog
        objectName: "unsavedDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        title: qsTr("Unsaved changes")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: win.borderColor
            radius: theme.radius
        }

        ColumnLayout {
            implicitWidth: 360
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Save changes to your script before continuing?")
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Button {
                    text: qsTr("Discard")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: {
                        const action = win.pendingAction
                        win.pendingAction = ""
                        unsavedDialog.close()
                        win.runAction(action)
                    }
                }

                Item { Layout.fillWidth: true }

                Button {
                    text: qsTr("Cancel")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: {
                        win.pendingAction = ""
                        unsavedDialog.close()
                    }
                }

                Button {
                    id: saveDialogButton
                    text: qsTr("Save")
                    highlighted: true
                    Material.roundedScale: theme.radius
                    onClicked: {
                        const action = win.pendingAction
                        win.pendingAction = ""
                        unsavedDialog.close()
                        if (backend.saveFile())
                            win.runAction(action)
                    }
                    contentItem: Label {
                        text: saveDialogButton.text
                        font: saveDialogButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    // Microphone input & sensitivity popup.
    Popup {
        id: micPopup
        objectName: "micPopup"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: win.borderColor
            radius: theme.radius
        }
        onOpened: {
            backend.refreshAudioSources()
            backend.setMicTestActive(true)
        }
        onClosed: backend.setMicTestActive(false)

        ColumnLayout {
            implicitWidth: 380
            spacing: 14
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Microphone & pace")
                font.pixelSize: 16
                font.bold: true
            }

            Label {
                Layout.fillWidth: true
                text: qsTr("OmaCue advances at your spoken pace and pauses whenever you stop talking.")
                color: win.mutedColor
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            // Live audio level test bar.
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 10
                    Layout.preferredHeight: 10
                    radius: 5
                    color: backend.speaking ? theme.accent : win.mutedColor
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 8
                    radius: Math.min(4, theme.radius)
                    color: Qt.alpha(win.borderColor, 0.35)

                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        width: parent.width * Math.min(1.0, backend.audioLevel)
                        radius: parent.radius
                        color: backend.speaking ? theme.accent : win.mutedColor
                    }
                }

                Label {
                    text: backend.speaking
                          ? (backend.liveWpm > 0
                             ? qsTr("%1 WPM").arg(backend.liveWpm.toLocaleString(Qt.locale(), 'f', 0))
                             : qsTr("Speaking"))
                          : qsTr("Quiet")
                    font.pixelSize: 12
                    color: backend.speaking ? theme.accent : win.mutedColor
                    Layout.minimumWidth: 64
                    horizontalAlignment: Text.AlignRight
                }
            }

            // Sensitivity slider.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2

                Label {
                    text: qsTr("Voice sensitivity")
                    font.pixelSize: 13
                    color: win.mutedColor
                }

                Slider {
                    Layout.fillWidth: true
                    from: 0.1
                    to: 0.9
                    stepSize: 0.05
                    value: backend.sensitivity
                    onMoved: backend.setSensitivity(value)
                }
            }

            // Audio input source list.
            Label {
                text: qsTr("Input device")
                font.pixelSize: 13
                color: win.mutedColor
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 4

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    radius: Math.min(4, theme.radius)
                    color: backend.audioSource === "" ? Qt.alpha(theme.accent, 0.2) : "transparent"
                    border.width: backend.audioSource === "" ? 1 : 0
                    border.color: theme.accent

                    Label {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        verticalAlignment: Text.AlignVCenter
                        text: qsTr("Default microphone")
                        elide: Text.ElideRight
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: backend.setAudioSource("")
                    }
                }

                Repeater {
                    model: backend.audioSources
                    delegate: Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: 36
                        radius: Math.min(4, theme.radius)
                        color: backend.audioSource === modelData.name ? Qt.alpha(theme.accent, 0.2) : "transparent"
                        border.width: backend.audioSource === modelData.name ? 1 : 0
                        border.color: theme.accent

                        Label {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            verticalAlignment: Text.AlignVCenter
                            text: modelData.description
                            elide: Text.ElideRight
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: backend.setAudioSource(modelData.name)
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                Button {
                    text: qsTr("Done")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: micPopup.close()
                }
            }
        }
    }

    // Shortcuts overlay.
    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: win.borderColor
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard shortcuts")
                font.pixelSize: 16
                font.bold: true
                Layout.bottomMargin: 6
            }

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Start or pause prompting") },
                    { keys: "V", action: qsTr("Toggle voice-follow or steady scroll") },
                    { keys: "I", action: qsTr("Choose microphone and sensitivity") },
                    { keys: "R", action: qsTr("Reset script to the top") },
                    { keys: "+ / −", action: qsTr("Adjust speaking pace (WPM)") },
                    { keys: "[ / ]", action: qsTr("Decrease or increase text size") },
                    { keys: "M", action: qsTr("Cycle reading margins") },
                    { keys: "G", action: qsTr("Show or hide the reading guide") },
                    { keys: "C", action: qsTr("Toggle compact webcam mode") },
                    { keys: "↑ / ↓", action: qsTr("Scroll manually") },
                    { keys: "E / Esc", action: qsTr("Switch between prompt and edit mode") },
                    { keys: "O / Ctrl+O", action: qsTr("Open a script file") },
                    { keys: "S / Ctrl+S", action: qsTr("Save the current script") },
                    { keys: "? / F1", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q / Ctrl+Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 96
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label {
                        text: modelData.action
                        Layout.fillWidth: true
                    }
                }
            }
        }
    }
}
