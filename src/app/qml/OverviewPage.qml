// ============================================================================
// OverviewPage.qml —— 概览页：统计卡片与解析流程展示
// 所属：src/app/qml（QML 模块 OSMWorkbench）
//
// 作用：展示节点/路径/关系计数、解析耗时与内存占用四张统计卡片，以及
//       解析流程步骤条与"10 万节点 < 5 秒"性能要求提示。
// 思路：数据来自 ctrl.statsText 文本（按行前缀解析），避免为纯展示再建模型；
//       无数据时显示占位状态。
// 调用：由 Main.qml 的主视图 StackLayout 实例化；ctrl 变化时自动刷新。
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
    readonly property color bg3: theme ? theme.bg3 : "#333337"
    readonly property color lineSoft: theme ? theme.lineSoft : "#333338"
    readonly property color text0: theme ? theme.text0 : "#ededed"
    readonly property color text1: theme ? theme.text1 : "#c9c9c9"
    readonly property color text2: theme ? theme.text2 : "#999999"
    readonly property color text3: theme ? theme.text3 : "#777777"
    readonly property color accent: theme ? theme.accent : "#ff7c34"
    readonly property color accentSoft: theme ? theme.accentSoft : "#3b2a21"
    readonly property color blue: theme ? theme.blue : "#4aa8ff"
    readonly property color blueSoft: theme ? theme.blueSoft : "#213244"
    readonly property color green: theme ? theme.green : "#67cf7a"
    readonly property color yellow: theme ? theme.yellow : "#f2c94c"
    readonly property real nodeValue: statNumber(qsTr("节点数: "))
    readonly property real wayValue: statNumber(qsTr("路径数: "))
    readonly property real relationValue: statNumber(qsTr("关系数: "))
    readonly property real totalValue: nodeValue + wayValue + relationValue
    property real maxTagCount: 1

    readonly property string nodeCount: statValue(qsTr("节点数: "))
    readonly property string wayCount: statValue(qsTr("路径数: "))
    readonly property string relationCount: statValue(qsTr("关系数: "))
    readonly property string elapsedText: statValue(qsTr("解析耗时: "))
    readonly property string memoryText: statValue(qsTr("解析内存占用: "))

    function statValue(prefix) {
        if (!root.statsValid || ctrl.statsText === qsTr("尚未解析数据"))
            return "—"
        const lines = ctrl.statsText.split("\n")
        for (let i = 0; i < lines.length; ++i) {
            if (lines[i].indexOf(prefix) === 0)
                return lines[i].substring(prefix.length).trim()
        }
        return "—"
    }

    function statNumber(prefix) {
        const value = statValue(prefix)
        if (!value || value === "—")
            return 0
        const parsed = Number(String(value).replace(/,/g, ""))
        return isNaN(parsed) ? 0 : parsed
    }

    function percent(value) {
        return totalValue > 0 ? (value / totalValue * 100) : 0
    }

    function formatCount(value) {
        return Number(value).toLocaleString(Qt.locale("zh_CN"), 'f', 0)
    }

    onStatsValidChanged: {
        if (!statsValid)
            maxTagCount = 1
    }

    component StatCard: Rectangle {
        id: card
        property string label: ""
        property string value: "—"
        property string note: ""
        property color valueColor: root.accent

        Layout.fillWidth: true
        Layout.minimumWidth: 150
        Layout.preferredHeight: 108
        color: root.bg1
        border.color: root.lineSoft
        radius: 5

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 14
            spacing: 4

            Label {
                text: card.label
                color: root.text2
                font.pixelSize: 11
            }

            Label {
                Layout.fillWidth: true
                text: card.value
                color: card.valueColor
                font.family: "Cascadia Mono"
                font.pixelSize: 22
                font.bold: true
                elide: Text.ElideRight
            }

            Item { Layout.fillHeight: true }

            Label {
                Layout.fillWidth: true
                text: card.note
                color: root.text3
                font.pixelSize: 10
                elide: Text.ElideRight
            }
        }
    }

    ScrollView {
        id: overviewScroll
        anchors.fill: parent
        clip: true

        ColumnLayout {
            width: Math.max(0, overviewScroll.width - 12)
            spacing: 0

            GridLayout {
                Layout.fillWidth: true
                Layout.margins: 14
                columns: width >= 760 ? 4 : (width >= 390 ? 2 : 1)
                columnSpacing: 10
                rowSpacing: 10

                StatCard {
                    label: qsTr("节点数 node")
                    value: root.nodeCount
                    note: qsTr("OSM 节点元素")
                    valueColor: root.accent
                }

                StatCard {
                    label: qsTr("路径数 way")
                    value: root.wayCount
                    note: qsTr("由节点引用组成")
                    valueColor: root.blue
                }

                StatCard {
                    label: qsTr("关系数 relation")
                    value: root.relationCount
                    note: qsTr("包含成员和角色")
                    valueColor: root.green
                }

                StatCard {
                    label: qsTr("解析耗时")
                    value: root.elapsedText
                    note: root.memoryText !== "—" ? qsTr("内存占用 %1").arg(root.memoryText) : qsTr("等待解析结果")
                    valueColor: root.yellow
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 14
                Layout.rightMargin: 14
                Layout.preferredHeight: 380
                color: root.bg1
                border.color: root.lineSoft
                radius: 5

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 10

                    Label {
                        text: qsTr("元素类型与标签分布")
                        color: root.text0
                        font.bold: true
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        Repeater {
                            model: [
                                { label: qsTr("节点 node"), value: root.nodeValue, color: root.accent },
                                { label: qsTr("路径 way"), value: root.wayValue, color: root.blue },
                                { label: qsTr("关系 relation"), value: root.relationValue, color: root.green }
                            ]

                            delegate: ColumnLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 4

                                Label {
                                    text: modelData.label
                                    color: root.text1
                                    font.pixelSize: 10
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 9
                                    color: root.bg3
                                    radius: 2

                                    Rectangle {
                                        width: parent.width * Math.min(1, modelData.value / Math.max(1, root.totalValue))
                                        height: parent.height
                                        color: modelData.color
                                        radius: 2
                                    }
                                }

                                Label {
                                    text: root.totalValue > 0 ? root.percent(modelData.value).toFixed(1) + "%" : "—"
                                    color: root.text2
                                    font.pixelSize: 10
                                }
                            }
                        }
                    }

                    Label {
                        Layout.topMargin: 6
                        text: qsTr("标签分布 Top 6")
                        color: root.text0
                        font.bold: true
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        Label {
                            anchors.centerIn: parent
                            visible: !root.statsValid || tagPreviewRepeater.count === 0
                            text: root.statsValid ? qsTr("当前文件没有标签数据。") : qsTr("解析完成后显示标签键和出现次数。")
                            color: root.text3
                        }

                        ColumnLayout {
                            anchors.fill: parent
                            visible: root.statsValid && tagPreviewRepeater.count > 0
                            spacing: 6

                            Repeater {
                                id: tagPreviewRepeater
                                model: ctrl.tagModel

                                delegate: RowLayout {
                                    id: tagRow
                                    required property string key
                                    required property var count
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: index < 6 ? 30 : 0
                                    visible: index < 6
                                    spacing: 8

                                    Component.onCompleted: {
                                        if (tagRow.count > root.maxTagCount)
                                            root.maxTagCount = tagRow.count
                                    }

                                    Label {
                                        Layout.preferredWidth: 92
                                        text: tagRow.key
                                        color: root.text1
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignRight
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 10
                                        color: root.bg3
                                        radius: 2

                                        Rectangle {
                                            width: parent.width * Math.min(1, tagRow.count / Math.max(1, root.maxTagCount))
                                            height: parent.height
                                            radius: 2
                                            color: index % 3 === 1 ? root.blue : (index % 3 === 2 ? root.green : root.accent)
                                        }
                                    }

                                    Label {
                                        Layout.preferredWidth: 68
                                        text: root.formatCount(tagRow.count)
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
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 14
                Layout.rightMargin: 14
                Layout.preferredHeight: 154
                color: root.bg1
                border.color: root.lineSoft
                radius: 5

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 8

                    Label {
                        text: qsTr("解析流程")
                        color: root.text0
                        font.bold: true
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Repeater {
                            model: [
                                { step: "1", title: qsTr("选择文件"), text: qsTr("OSM XML、PBF 或 XML") },
                                { step: "2", title: qsTr("后台解析"), text: qsTr("解析期间可查看进度或取消") },
                                { step: "3", title: qsTr("查看统计"), text: qsTr("节点、路径、关系与标签分布") }
                            ]

                            delegate: ColumnLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 4

                                Rectangle {
                                    Layout.preferredWidth: 26
                                    Layout.preferredHeight: 26
                                    radius: 13
                                    color: root.accentSoft

                                    Label {
                                        anchors.centerIn: parent
                                        text: modelData.step
                                        color: root.accent
                                        font.bold: true
                                    }
                                }

                                Label {
                                    text: modelData.title
                                    color: root.text0
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.text
                                    color: root.text3
                                    font.pixelSize: 10
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.margins: 14
                Layout.topMargin: 0
                Layout.preferredHeight: 72
                color: root.blueSoft
                radius: 5

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 14
                    spacing: 10

                    Label {
                        text: qsTr("性能要求")
                        color: root.blue
                        font.bold: true
                    }

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("第一阶段目标为解析 10 万节点小于 5 秒。正式测试数据请以报告中的实测环境、耗时和峰值内存为准。")
                        color: root.text1
                        wrapMode: Text.WordWrap
                    }
                }
            }
        }
    }

    Connections {
        target: ctrl

        function onStatsChanged() {
            root.maxTagCount = 1
        }
    }}



