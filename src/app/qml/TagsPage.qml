// ============================================================================
// TagsPage.qml —— 标签分布页：Top20 横向条形图
// 所属：src/app/qml（QML 模块 OSMWorkbench）
//
// 作用：以 ListView + 每行"标签键 + 比例条 + 计数"展示标签分布 Top20。
// 思路：直接使用 ctrl.tagModel（TagCountModel），条宽按当前最大计数归一；
//       计数用本地化千分位格式显示。
// 调用：由 Main.qml 的主视图 StackLayout 实例化；模型随每次解析结果更新。
// ============================================================================

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: root

    property var theme: null
    property bool statsValid: false
    readonly property color bg1: theme ? theme.bg1 : "#252526"
    readonly property color bg2: theme ? theme.bg2 : "#2d2d30"
    readonly property color bg3: theme ? theme.bg3 : "#333337"
    readonly property color lineSoft: theme ? theme.lineSoft : "#333338"
    readonly property color text0: theme ? theme.text0 : "#ededed"
    readonly property color text1: theme ? theme.text1 : "#c9c9c9"
    readonly property color text3: theme ? theme.text3 : "#777777"
    readonly property color accent: theme ? theme.accent : "#ff7c34"
    readonly property color blue: theme ? theme.blue : "#4aa8ff"
    readonly property color green: theme ? theme.green : "#67cf7a"

    property real maxCount: 1

    function refreshMax() {
        maxCount = 1
    }

    Component.onCompleted: refreshMax()

    Rectangle {
        anchors.fill: parent
        anchors.margins: 14
        color: root.bg1
        border.color: root.lineSoft
        radius: 5

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 43
                color: root.bg2
                border.color: root.lineSoft

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 8

                    Label {
                        text: qsTr("标签分布 Top 20")
                        color: root.text0
                        font.bold: true
                    }

                    Item { Layout.fillWidth: true }

                    Label {
                        text: qsTr("按标签键出现次数降序")
                        color: root.text3
                        font.pixelSize: 10
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Label {
                    anchors.centerIn: parent
                    visible: !root.statsValid || tagList.count === 0
                    text: root.statsValid ? qsTr("当前文件没有标签数据。") : qsTr("解析完成后显示标签键和出现次数。")
                    color: root.text3
                }

                ListView {
                    id: tagList
                    anchors.fill: parent
                    anchors.margins: 10
                    visible: root.statsValid && tagList.count > 0
                    clip: true
                    model: ctrl.tagModel
                    spacing: 8

                    delegate: Item {
                        id: row
                        required property string key
                        required property var count
                        width: tagList.width
                        height: 30

                        Component.onCompleted: {
                            if (row.count > root.maxCount)
                                root.maxCount = row.count
                        }

                        Label {
                            id: keyLabel
                            width: Math.min(150, Math.max(74, row.width * 0.2))
                            anchors.verticalCenter: parent.verticalCenter
                            text: row.key
                            color: root.text1
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignRight
                        }

                        Rectangle {
                            id: track
                            height: 14
                            anchors.left: keyLabel.right
                            anchors.leftMargin: 10
                            anchors.right: countLabel.left
                            anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            color: root.bg3
                            radius: 2

                            Rectangle {
                                width: parent.width * Math.min(1, row.count / Math.max(1, root.maxCount))
                                height: parent.height
                                color: index % 3 === 1 ? root.blue : (index % 3 === 2 ? root.green : root.accent)
                                radius: 2
                            }
                        }

                        Label {
                            id: countLabel
                            width: 72
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            text: Number(row.count).toLocaleString(Qt.locale("zh_CN"), 'f', 0)
                            color: root.text1
                            font.family: "Cascadia Mono"
                            font.pixelSize: 11
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                }
            }
        }
    }

    Connections {
        target: ctrl
        function onStatsChanged() {
            root.refreshMax()
        }
    }
}




