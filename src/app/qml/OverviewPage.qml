import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// 概览页：对应原 overviewTab 的 statsLabel 多行统计文本
Item {
    id: root

    Label {
        id: statsLabel
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.margins: 12
        text: ctrl.statsText
        wrapMode: Text.Wrap
        verticalAlignment: Text.AlignTop
    }
}
