import QtQuick
import Components

FocusScope {
    id: otaRoot

    signal goBack()

    property var navParams: ({})
    property string moduleId: "com.240mp.ota"
    property var _moduleInfo: appCore.get_module_info(moduleId)
    property string moduleName: _moduleInfo.name || "OVER THE AIR"
    property string moduleIcon: _moduleInfo.icon || ""

    property var channels: []
    property bool choosingStation: false
    property int currentIndex: -1
    property string pendingChannelId: ""
    property string statusText: "LOADING CHANNELS..."
    property var server: ({})
    property string noSignalDetail: "WEAK SIGNAL"
    property bool leaving: false
    property bool hasStartedPlayback: false
    property bool tuningStaticVisible: true
    property bool noSignalVisible: false
    property bool stoppingForTune: false
    property bool streamRequestActive: false
    property int lineupRequestSerial: 0
    property int tuneDelayMs: 1200
    property int previousIndex: -1

    focus: true

    function channelLabel(channel) {
        if (!channel) return "NO CHANNEL"
        var number = channel.number || ""
        var name = channel.name || ""
        if (number !== "" && name !== "") return "CH " + number + "  " + name
        if (number !== "") return "CH " + number
        if (name !== "") return name
        return "CHANNEL"
    }

    function selectedChannel() {
        if (currentIndex < 0 || currentIndex >= channels.length) return null
        return channels[currentIndex]
    }

    function recommendedChannelIndex() {
        var recommendation = navParams.recommendation || ({})
        var launch = recommendation.launch || ({})
        var wantedNumber = (launch.channelNumber || "").toString()
        var wantedName = (launch.channelName || "").toString().toLowerCase()
        if (wantedNumber === "" && wantedName === "")
            return -1

        var numberMatch = -1
        var nameMatch = -1
        for (var i = 0; i < channels.length; i++) {
            var channel = channels[i] || {}
            var number = (channel.number || "").toString()
            var name = (channel.name || "").toString().toLowerCase()
            if (wantedNumber !== "" && wantedName !== ""
                    && number === wantedNumber && name === wantedName)
                return i
            if (numberMatch < 0 && wantedNumber !== "" && number === wantedNumber)
                numberMatch = i
            if (nameMatch < 0 && wantedName !== "" && name === wantedName)
                nameMatch = i
        }
        return numberMatch >= 0 ? numberMatch : nameMatch
    }

    function showStaticForChannel(channel) {
        if (!channel || !channel.id) return

        tuningStaticVisible = true
        noSignalVisible = false
        noSignalDetail = "PRESS A TO RETRY"
        hasStartedPlayback = false
        streamRequestActive = false
        statusText = channelLabel(channel)
        pendingChannelId = channel.id

        if (mpvController.running) {
            stoppingForTune = false
            mpvController.sendScriptMessage("240mp-ota-tune-transition", statusText)
        }
    }

    function requestSelectedStream() {
        var channel = selectedChannel()
        if (!channel || !channel.id) return

        tuneTimer.stop()
        pendingChannelId = channel.id
        streamRequestActive = true
        statusText = "TUNING " + channelLabel(channel)

        var streamUrl = server.stream + "?channel=" + encodeURIComponent(channel.number)
        appCore.save_setting(moduleId, "last_hdhomerun_channel_id", channel.id)
        playStream(channel.id, streamUrl, "Authorization: Bearer " + server.token)
    }

    function playStream(channelId, url, httpHeaderFields) {
        if (channelId !== pendingChannelId) return

        var channel = channels[currentIndex]
        var label = channelLabel(channel)
        statusText = label
        hasStartedPlayback = true
        tuningStaticVisible = false
        noSignalVisible = false
        streamRequestActive = false
        var channelNumber = (channel.number || "").toString()
        var channelName = (channel.name || "").toString()
        var channelIdentity = "ota:" + channelNumber + ":" + channelName
        mpvController.setViewingContext({
            source: "over_the_air",
            media_id: channelIdentity,
            media_type: "live",
            title: label,
            module_id: moduleId,
            channel_number: channelNumber,
            channel_name: channelName
        })
        mpvController.loadAndPlay(url, 0.0, 0, -1, [], false, -1, 0.0,
                                  httpHeaderFields || "", false, "ota", false, label)
    }

    function tuneIndex(index, immediate) {
        if (channels.length === 0) return
        if (index < 0) index = channels.length - 1
        if (index >= channels.length) index = 0

        if (currentIndex >= 0 && currentIndex !== index)
            previousIndex = currentIndex
        currentIndex = index
        var channel = channels[currentIndex]
        if (!channel || !channel.id) return

        showStaticForChannel(channel)
        if (immediate) {
            requestSelectedStream()
        } else {
            tuneTimer.restart()
        }
    }

    function tuneRelative(delta, immediate) {
        if (channels.length === 0) return
        tuneIndex(currentIndex + delta, !!immediate)
    }

    function tuneNow() {
        if (channels.length === 0) return
        if (tuningStaticVisible || tuneTimer.running || streamRequestActive)
            requestSelectedStream()
    }

    function tuneLastChannel() {
        if (channels.length === 0) return
        if (previousIndex < 0 || previousIndex >= channels.length) return
        tuneIndex(previousIndex, false)
    }

    function lineupFailed(detail) {
        tuningStaticVisible = false
        noSignalDetail = detail
        noSignalVisible = true
    }

    function loadServerChannels() {
        var requestSerial = ++lineupRequestSerial
        server = appCore.over_the_air_server()
        channels = []
        choosingStation = false
        currentIndex = -1
        pendingChannelId = ""
        streamRequestActive = false
        hasStartedPlayback = false
        tuningStaticVisible = true
        noSignalVisible = false
        statusText = "LOADING CHANNELS..."
        if (!server.lineup || !server.token) {
            lineupFailed("PAIR WITH TATER TUBE SERVER")
            return
        }

        var request = new XMLHttpRequest()
        request.onreadystatechange = function() {
            if (request.readyState !== 4 || requestSerial !== lineupRequestSerial || leaving)
                return
            if (request.status !== 200) {
                lineupFailed(request.status === 401 || request.status === 403
                             ? "PAIR WITH TATER TUBE SERVER"
                             : request.status === 404 ? "UPDATE TATER TUBE SERVER"
                             : "CHECK OVER THE AIR IN SERVER SETTINGS")
                return
            }

            var lineup
            try {
                lineup = JSON.parse(request.responseText).data.channels
            } catch (e) {
                lineupFailed("COULD NOT READ THE CHANNEL LIST")
                return
            }
            if (!Array.isArray(lineup)) {
                lineupFailed("COULD NOT READ THE CHANNEL LIST")
                return
            }
            var parsed = []
            for (var i = 0; i < lineup.length; i++) {
                var station = lineup[i] || {}
                var number = (station.number || "").toString()
                if (/^[0-9]{1,5}(\.[0-9]{1,3})?$/.test(number))
                    parsed.push({id: number, number: number, name: station.title || ""})
            }
            channels = parsed
            if (channels.length === 0) {
                lineupFailed("NO PLAYABLE STATIONS FOUND")
                return
            }

            var restoreIndex = recommendedChannelIndex()
            if (restoreIndex < 0) {
                var restoreId = (appCore.get_setting(moduleId, "last_hdhomerun_channel_id") || "").toString()
                // Older installs saved the tuner's direct playback URL.
                var previous = restoreId.match(/\/auto\/v([0-9.]+)(?:[?#]|$)/)
                if (previous) restoreId = previous[1]
                restoreIndex = 0
                for (var j = 0; j < channels.length; j++) {
                    if (channels[j].id === restoreId) {
                        restoreIndex = j
                        break
                    }
                }
            }
            if (navParams.openChannels) {
                choosingStation = true
                stationList.currentIndex = restoreIndex
                stationList.positionViewAtIndex(restoreIndex, ListView.Contain)
            } else tuneIndex(restoreIndex, false)
        }
        request.open("GET", server.lineup)
        request.setRequestHeader("Authorization", "Bearer " + server.token)
        request.send()
    }

    function exitOta() {
        leaving = true
        lineupRequestSerial++
        tuneTimer.stop()
        mpvController.stop()
        goBack()
    }

    Keys.onPressed: function(event) {
        if (choosingStation) {
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                choosingStation = false
                tuneIndex(stationList.currentIndex, true)
            } else if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
                stationList.currentIndex = Math.max(0, Math.min(channels.length - 1,
                    stationList.currentIndex + (event.key === Qt.Key_Up ? -1 : 1)))
            } else if (event.key === Qt.Key_Left || event.key === Qt.Key_PageUp)
                root.pageView(stationList, -1)
            else if (event.key === Qt.Key_Right || event.key === Qt.Key_PageDown)
                root.pageView(stationList, 1)
            else if (root.isBackKey(event.key)) exitOta()
            event.accepted = true
            return
        }
        if (event.key === Qt.Key_Up) {
            tuneRelative(1, false)
            event.accepted = true
        } else if (event.key === Qt.Key_Down) {
            tuneRelative(-1, false)
            event.accepted = true
        } else if (event.key === Qt.Key_Escape || event.key === Qt.Key_Backspace || event.key === Qt.Key_Back) {
            exitOta()
            event.accepted = true
        } else if (event.key === Qt.Key_Menu) {
            mpvController.sendKey("MENU")
            event.accepted = true
        } else if (event.key === Qt.Key_Space) {
            mpvController.sendKey("SPACE")
            event.accepted = true
        } else if (event.key === Qt.Key_Left) {
            tuneLastChannel()
            event.accepted = true
        } else if (event.key === Qt.Key_Right) {
            mpvController.sendKey("RIGHT")
            event.accepted = true
        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            if (noSignalVisible && !channels.length)
                loadServerChannels()
            else if (noSignalVisible)
                tuneIndex(currentIndex, true)
            else
                tuneNow()
            event.accepted = true
        }
    }

    Timer {
        id: tuneTimer
        interval: otaRoot.tuneDelayMs
        repeat: false
        onTriggered: otaRoot.requestSelectedStream()
    }

    Connections {
        target: mpvController
        function onPlaybackFinished(finalPositionMs, finalDurationMs) {
            if (stoppingForTune) {
                stoppingForTune = false
                return
            }
            if (!leaving && hasStartedPlayback)
                goBack()
        }
        function onPlaybackFinishedNaturally(finalPositionMs, finalDurationMs) {
            if (leaving)
                return
            hasStartedPlayback = false
            statusText = "OTA SIGNAL ENDED"
            streamRequestActive = false
            tuningStaticVisible = false
            noSignalVisible = true
            if (mpvController.running)
                mpvController.stop()
        }
        function onPlaybackFailed() {
            if (stoppingForTune) {
                stoppingForTune = false
                return
            }
            hasStartedPlayback = false
            statusText = "OTA PLAYBACK FAILED"
            streamRequestActive = false
            tuningStaticVisible = false
            noSignalVisible = true
            if (mpvController.running)
                mpvController.stop()
        }
        function onScriptMessageReceived(message, arg) {
            if (message === "240mp-ota-tune-now") {
                tuneNow()
                return
            }

            if (message === "240mp-ota-last-channel") {
                tuneLastChannel()
                return
            }

            if (message !== "240mp-ota-channel-step")
                return

            var delta = parseInt(arg)
            if (isNaN(delta) || delta === 0)
                return

            tuneRelative(delta, false)
        }
    }

    Component.onCompleted: {
        if (menuSoundPlayer)
            menuSoundPlayer.setContextActive("qml:ota-tv", true)
        loadServerChannels()
    }

    Component.onDestruction: {
        if (menuSoundPlayer)
            menuSoundPlayer.setContextActive("qml:ota-tv", false)
        if (!leaving)
            mpvController.stop()
    }

    StaticBackground {
        anchors.fill: parent
        themeName: root.currentTheme
        visible: otaRoot.tuningStaticVisible && !otaRoot.choosingStation
        running: visible
    }

    Rectangle {
        anchors.fill: parent
        color: otaRoot.tuningStaticVisible ? "transparent" : "black"
    }

    NoSignalScreen {
        anchors.fill: parent
        visible: otaRoot.noSignalVisible
        inputLabel: "AIR"
        message: "NO SIGNAL"
        detail: otaRoot.noSignalDetail
        z: 4
    }

    Rectangle {
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: root.sh * 0.11
        anchors.rightMargin: root.sw * 0.08
        width: Math.min(root.sw * 0.72, otaStatusText.implicitWidth + root.sw * 0.036)
        height: otaStatusText.implicitHeight + root.sh * 0.024
        color: Qt.rgba(0, 0, 0, 0.65)
        visible: !otaRoot.choosingStation && !otaRoot.noSignalVisible && (otaRoot.tuningStaticVisible || !hasStartedPlayback)

        Text {
            id: otaStatusText
            text: otaRoot.statusText
            color: "white"
            font.family: root.globalFont
            font.capitalization: Font.AllUppercase
            anchors.right: parent.right
            anchors.rightMargin: root.sw * 0.018
            anchors.verticalCenter: parent.verticalCenter
            horizontalAlignment: Text.AlignRight
            width: parent.width - root.sw * 0.036
            elide: Text.ElideRight
            font.pixelSize: Math.max(18, root.sh * 0.065)
        }
    }

    RetroFrame {
        id: chrome; visible: otaRoot.choosingStation
        title: otaRoot.moduleName; subtitle: "HDHomeRun channels"
        action: "Tune in"
    }
    ListView {
        id: stationList
        visible: otaRoot.choosingStation; model: visible ? otaRoot.channels : []
        x: chrome.inset; y: chrome.bodyTop
        width: chrome.span; height: chrome.space; clip: true
        delegate: RetroRow {
            unit: chrome.unit; height: chrome.row
            number: String(modelData.number || "--"); numberWidth: 20
            label: modelData.name || "Station"
            selected: stationList.currentIndex === index
            band: index%2 === 0; arrow: true
        }
    }
}
