import QtQuick

// The same safe-area composition used by the console game launch screen.
Item {
    id: launch
    objectName: "gameLaunchScreen"
    property string gameTitle: ""
    property string gameKind: "GAME"
    property string statusText: "Preparing your game..."
    property string artwork: ""
    property color primaryColor: "#faf7ed"
    property color secondaryColor: "#b5b2bc"
    property color accentColor: "#ff4a00"
    property color surfaceColor: "#22222b"
    property string fontFamily: ""
    property real received: 0
    property real total: 0
    property int frame: 0

    readonly property real unit: Math.min(width / 1280, height / 720)
    readonly property real stageLeft: (width - 1280 * unit) / 2
    readonly property real stageTop: (height - 720 * unit) / 2
    readonly property color rule: "#494853"
    readonly property color background: "#101015"

    Rectangle { anchors.fill: parent; color: launch.background }
    Rectangle {
        x: launch.stageLeft + 72 * launch.unit; y: launch.stageTop + 72 * launch.unit
        width: 5 * launch.unit; height: 30 * launch.unit
        color: launch.accentColor
    }
    Text {
        x: launch.stageLeft + 92 * launch.unit; y: launch.stageTop + 76 * launch.unit
        width: 620 * launch.unit; height: 32 * launch.unit
        text: "TATER TUBE RETRO"
        color: launch.primaryColor
        font.family: launch.fontFamily; font.pixelSize: Math.round(24 * launch.unit)
        font.capitalization: Font.AllUppercase
        textFormat: Text.PlainText
    }
    Rectangle {
        x: launch.stageLeft + 72 * launch.unit; y: launch.stageTop + 145 * launch.unit
        width: 1136 * launch.unit; height: 486 * launch.unit
        color: launch.rule
        Rectangle {
            anchors.fill: parent; anchors.margins: 2 * launch.unit
            color: launch.surfaceColor
        }
        Rectangle {
            x: 2 * launch.unit; y: 2 * launch.unit
            width: parent.width - 4 * launch.unit; height: Math.max(2, 5 * launch.unit)
            color: launch.accentColor
        }
    }
    Text {
        x: launch.stageLeft + 112 * launch.unit; y: launch.stageTop + 205 * launch.unit
        width: 620 * launch.unit; height: 37 * launch.unit
        text: launch.gameKind || "GAME"
        color: launch.accentColor
        font.family: launch.fontFamily; font.pixelSize: Math.round(24 * launch.unit)
        font.capitalization: Font.AllUppercase
        elide: Text.ElideRight; textFormat: Text.PlainText
    }
    Text {
        x: launch.stageLeft + 112 * launch.unit; y: launch.stageTop + 267 * launch.unit
        width: 620 * launch.unit; height: 100 * launch.unit
        text: launch.gameTitle || "Starting game"
        color: launch.primaryColor
        font.family: launch.fontFamily; font.pixelSize: Math.round(38 * launch.unit)
        font.capitalization: Font.AllUppercase
        wrapMode: Text.WordWrap; maximumLineCount: 2
        elide: Text.ElideRight; textFormat: Text.PlainText
    }
    Text {
        x: launch.stageLeft + 112 * launch.unit; y: launch.stageTop + 467 * launch.unit
        width: 620 * launch.unit; height: 36 * launch.unit
        text: launch.statusText || "Preparing your game..."
        color: launch.secondaryColor
        font.family: launch.fontFamily; font.pixelSize: Math.round(24 * launch.unit)
        elide: Text.ElideRight; textFormat: Text.PlainText
    }
    Rectangle {
        x: launch.stageLeft + 112 * launch.unit; y: launch.stageTop + 525 * launch.unit
        width: 580 * launch.unit; height: Math.max(2, 8 * launch.unit)
        color: launch.rule
        Rectangle {
            x: launch.total > 0 ? 0 : Math.floor(launch.frame / 5) % 5 * 116 * launch.unit
            width: launch.total > 0 ? parent.width * Math.max(0, Math.min(1, launch.received / launch.total))
                                    : 100 * launch.unit
            height: parent.height; color: launch.accentColor
        }
    }
    Rectangle {
        x: launch.stageLeft + 800 * launch.unit; y: launch.stageTop + 178 * launch.unit
        width: 354 * launch.unit; height: 414 * launch.unit
        color: launch.background
        border.color: launch.rule; border.width: Math.max(1, 2 * launch.unit)
        Image {
            id: cover
            anchors.fill: parent; anchors.margins: 10 * launch.unit
            source: launch.artwork
            fillMode: Image.PreserveAspectFit
            asynchronous: true; cache: true
        }
        Text {
            anchors.centerIn: parent
            visible: cover.status !== Image.Ready
            text: "READY TO PLAY"
            color: launch.secondaryColor
            font.family: launch.fontFamily; font.pixelSize: Math.round(24 * launch.unit)
        }
    }
}
