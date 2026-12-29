pragma ComponentBehavior: Bound

import QtQuick
import Components

FocusScope {
    id: showRoot

    property var navParams: ({})
    property var navListState: navParams.navListState || ({})

    signal navigateTo(string path, var params, var listState)
    signal goBack

    property var item: navParams.item || {}
    property string libraryName: navParams.libraryName || "LOCAL"
    property var rows: []
    property bool isLoading: false
    property string errorText: ""

    readonly property bool rowsAreEpisodes: rows.length > 0 && (rows[0].type || "") === "localFile"
    readonly property bool rowsAreSeries: containsSeries(rows)

    function containsSeries(sourceRows) {
        for (var i = 0; i < (sourceRows || []).length; i++) {
            var row = sourceRows[i] || {};
            if ((row.type || "") === "localFolder"
                    && String(row.mediaType || "").toLowerCase() === "show")
                return true;
        }
        return false;
    }

    function numericValue(value, fallback) {
        var number = Number(value);
        return isFinite(number) ? number : (fallback || 0);
    }

    function hasResume(row) {
        return numericValue(row && row.viewOffset, 0) > 0 || numericValue(row && row.viewOffsetSeconds, 0) > 0;
    }

    readonly property var quickEpisode: {
        if (rowsAreSeries) return (rows[childList.currentIndex] || {}).resumeItem || null
        if (rowsAreEpisodes) return rows.find(hasResume) || rows[0]
        return item.resumeItem || null
    }

    function playEpisode(row) {
        if (!row)
            return;
        var episode = Object.assign({}, row);
        if (!episode.seriesTitle)
            episode.seriesTitle = item.title || "";
        navigateTo("LocalPlayer.qml", {
            item: episode,
            title: episode.title || "EPISODE"
        }, {
            currentIndex: childList.currentIndex
        });
    }

    function openRow(row) {
        if (!row)
            return;
        var type = String(row.type || "");
        if (type === "localFile") {
            playEpisode(row);
            return;
        }
        if (type === "localFolder") {
            if (String(row.mediaType || "").toLowerCase() === "show") {
                navigateTo("LocalShow.qml", {
                    item: row,
                    libraryName: libraryName
                }, {
                    currentIndex: childList.currentIndex
                });
                return;
            }
            navigateTo("LocalSeason.qml", {
                item: row,
                showTitle: item.title || "",
                libraryName: libraryName
            }, {
                currentIndex: childList.currentIndex
            });
            return;
        }
        errorText = "SEASON UNAVAILABLE";
    }

    function childLabel(row) {
        if (!row)
            return "";
        var title = row.title || "";
        if ((row.type || "") !== "localFile")
            return title;
        if (title.match(/^S\d+E\d+/i))
            return title;
        var path = row.path || "";
        var match = path.match(/s(\d+)[ ._-]*e(\d+)/i);
        if (match)
            return "S" + match[1] + "E" + match[2] + ": " + title;
        return title;
    }

    function showSubtitle() {
        var parts = [];
        if (rows.length > 0) {
            if (rowsAreEpisodes)
                parts.push(rows.length + (rows.length === 1 ? " EPISODE" : " EPISODES"));
            else if (rowsAreSeries)
                parts.push(rows.length + " SERIES");
            else
                parts.push(rows.length + (rows.length === 1 ? " SEASON" : " SEASONS"));
        }
        if ((item.path || "") !== "")
            parts.push(item.path);
        return parts.join(" - ");
    }

    Connections {
        target: usenetBackend

        function onItemsLoaded(categoryTitle, loadedRows) {
            showRoot.isLoading = false;
            showRoot.rows = loadedRows || [];
            showRoot.errorText = showRoot.rows.length === 0 ? "NO SEASONS FOUND" : "";
            if (showRoot.rows.length > 0) {
                var restore = (navListState.currentIndex !== undefined) ? navListState.currentIndex : 0;
                childList.currentIndex = Math.min(restore, showRoot.rows.length - 1);
                childList.positionViewAtIndex(childList.currentIndex, ListView.Contain);
            }
        }

        function onErrorOccurred(message) {
            showRoot.isLoading = false;
            showRoot.errorText = message || "SERIES LOAD FAILED";
        }
    }

    Component.onCompleted: {
        isLoading = true;
        errorText = "";
        usenetBackend.load_local_items(item.categoryId || "", item.path || "", item.sourceIndex || 0, item.title || "Show");
    }

    focus: true

    Keys.onUpPressed: {
        var list = childList;
        if (list.currentIndex > 0)
            list.currentIndex--;
    }
    Keys.onDownPressed: {
        var list = childList;
        if (list.currentIndex < rows.length - 1)
            list.currentIndex++;
    }
    Keys.onEnterPressed: openRow(rows[childList.currentIndex])
    Keys.onReturnPressed: {
        openRow(rows[childList.currentIndex]);
    }
    Keys.onPressed: function (event) {
        if (ListNavigation.page(childList, ListNavigation.direction(event.key), chrome.row)) {
            event.accepted = true
        } else if (event.key === Qt.Key_X && quickEpisode && quickEpisode.streamUrl) {
            event.accepted = true
            playEpisode(quickEpisode)
        } else if (event.key === Qt.Key_Escape || event.key === Qt.Key_Backspace || event.key === Qt.Key_Back) {
            goBack();
            event.accepted = true;
        }
    }

    StaticBackground {
        anchors.fill: parent
        themeName: root.currentTheme
        visible: root.staticBackgroundEnabled
        running: visible
    }

    Rectangle {
        anchors.fill: parent
        color: root.staticBackgroundEnabled ? "transparent" : root.surfaceColor
    }

    RetroFrame {
        id: chrome
        title: item.title || (rowsAreSeries ? "TV Shows" : "Series")
        subtitle: libraryName
        action: rowsAreEpisodes ? (hasResume(rows[childList.currentIndex]) ? "Resume" : "Play") : "Open"
        xAction: quickEpisode && quickEpisode.streamUrl ? (hasResume(quickEpisode) ? "Resume" : "Play first") : ""
        notice: isLoading ? "Loading..." : errorText
    }
    SectionPanel {
        id: preview
        frame: chrome
        list: childList
        active: !isLoading && childList.count > 0
        readonly property var entry: rows[childList.currentIndex] || ({})
        readonly property url poster: entry.episodeStill || entry.seasonPoster || entry.poster || entry.seriesPoster
                                       || (rowsAreSeries ? "" : item.seriesPoster || item.poster || "")
        heading: rowsAreEpisodes ? "Episode" : rowsAreSeries ? "Series" : "Season"
        title: entry.title || ""
        summary: entry.overview || entry.description || showSubtitle()
        picture: poster.toString() || entry.backdrop || (rowsAreSeries ? "" : item.backdrop || "")
        fit: !!poster.toString() && !entry.episodeStill
    }
    ListView {
        id: childList
        x: chrome.inset; y: chrome.bodyTop
        width: preview.listWidth; height: chrome.space
        model: rows
        clip: true
        delegate: ProgramRow {
            unit: chrome.unit; height: chrome.row
            selected: childList.currentIndex === index
            label: showRoot.childLabel(modelData)
        }
    }
}
