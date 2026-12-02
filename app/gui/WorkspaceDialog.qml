import Theme 1.0
import QtQuick 2.15
import QtQuick.Controls 2.5
import WorkspaceManager 1.0
import ComputerManager 1.0

// The Workspace dashboard (multi-screen plan, B3), opened from a host's Options when the host
// reports MultiScreenVersion. The client's monitors drawn as Windows' Display Settings draws
// them; each one on or off, one of them the main screen (audio and gamepads), each with its own
// resolution, refresh rate, HDR and 4:4:4, starting from the monitor's own values. Saved per
// host. Start opens every chosen monitor at once: the main screen here, the others as their
// own windows once it is connected (MultiScreenCoordinator).
//
// Keys: ◀ ▶ monitor · Space on/off · M main screen · Enter Start · Esc Close.
Popup {
    id: dlg

    property string hostUuid: ""
    property string hostName: ""
    // HomeScreen pushes the stream for this session.
    signal startRequested(var session)

    readonly property real _u: Theme.uiScale
    function _px(n) { return Math.round(n * _u) }

    transformOrigin: Popup.Center
    enter: PopEnter {}
    exit: PopExit {}
    modal: true
    Overlay.modal: Rectangle { color: Theme.scrim }
    focus: true
    anchors.centerIn: Overlay.overlay
    closePolicy: Popup.CloseOnPressOutside | Popup.CloseOnEscape
    padding: dlg._px(28)
    width: Math.min(dlg._px(940), (parent ? parent.width : dlg._px(940)) - dlg._px(40))

    background: Rectangle {
        color: Theme.card
        border.color: Theme.line
        border.width: 1
        radius: dlg._px(14)
    }

    // ── state ────────────────────────────────────────────────────────────────────────────────
    property var _monitors: []
    property var _config: ({ screens: [] })
    property int _sel: 0
    property string _error: ""
    property string _info: ""
    property bool _signIn: false

    readonly property var _selMonitor: _monitors.length > _sel ? _monitors[_sel] : null
    readonly property var _selScreen: (_config.screens && _config.screens.length > _sel) ? _config.screens[_sel] : null
    readonly property int _enabledCount: {
        var n = 0
        for (var i = 0; i < _monitors.length; i++)
            if (_config.screens[i] && _config.screens[i].enabled) n++
        return n
    }

    function reload() {
        dlg._monitors = WorkspaceManager.monitors()
        dlg._config = WorkspaceManager.config(dlg.hostUuid)
        dlg._sel = 0
        for (var i = 0; i < dlg._monitors.length; i++)
            if (dlg._monitors[i].key === dlg._config.mainKey) dlg._sel = i
        dlg._error = ""
        dlg._info = ""
        dlg._signIn = WorkspaceManager.startsAtSignIn(dlg.hostUuid)
    }

    function _copy() { return JSON.parse(JSON.stringify(dlg._config)) }

    function _firstEnabledKey(c, except) {
        for (var i = 0; i < dlg._monitors.length; i++)
            if (c.screens[i].enabled && c.screens[i].key !== except) return c.screens[i].key
        return ""
    }

    function _set(field, value) {
        if (!dlg._selScreen) return
        var c = dlg._copy()
        c.screens[dlg._sel][field] = value
        if (field === "enabled") {
            if (!value && c.mainKey === c.screens[dlg._sel].key)
                c.mainKey = dlg._firstEnabledKey(c, c.screens[dlg._sel].key)
            if (value && c.mainKey === "")
                c.mainKey = c.screens[dlg._sel].key
        }
        dlg._config = c
        dlg._save()
    }

    function _makeMain() {
        if (!dlg._selScreen) return
        var c = dlg._copy()
        c.screens[dlg._sel].enabled = true
        c.mainKey = c.screens[dlg._sel].key
        dlg._config = c
        dlg._save()
    }

    function _setTop(field, value) {
        var c = dlg._copy()
        c[field] = value
        dlg._config = c
        dlg._save()
    }

    function _save() { WorkspaceManager.saveConfig(dlg.hostUuid, dlg._config) }

    function _start() {
        dlg._save()
        dlg._error = ""
        var session = WorkspaceManager.createSession(ComputerManager, dlg.hostUuid)
        if (!session) {
            dlg._error = WorkspaceManager.lastError()
            return
        }
        dlg.close()
        dlg.startRequested(session)
    }

    // Resolution and refresh choices for the selected monitor: its own first.
    function _resolutions(m) {
        if (!m) return []
        var list = [{ w: m.width, h: m.height }]
        var common = [[3840, 2160], [2560, 1440], [1920, 1080]]
        for (var i = 0; i < common.length; i++) {
            var w = common[i][0], h = common[i][1]
            if ((w !== m.width || h !== m.height) && w <= m.width && h <= m.height)
                list.push({ w: w, h: h })
        }
        return list
    }
    function _rates(m) {
        if (!m) return []
        var list = [m.refreshHz]
        var common = [144, 120, 60]
        for (var i = 0; i < common.length; i++)
            if (common[i] < m.refreshHz && list.indexOf(common[i]) < 0) list.push(common[i])
        return list
    }

    onAboutToShow: reload()
    onOpened: keys.forceActiveFocus()

    component Caption: Label {
        font.family: Theme.family
        font.pixelSize: dlg._px(Theme.fontSmall)
        color: Theme.text2
        wrapMode: Text.WordWrap
    }

    component SettingRow: Item {
        id: row
        property string name: ""
        default property alias content: holder.data
        width: parent ? parent.width : 0
        height: Math.max(dlg._px(40), holder.childrenRect.height)
        Label {
            text: row.name
            anchors.verticalCenter: parent.verticalCenter
            width: dlg._px(230)
            elide: Text.ElideRight
            font.family: Theme.family
            font.pixelSize: dlg._px(Theme.fontBody)
            color: Theme.text
        }
        Item {
            id: holder
            x: dlg._px(240)
            width: row.width - x
            height: childrenRect.height
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    contentItem: FocusScope {
        id: keys
        implicitHeight: outer.implicitHeight
        focus: true
        Keys.onLeftPressed:  dlg._sel = Math.max(0, dlg._sel - 1)
        Keys.onRightPressed: dlg._sel = Math.min(dlg._monitors.length - 1, dlg._sel + 1)
        Keys.onSpacePressed: if (dlg._selScreen) dlg._set("enabled", !dlg._selScreen.enabled)
        Keys.onReturnPressed: dlg._start()
        Keys.onEnterPressed:  dlg._start()
        Keys.onPressed: function(event) {
            if (event.key === Qt.Key_M) { dlg._makeMain(); event.accepted = true }
        }

        Column {
            id: outer
            width: parent.width
            spacing: dlg._px(12)

        Flickable {
            id: scroller
            width: parent.width
            // Never taller than the window: the buttons below always stay in view.
            height: Math.min(body.implicitHeight,
                             (dlg.parent ? dlg.parent.height : dlg._px(1000)) - dlg._px(230))
            contentHeight: body.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {
                policy: scroller.contentHeight > scroller.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                width: dlg._px(8)
                contentItem: Rectangle {
                    implicitWidth: dlg._px(6)
                    radius: width / 2
                    color: Theme.lineHigh
                }
            }

        Column {
            id: body
            width: parent.width - dlg._px(14)
            spacing: dlg._px(14)

            Label {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("WORKSPACE") + (dlg.hostName.length ? "  ·  " + dlg.hostName : "")
                font.family: Theme.family; font.pixelSize: dlg._px(Theme.fontSmall); font.bold: true; font.letterSpacing: 1.6
                color: Theme.text3
            }
            Caption {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Pick the monitors to use and the main screen, which plays the sound and takes the controllers.")
            }

            // ── the arrangement, as Windows draws it ──────────────────────────────────────────
            Item {
                id: stage
                width: parent.width
                height: dlg._px(170)

                readonly property real minX: { var v = 1e9; for (var i = 0; i < dlg._monitors.length; i++) v = Math.min(v, dlg._monitors[i].x); return v }
                readonly property real minY: { var v = 1e9; for (var i = 0; i < dlg._monitors.length; i++) v = Math.min(v, dlg._monitors[i].y); return v }
                readonly property real maxX: { var v = -1e9; for (var i = 0; i < dlg._monitors.length; i++) v = Math.max(v, dlg._monitors[i].x + dlg._monitors[i].width); return v }
                readonly property real maxY: { var v = -1e9; for (var i = 0; i < dlg._monitors.length; i++) v = Math.max(v, dlg._monitors[i].y + dlg._monitors[i].height); return v }
                readonly property real scale: dlg._monitors.length === 0 ? 1
                    : Math.min(width / Math.max(1, maxX - minX), height / Math.max(1, maxY - minY)) * 0.94
                readonly property real offX: (width - (maxX - minX) * scale) / 2
                readonly property real offY: (height - (maxY - minY) * scale) / 2

                Repeater {
                    model: dlg._monitors
                    Rectangle {
                        id: box
                        readonly property var scr: dlg._config.screens && dlg._config.screens.length > index ? dlg._config.screens[index] : null
                        readonly property bool on: scr ? scr.enabled : false
                        readonly property bool isMain: scr ? (scr.key === dlg._config.mainKey) : false
                        readonly property bool sel: index === dlg._sel
                        x: stage.offX + (modelData.x - stage.minX) * stage.scale + dlg._px(3)
                        y: stage.offY + (modelData.y - stage.minY) * stage.scale + dlg._px(3)
                        width: modelData.width * stage.scale - dlg._px(6)
                        height: modelData.height * stage.scale - dlg._px(6)
                        radius: dlg._px(8)
                        color: on ? Qt.rgba(Theme.accentFill.r, Theme.accentFill.g, Theme.accentFill.b, 0.16)
                                  : Qt.rgba(Theme.tintBase.r, Theme.tintBase.g, Theme.tintBase.b, 0.06)
                        border.color: sel ? Theme.ink : on ? Qt.rgba(Theme.accentFill.r, Theme.accentFill.g, Theme.accentFill.b, 0.6) : Theme.lineHigh
                        border.width: sel ? 2 : 1
                        opacity: on ? 1 : 0.6

                        Column {
                            anchors.centerIn: parent
                            width: parent.width - dlg._px(12)
                            spacing: dlg._px(2)
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: (index + 1) + "  " + modelData.label
                                elide: Text.ElideRight
                                font.family: Theme.family; font.pixelSize: dlg._px(Theme.fontSmall); font.bold: true
                                color: Theme.text
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: box.scr ? qsTr("%1×%2 · %3 Hz").arg(box.scr.width).arg(box.scr.height).arg(box.scr.fps) : ""
                                font.family: Theme.family; font.pixelSize: dlg._px(Theme.fontCaption)
                                color: Theme.text2
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: !box.on ? qsTr("not used")
                                      : (box.isMain ? qsTr("MAIN · sound + controllers") : qsTr("extra screen"))
                                        + (box.scr && box.scr.hdr ? "  ·  HDR" : "")
                                font.family: Theme.family; font.pixelSize: dlg._px(Theme.fontCaption); font.bold: box.isMain
                                color: box.isMain ? Theme.inkText : Theme.text3
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: { dlg._sel = index; keys.forceActiveFocus() }
                            onDoubleClicked: { dlg._sel = index; dlg._makeMain() }
                        }
                    }
                }
            }

            Rectangle { width: parent.width; height: 1; color: Theme.line }

            // ── the selected monitor ─────────────────────────────────────────────────────────
            Label {
                text: dlg._selMonitor ? qsTr("Monitor %1 · %2").arg(dlg._sel + 1).arg(dlg._selMonitor.label) : ""
                font.family: Theme.family; font.pixelSize: dlg._px(Theme.fontBody); font.bold: true
                color: Theme.text
            }

            SettingRow {
                name: qsTr("Use this monitor")
                Row {
                    spacing: dlg._px(12)
                    OnOffSelector {
                        checked: dlg._selScreen ? dlg._selScreen.enabled : false
                        onToggled: function(value) { dlg._set("enabled", value) }
                    }
                    DialogButton {
                        text: dlg._selScreen && dlg._selScreen.key === dlg._config.mainKey ? qsTr("Main screen ✓") : qsTr("Make main screen")
                        enabled: !(dlg._selScreen && dlg._selScreen.key === dlg._config.mainKey)
                        onActivated: dlg._makeMain()
                    }
                }
            }

            SettingRow {
                name: qsTr("Resolution")
                SegmentedSelector {
                    readonly property var opts: dlg._resolutions(dlg._selMonitor)
                    labels: opts.map(function(o, i) { return o.w + "×" + o.h + (i === 0 ? qsTr(" (monitor)") : "") })
                    currentIndex: {
                        if (!dlg._selScreen) return 0
                        for (var i = 0; i < opts.length; i++)
                            if (opts[i].w === dlg._selScreen.width && opts[i].h === dlg._selScreen.height) return i
                        return 0
                    }
                    onActivated: function(i) {
                        if (!dlg._selScreen) return
                        var c = dlg._copy()
                        c.screens[dlg._sel].width = opts[i].w
                        c.screens[dlg._sel].height = opts[i].h
                        dlg._config = c
                        dlg._save()
                    }
                }
            }

            SettingRow {
                name: qsTr("Refresh rate")
                SegmentedSelector {
                    readonly property var opts: dlg._rates(dlg._selMonitor)
                    labels: opts.map(function(r, i) { return r + " Hz" + (i === 0 ? qsTr(" (monitor)") : "") })
                    currentIndex: dlg._selScreen ? Math.max(0, opts.indexOf(dlg._selScreen.fps)) : 0
                    onActivated: function(i) { dlg._set("fps", opts[i]) }
                }
            }

            SettingRow {
                name: qsTr("HDR")
                Row {
                    spacing: dlg._px(12)
                    OnOffSelector {
                        checked: dlg._selScreen ? dlg._selScreen.hdr : false
                        disabledIndices: dlg._selMonitor && !dlg._selMonitor.hdr && !(dlg._selScreen && dlg._selScreen.hdr) ? [1] : []
                        onToggled: function(value) { dlg._set("hdr", value) }
                    }
                    Caption {
                        anchors.verticalCenter: parent.verticalCenter
                        text: dlg._selMonitor && !dlg._selMonitor.hdr ? qsTr("HDR is off for this monitor in Windows") : ""
                        color: Theme.text3
                    }
                }
            }

            SettingRow {
                name: qsTr("4:4:4 colour (sharper text)")
                OnOffSelector {
                    checked: dlg._selScreen ? dlg._selScreen.yuv444 : false
                    onToggled: function(value) { dlg._set("yuv444", value) }
                }
            }

            Rectangle { width: parent.width; height: 1; color: Theme.line }

            // ── the host side ────────────────────────────────────────────────────────────────
            SettingRow {
                name: qsTr("On the host")
                SegmentedSelector {
                    labels: [qsTr("Workspace only"), qsTr("Add beside the host's monitors")]
                    currentIndex: dlg._config.layout === "extended" ? 1 : 0
                    onActivated: function(i) { dlg._setTop("layout", i === 1 ? "extended" : "exclusive") }
                }
            }

            SettingRow {
                name: qsTr("Remove screens at the end")
                OnOffSelector {
                    checked: dlg._config.removeOnEnd !== false
                    onToggled: function(value) { dlg._setTop("removeOnEnd", value) }
                }
            }

            SettingRow {
                name: qsTr("Start at sign-in")
                OnOffSelector {
                    checked: dlg._signIn
                    onToggled: function(value) {
                        if (WorkspaceManager.setStartAtSignIn(dlg.hostUuid, dlg.hostName, value))
                            dlg._signIn = value
                        else
                            dlg._error = qsTr("Could not change the start-up entry.")
                    }
                }
            }

            Caption {
                width: parent.width
                color: Theme.text3
                text: qsTr("Games that lock the mouse stay on one screen. Ending any screen ends the whole Workspace. A Workspace and a game never run at the same time.")
            }

        }
        }

            Caption {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                visible: scroller.contentHeight > scroller.height && !scroller.atYEnd
                color: Theme.text3
                text: qsTr("▾ Host placement, ending and sign-in options below")
            }

            Caption {
                width: parent.width
                visible: text.length > 0
                color: dlg._error.length ? Theme.danger : Theme.text2
                text: dlg._error.length ? dlg._error : dlg._info
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: dlg._px(12)
                DialogButton {
                    text: qsTr("Desktop shortcut")
                    onActivated: dlg._info = WorkspaceManager.createDesktopShortcut(dlg.hostUuid, dlg.hostName)
                                 ? qsTr("Shortcut created on the desktop.") : qsTr("Could not create the shortcut.")
                }
                DialogButton {
                    text: qsTr("Close")
                    onActivated: dlg.close()
                }
                DialogButton {
                    affirmative: true
                    enabled: dlg._enabledCount > 0
                    text: dlg._enabledCount > 1 ? qsTr("Start workspace (%1 screens)").arg(dlg._enabledCount)
                                                : qsTr("Start workspace")
                    onActivated: dlg._start()
                }
            }
        }
    }
}
