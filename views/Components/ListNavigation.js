.pragma library
.import QtQuick 2.15 as Quick

function direction(key) {
    if (key === Qt.Key_Left || key === Qt.Key_PageUp)
        return -1
    if (key === Qt.Key_Right || key === Qt.Key_PageDown)
        return 1
    return 0
}

function page(view, direction, fallbackRowHeight) {
    if (!direction || !view || !view.count || view.currentIndex === undefined
            || typeof view.positionViewAtIndex !== "function")
        return false

    const grid = view.cellWidth > 0 && view.cellHeight > 0
    const rowHeight = grid ? view.cellHeight : view.currentItem && view.currentItem.height > 0
                             ? view.currentItem.height + (view.spacing || 0) : fallbackRowHeight
    const rows = Math.max(1, Math.floor(view.height / rowHeight + .001))
    const columns = grid ? Math.max(1, Math.floor(view.width / view.cellWidth)) : 1
    const pageSize = rows * columns
    const next = Math.max(0, Math.min(view.count - 1, view.currentIndex + direction * pageSize))
    if (next === view.currentIndex)
        return true

    const first = view.indexAt(view.contentX + 1, view.contentY + 1)
    const offset = first < 0 ? 0 : Math.max(0, Math.min(pageSize - 1, view.currentIndex - first))
    view.currentIndex = next
    view.positionViewAtIndex(Math.max(0, next - offset), grid ? Quick.GridView.Beginning : Quick.ListView.Beginning)
    return true
}
