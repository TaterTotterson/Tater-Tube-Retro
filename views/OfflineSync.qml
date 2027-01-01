import QtQuick
import Components

FocusScope {
    id: page
    signal goBack()
    signal navigateTo(string path, var params, var listState)
    property var navParams: ({})
    property string mode: navParams.mode || "choose"
    property string section: mode === "library" ? "Offline Library" : "Sync Offline"
    property var rows: []
    property var stack: []
    property string pending: ""
    property string message: ""
    property bool confirmingClear: false
    property bool busy: false
    property string progressTitle: ""
    property string progressPhase: ""
    property real progressFraction: -1
    property int progressItem: 0
    property int progressCount: 0
    focus: true

    function folderName(path, level) {
        var parts = String(path || "").replaceAll("\\", "/").split("/").filter(Boolean)
        var index = parts.length - 2 - level
        return index >= 0 ? parts[index] : ""
    }

    function group(parent, title) {
        for (var i = 0; i < parent.children.length; ++i)
            if (parent.children[i].title === title) return parent.children[i]
        var item = {title:title, children:[]}
        parent.children.push(item)
        return item
    }

    function librarySections() {
        var tube = {title:"The Tube", detail:"Downloaded movies and episodes", children:[]}
        var movies = {title:"Movies", children:[]}
        var shows = {title:"TV Shows", children:[]}
        var center = {title:"Game Center", detail:"Games installed on this device", children:[]}
        var names = {nes:"Nintendo Entertainment System", snes:"Super Nintendo", gb:"Game Boy",
                     gbc:"Game Boy Color", gba:"Game Boy Advance", genesis:"Sega Genesis",
                     gamecube:"Nintendo GameCube", wii:"Nintendo Wii", n64:"Nintendo 64",
                     psx:"PlayStation", psp:"PlayStation Portable", xbox:"Xbox",
                     xbox360:"Xbox 360", switch:"Switch Games"}
        var items = offlineSyncBackend.library()
        for (var i = 0; i < items.length; ++i) {
            var item = items[i]
            if (item.offline && item.streamUrl) {
                if (String(item.mediaType || "").toLowerCase() === "episode") {
                    var show = item.seriesTitle || folderName(item.path, 1) || "Downloaded Episodes"
                    var season = item.seasonTitle || folderName(item.path, 0) || "Episodes"
                    group(group(shows, show), season).children.push(item)
                } else movies.children.push(item)
            } else if (item.system && item.localPath)
                group(center, names[item.system] || String(item.system).toUpperCase()).children.push(item)
        }
        if (movies.children.length) tube.children.push(movies)
        if (shows.children.length) tube.children.push(shows)
        center.children.sort(function(a, b) {
            var rank = function(title) {
                if (title === "Switch Games" || title === "Xbox" || title === "Xbox 360") return 0
                return 1
            }
            if (rank(a.title) !== rank(b.title)) return rank(a.title) - rank(b.title)
            return a.title.localeCompare(b.title)
        })
        var sections = []
        if (tube.children.length) sections.push(tube)
        if (center.children.length) sections.push(center)
        return sections
    }

    function roots() {
        if (mode === "library") {
            section = "Offline Library"
            rows = librarySections()
            message = rows.length ? "Only content stored on this device is shown." : "Nothing available offline yet."
        } else {
            section = "Sync Offline"
            rows = [
                {title:"Movies", kind:"movies", detail:"Choose movies to take with you"},
                {title:"Series", kind:"series", detail:"Choose individual episodes"},
                {title:"Games", kind:"games", detail:"Choose games and ROMs"}
            ]
        }
        list.currentIndex = rows.length ? 0 : -1
    }

    function key(item) {
        return String(item.mediaType || item.type || "").toLowerCase()
    }

    function openRow() {
        if (busy || confirmingClear) return
        var item = rows[list.currentIndex]
        if (!item) return
        if (mode === "library") {
            if (item.children && item.children.length) {
                stack.push({section:section, rows:rows, index:list.currentIndex})
                section = item.title
                rows = item.children
                list.currentIndex = rows.length ? 0 : -1
            } else if (item.offline && item.streamUrl) {
                navigateTo("modules/usenet/views/LocalPlayer.qml", {item:item, title:item.title}, {})
            } else if (item.system && item.localPath) {
                retroBackend.launch_offline_game(item.system, item.localPath)
            }
            return
        }
        if (item.kind === "movies" || item.kind === "series") {
            stack.push({section:section, rows:rows, index:list.currentIndex})
            section = item.title
            pending = "media"
            rows = [{title:"Loading " + section + "…", loading:true}]
            usenetBackend.load_offline_items("local-discover:" + item.kind, section)
        } else if (item.kind === "games") {
            stack.push({section:section, rows:rows, index:list.currentIndex})
            section = "Games"
            pending = "games"
            rows = [{title:"Loading games…", loading:true}]
            offlineSyncBackend.loadGames("")
        } else if (item.folder || key(item) === "show" || key(item) === "season" || item.type === "localFolder") {
            stack.push({section:section, rows:rows, index:list.currentIndex})
            section = item.title || "Library"
            rows = [{title:"Loading " + section + "…", loading:true}]
            if (item.folder) {
                pending = "games"
                offlineSyncBackend.loadGames(item.system || "")
            } else {
                pending = "media"
                usenetBackend.load_local_items(item.categoryId || "", item.path || "",
                                                item.sourceIndex === undefined ? 0 : item.sourceIndex, section)
            }
        } else if (!item.loading) {
            if (offlineSyncBackend.toggle(item)) {
                var copy = rows.slice()
                rows = copy
                message = offlineSyncBackend.selected(item) ? "Added to offline sync." : "Removed from offline sync."
            } else message = "This item cannot be synced. Choose a local movie, episode, or game."
        }
    }

    function back() {
        if (confirmingClear) { confirmingClear = false; return }
        if (busy) { offlineSyncBackend.cancel(); message = "Canceling after the current step…"; return }
        if (stack.length) {
            var previous = stack.pop()
            rows = previous.rows
            section = previous.section
            pending = ""
            list.currentIndex = previous.index
        } else goBack()
    }

    Component.onCompleted: roots()

    Connections {
        target: usenetBackend
        function onItemsLoaded(title, items) {
            if (page.pending !== "media") return
            page.pending = ""
            page.rows = items || []
            list.currentIndex = page.rows.length ? 0 : -1
            page.message = page.rows.length ? "A: select item    Y: sync selections" : "No local items found."
        }
        function onErrorOccurred(text) {
            if (page.pending !== "media") return
            page.pending = ""
            page.rows = []
            page.message = text || "Could not load the library."
        }
    }
    Connections {
        target: offlineSyncBackend
        function onGamesLoaded(games) {
            if (page.pending !== "games") return
            page.pending = ""
            page.rows = games || []
            list.currentIndex = page.rows.length ? 0 : -1
            page.message = page.rows.length ? "A: select item    Y: sync selections" : "No games found."
        }
        function onSyncProgress(title, phase, done, total, item, count) {
            page.busy = true
            page.progressTitle = title
            page.progressPhase = phase
            page.progressFraction = total > 0 ? Math.min(1, done / total) : -1
            page.progressItem = item
            page.progressCount = count
        }
        function onSyncFinished(text) {
            page.busy = false
            page.message = text
            page.progressFraction = -1
            if (page.mode === "library") page.roots()
            else retroBackend.refresh_game_cache()
        }
    }

    AppBar {
        title: page.section
        anchors.top: parent.top; anchors.topMargin: root.headerTop
        anchors.left: parent.left; anchors.leftMargin: root.headerLeft
    }
    ListView {
        id: list
        x: root.contentLeft; y: root.contentTop
        width: root.contentWidth; height: root.sh * 0.82 - y
        model: page.rows; clip: true; focus: true; spacing: root.sh * 0.012
        boundsBehavior: Flickable.StopAtBounds
        onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
        delegate: Rectangle {
            required property var modelData
            required property int index
            width: list.width; height: content.height + root.sh * 0.026
            color: list.currentIndex === index ? root.accentColor : "transparent"
            Column {
                id: content
                x: root.sw * 0.012; y: root.sh * 0.013
                width: parent.width - x * 2; spacing: root.sh * 0.005
                Text {
                    width: parent.width; elide: Text.ElideRight
                    text: (page.mode === "choose" && offlineSyncBackend.selected(modelData) ? "☑  " : "") + (modelData.title || "Untitled")
                    color: list.currentIndex === index ? root.surfaceColor : root.primaryColor
                    font.family: root.globalFont; font.pixelSize: root.uiFont(0.036)
                }
                Text {
                    width: parent.width; elide: Text.ElideRight
                    text: modelData.detail || modelData.seriesTitle || modelData.system || ""
                    color: list.currentIndex === index ? root.surfaceColor : root.secondaryColor
                    font.family: root.globalFont; font.pixelSize: root.uiFont(0.025)
                }
            }
        }
        Keys.onPressed: function(event) {
            if (page.confirmingClear) {
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    page.confirmingClear = false
                    page.message = offlineSyncBackend.clearAll() ? "Offline videos and selections cleared. Games remain installed." : "Could not clear offline data."
                    page.roots()
                } else if (event.key === Qt.Key_Escape || event.key === Qt.Key_Back || event.key === Qt.Key_Backspace) page.confirmingClear = false
                else return
            } else if (event.key === Qt.Key_Up) currentIndex = Math.max(0, currentIndex - 1)
            else if (event.key === Qt.Key_Down) currentIndex = Math.min(count - 1, currentIndex + 1)
            else if (event.key === Qt.Key_Left) currentIndex = Math.max(0, currentIndex - 6)
            else if (event.key === Qt.Key_Right) currentIndex = Math.min(count - 1, currentIndex + 6)
            else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) page.openRow()
            else if (event.key === Qt.Key_Y && page.mode === "choose" && !page.busy) {
                page.busy = true
                page.progressPhase = "Checking space and preparing files"
                page.progressTitle = "Offline Sync"
                page.progressFraction = -1
                offlineSyncBackend.sync()
            } else if (event.key === Qt.Key_X && page.mode === "choose" && page.stack.length === 0 && !page.busy) page.confirmingClear = true
            else if (event.key === Qt.Key_Escape || event.key === Qt.Key_Back || event.key === Qt.Key_Backspace) page.back()
            else return
            event.accepted = true
        }
    }
    Text {
        x: root.contentLeft; y: root.sh * 0.85; width: root.contentWidth
        text: page.message || (page.mode === "library" ? "Downloaded videos and installed games appear here."
              : "A: choose    Y: sync selected    X: clear offline data on main screen    B: back")
        color: root.secondaryColor; font.family: root.globalFont; font.pixelSize: root.uiFont(0.025)
        wrapMode: Text.WordWrap
    }
    Rectangle {
        anchors.fill: parent; visible: page.confirmingClear || page.busy
        color: "#e0121015"
        Column {
            anchors.centerIn: parent; width: parent.width * 0.78; spacing: root.sh * 0.025
            Text {
                width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                text: page.confirmingClear ? "Clear offline videos and selections?\nGames and saves stay installed.\n\nA: Clear    B: Cancel"
                     : page.progressPhase + "\n" + page.progressTitle + "\n" + (page.progressItem > 0 ? page.progressItem + " of " + page.progressCount : "Checking selections")
                color: root.primaryColor; font.family: root.globalFont; font.pixelSize: root.uiFont(0.038)
            }
            Rectangle {
                width: parent.width; height: root.sh * 0.015; visible: page.busy
                color: root.secondaryColor
                Rectangle { width: parent.width * Math.max(0, page.progressFraction); height: parent.height; color: root.accentColor }
            }
            Text {
                width: parent.width; visible: page.busy; horizontalAlignment: Text.AlignHCenter
                text: "B: cancel sync"
                color: root.secondaryColor; font.family: root.globalFont; font.pixelSize: root.uiFont(0.026)
            }
        }
    }
}
