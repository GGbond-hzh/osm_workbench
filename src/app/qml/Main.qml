// ============================================================================
// Main.qml —— 应用主窗口（GUI 根界面）
// 所属：src/app/qml（QML 模块 OSMWorkbench）
//
// 作用：组装整个界面：深浅色主题色板、Ribbon 功能区（文件/数据/帮助）、
//       左右侧栏、主视图选项卡（StackLayout 承载概览/图表/标签页）、
//       文件与导出对话框、大文件导出确认、拖放导入、事件日志与状态栏。
// 思路：全部数据与操作都经 C++ 控制器 ctrl（AppController）——控件绑定其
//       属性、按钮调用其方法、Connections 监听其信号刷新状态与日志。
// 调用：由 src/app/main.cpp 经 loadFromModule("OSMWorkbench", "Main") 加载；
//       内部实例化 OverviewPage / TagsPage 两个子页面。
// ============================================================================

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OSMWorkbench

ApplicationWindow {
    id: window

    width: 1280
    height: 800
    minimumWidth: 820
    minimumHeight: 600
    visible: true
    title: qsTr("OSM Parser Workbench")

    property bool darkMode: true
    property int activeRibbon: 0
    property int activeView: 0
    property string statusText: qsTr("就绪")
    property bool statusBusy: false
    property bool statusError: false
    property bool statsValid: false
    property bool exporting: false
    property var events: []

    readonly property color bg0: darkMode ? "#1e1e1e" : "#f1f2f4"
    readonly property color bg1: darkMode ? "#252526" : "#fafafa"
    readonly property color bg2: darkMode ? "#2d2d30" : "#ffffff"
    readonly property color bg3: darkMode ? "#333337" : "#eef0f3"
    readonly property color bg4: darkMode ? "#3a3a3f" : "#e3e6ea"
    readonly property color line: darkMode ? "#414146" : "#d5d8dd"
    readonly property color lineSoft: darkMode ? "#333338" : "#e8eaed"
    readonly property color text0: darkMode ? "#ededed" : "#202124"
    readonly property color text1: darkMode ? "#c9c9c9" : "#45474b"
    readonly property color text2: darkMode ? "#999999" : "#75787e"
    readonly property color text3: darkMode ? "#777777" : "#9a9da3"
    readonly property color accent: darkMode ? "#ff7c34" : "#e8620c"
    readonly property color accentSoft: darkMode ? "#3b2a21" : "#fbe9dc"
    readonly property color blue: darkMode ? "#4aa8ff" : "#1976d2"
    readonly property color blueSoft: darkMode ? "#213244" : "#e3f0fb"
    readonly property color green: darkMode ? "#67cf7a" : "#218739"
    readonly property color greenSoft: darkMode ? "#223628" : "#e5f4e9"
    readonly property color yellow: darkMode ? "#f2c94c" : "#a77900"
    readonly property color red: darkMode ? "#ef6a64" : "#c63c36"

    palette.window: bg1
    palette.windowText: text0
    palette.base: bg2
    palette.alternateBase: bg3
    palette.text: text0
    palette.button: bg2
    palette.buttonText: text0
    palette.highlight: accent
    palette.highlightedText: "#ffffff"
    color: bg0

    function sourceName(path) {
        if (!path || path.length === 0)
            return qsTr("尚未选择文件")
        const parts = path.replace(/\\/g, "/").split("/")
        return parts[parts.length - 1] || path
    }

    function sourceFormat(path) {
        const lower = (path || "").toLowerCase()
        if (lower.endsWith(".pbf"))
            return "OSM PBF"
        if (lower.endsWith(".osmx"))
            return "OSMX"
        if (lower.endsWith(".xml") || lower.endsWith(".osm"))
            return "OSM XML"
        return qsTr("未知格式")
    }

    function hasStats() {
        return ctrl.statsText !== qsTr("尚未解析数据")
    }

    function nowText() {
        return Qt.formatDateTime(new Date(), "HH:mm:ss")
    }

    function addEvent(message, kind) {
        const next = events.slice()
        next.unshift({
            message: message,
            kind: kind || "info",
            time: nowText()
        })
        events = next.slice(0, 20)
    }

    function clearLocalState() {
        ctrl.clearStatistics()
        events = []
        statsValid = false
        statusText = qsTr("就绪")
        statusBusy = false
        statusError = false
        activeView = 0
    }

    FileDialog {
        id: exportDialog
        title: qsTr("导出数据")
        fileMode: FileDialog.SaveFile
        nameFilters: [
            qsTr("OSMX 中间格式 (*.osmx)"),
            qsTr("JSON 调试文件 (*.json)")
        ]
        onAccepted: {
            let path = selectedFile.toString()
            const lower = path.toLowerCase()
            // 按所选过滤器补默认扩展名（扩展名决定导出格式）。
            // Qt 6.10 中 selectedNameFilter 是 nameFilter 对象，用其 extensions 列表判断
            if (selectedNameFilter.extensions.indexOf("json") >= 0 && !lower.endsWith(".json"))
                path += ".json"
            else if (selectedNameFilter.extensions.indexOf("osmx") >= 0 && !lower.endsWith(".osmx"))
                path += ".osmx"
            window.exporting = true
            window.addEvent(qsTr("开始导出：%1").arg(window.sourceName(path)), "warning")
            window.statusText = qsTr("正在导出…")
            ctrl.exportTo(path)
        }
    }

    MessageDialog {
        id: exportConfirmDialog
        title: qsTr("导出确认")
        buttons: MessageDialog.Ok | MessageDialog.Cancel
        onAccepted: exportDialog.open()
    }

    FileDialog {
        id: fileDialog
        title: qsTr("选择 OSM 文件")
        nameFilters: [
            qsTr("OSM 文件 (*.osm *.pbf *.osmx)"),
            qsTr("XML 文件 (*.xml)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: {
            ctrl.clearStatistics()
            ctrl.setFileUrl(selectedFile)
            statsValid = false
            addEvent(qsTr("已选择文件：%1").arg(window.sourceName(ctrl.filePath)), "warning")
            statusText = qsTr("文件已选择，等待解析")
            statusBusy = false
            statusError = false
        }
    }

    MessageDialog {
        id: messageDialog
        title: qsTr("OSM Parser Workbench")
        buttons: MessageDialog.Ok
        onAccepted: close()
    }

    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (drop.hasUrls && drop.urls.length > 0) {
                ctrl.clearStatistics()
                ctrl.setFileUrl(drop.urls[0])
                statsValid = false
                addEvent(qsTr("已通过拖放选择文件：%1").arg(window.sourceName(ctrl.filePath)), "warning")
                statusText = qsTr("文件已选择，等待解析")
            }
        }
    }

    component RibbonButton: Button {
        id: ribbonButton
        property bool primary: false
        property bool compact: false
        implicitWidth: compact ? 76 : 88
        implicitHeight: 54
        padding: 6
        background: Rectangle {
            color: !ribbonButton.enabled
                   ? "#7a7147"
                   : (ribbonButton.hovered ? "#ffe58a" : "#ffd54f")
            border.color: "#b08a00"
            radius: 4
        }
        contentItem: Label {
            text: ribbonButton.text
            color: "#111111"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.WordWrap
            font.pixelSize: 11
            opacity: ribbonButton.enabled ? 1.0 : 0.65
        }
    }

    component YellowButton: Button {
        id: yellowButton
        implicitHeight: 34
        background: Rectangle {
            color: !yellowButton.enabled
                   ? "#7a7147"
                   : (yellowButton.hovered ? "#ffe58a" : "#ffd54f")
            border.color: "#b08a00"
            radius: 4
        }
        contentItem: Label {
            text: yellowButton.text
            color: "#111111"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            opacity: yellowButton.enabled ? 1.0 : 0.65
        }
    }

    component PanelTitle: Label {
        color: window.text0
        font.pixelSize: 12
        font.bold: true
    }

    component ValueText: Label {
        color: window.text1
        font.family: "Cascadia Mono"
        font.pixelSize: 11
        wrapMode: Text.WrapAnywhere
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 40
            color: bg1

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 24
                    Layout.preferredHeight: 24
                    radius: 5
                    color: accent

                    Label {
                        anchors.centerIn: parent
                        text: "OSM"
                        color: "#ffffff"
                        font.pixelSize: 8
                        font.bold: true
                    }
                }

                Label {
                    text: qsTr("OSM Parser Workbench")
                    color: text0
                    font.pixelSize: 13
                    font.bold: true
                }

                Rectangle {
                    Layout.maximumWidth: 620
                    Layout.fillWidth: true
                    Layout.preferredHeight: 26
                    radius: 12
                    color: bg2
                    border.color: lineSoft

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 7

                        Rectangle {
                            Layout.preferredWidth: 7
                            Layout.preferredHeight: 7
                            radius: 4
                            color: window.statusError ? window.red : (window.statusBusy ? window.yellow : window.green)
                        }

                        Label {
                            Layout.fillWidth: true
                            text: sourceName(ctrl.filePath) + (hasStats() ? qsTr(" · 解析完成") : qsTr(" · 等待解析"))
                            color: text2
                            font.pixelSize: 11
                            elide: Text.ElideMiddle
                        }
                    }
                }

                Item { Layout.fillWidth: true }

                YellowButton {
                    text: darkMode ? qsTr("浅色") : qsTr("深色")
                    implicitWidth: 54
                    implicitHeight: 28
                    onClicked: darkMode = !darkMode
                }

                YellowButton {
                    text: qsTr("说明")
                    implicitWidth: 54
                    implicitHeight: 28
                    onClicked: {
                        messageDialog.text = qsTr("当前界面覆盖第一阶段：选择 OSM/XML 文件、后台解析 node/way/relation、查看元素统计和标签分布。")
                        messageDialog.open()
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 102
            color: bg1
            border.color: line

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                TabBar {
                    id: ribbonTabs
                    Layout.fillWidth: true
                    Layout.preferredHeight: 30
                    currentIndex: activeRibbon

                    TabButton { text: qsTr("文件") }
                    TabButton { text: qsTr("数据") }
                    TabButton { text: qsTr("帮助") }

                    onCurrentIndexChanged: activeRibbon = currentIndex
                }

                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: activeRibbon

                    RowLayout {
                        spacing: 10
                        Layout.margins: 6

                        RibbonButton {
                            primary: true
                            text: qsTr("选择 OSM 文件")
                            enabled: !ctrl.busy
                            onClicked: fileDialog.open()
                        }
                        RibbonButton {
                            text: qsTr("开始解析")
                            enabled: !ctrl.busy && ctrl.filePath.length > 0
                            onClicked: window.beginParse()
                        }
                        RibbonButton {
                            text: qsTr("取消解析")
                            enabled: ctrl.busy
                            onClicked: ctrl.cancel()
                        }
                        RibbonButton {
                            text: qsTr("导出…")
                            enabled: !ctrl.busy && ctrl.filePath.length > 0 && window.statsValid
                            onClicked: {
                                // 大文件需全量解析，先确认再选保存路径
                                if (ctrl.fileSizeBytes > 100 * 1024 * 1024) {
                                    exportConfirmDialog.text = qsTr("源文件约 %1 MB，导出将重新全量解析数据，可能需要 GB 级内存与较长时间。确认导出？").arg(Math.round(ctrl.fileSizeBytes / 1048576))
                                    exportConfirmDialog.open()
                                } else {
                                    exportDialog.open()
                                }
                            }
                        }
                        RibbonButton {
                            text: qsTr("清空本页状态")
                            onClicked: clearLocalState()
                        }
                    }

                    RowLayout {
                        spacing: 10
                        Layout.margins: 6

                        RibbonButton {
                            primary: true
                            text: qsTr("文件概览")
                            onClicked: activeView = 0
                        }
                        RibbonButton {
                            text: qsTr("标签分布")
                            onClicked: activeView = 2
                        }
                        RibbonButton {
                            text: qsTr("重新解析")
                            enabled: !ctrl.busy && ctrl.filePath.length > 0
                            onClicked: window.beginParse()
                        }
                    }

                    RowLayout {
                        spacing: 10
                        Layout.margins: 6

                        RibbonButton {
                            text: qsTr("功能说明")
                            onClicked: {
                                messageDialog.text = qsTr("支持 XML/OSM/PBF/OSMX 解析，界面展示节点、路径、关系、耗时、内存和标签 Top 20。")
                                messageDialog.open()
                            }
                        }
                        RibbonButton {
                            text: qsTr("清空事件")
                            onClicked: events = []
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                Layout.preferredWidth: window.width >= 1120 ? 238 : 0
                Layout.fillHeight: true
                visible: Layout.preferredWidth > 0
                color: bg1
                border.color: line

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    TabBar {
                        id: leftTabs
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        TabButton { text: qsTr("项目") }
                        TabButton { text: qsTr("内容") }
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: leftTabs.currentIndex

                        ScrollView {
                            id: projectScroll
                            clip: true

                            ColumnLayout {
                                width: Math.max(0, projectScroll.width - 12)
                                spacing: 0

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    text: qsTr("当前文件")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 58
                                    Layout.leftMargin: 8
                                    Layout.rightMargin: 8
                                    color: ctrl.filePath.length > 0 ? blueSoft : bg2
                                    radius: 4

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 8
                                        spacing: 3

                                        Label {
                                            Layout.fillWidth: true
                                            text: sourceName(ctrl.filePath)
                                            color: ctrl.filePath.length > 0 ? blue : text2
                                            elide: Text.ElideMiddle
                                            font.bold: true
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: sourceFormat(ctrl.filePath)
                                            color: text3
                                            font.pixelSize: 10
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    text: qsTr("解析摘要")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                Repeater {
                                    model: [
                                        { label: qsTr("节点 node"), value: window.hasStats() ? statValue(qsTr("节点数: ")) : "—", color: accent },
                                        { label: qsTr("路径 way"), value: window.hasStats() ? statValue(qsTr("路径数: ")) : "—", color: blue },
                                        { label: qsTr("关系 relation"), value: window.hasStats() ? statValue(qsTr("关系数: ")) : "—", color: green }
                                    ]

                                    delegate: Rectangle {
                                        required property var modelData
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 52
                                        Layout.leftMargin: 8
                                        Layout.rightMargin: 8
                                        Layout.bottomMargin: 6
                                        radius: 4
                                        color: bg2
                                        border.color: lineSoft

                                        ColumnLayout {
                                            anchors.fill: parent
                                            anchors.margins: 8
                                            spacing: 1

                                            Label {
                                                text: modelData.label
                                                color: text3
                                                font.pixelSize: 10
                                            }

                                            Label {
                                                text: modelData.value
                                                color: modelData.color
                                                font.family: "Cascadia Mono"
                                                font.pixelSize: 17
                                                font.bold: true
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        ScrollView {
                            id: contentsScroll
                            clip: true

                            ColumnLayout {
                                width: Math.max(0, contentsScroll.width - 12)
                                spacing: 8
                                Layout.margins: 10

                                Label {
                                    text: qsTr("元素图层")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                Repeater {
                                    model: [
                                        { text: qsTr("节点 nodes"), color: accent },
                                        { text: qsTr("路径 ways"), color: blue },
                                        { text: qsTr("关系 relations"), color: green }
                                    ]

                                    delegate: RowLayout {
                                        required property var modelData
                                        Layout.fillWidth: true
                                        spacing: 8

                                        CheckBox {
                                            checked: true
                                        }

                                        Rectangle {
                                            Layout.preferredWidth: 10
                                            Layout.preferredHeight: 10
                                            radius: 2
                                            color: modelData.color
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: modelData.text
                                            color: text1
                                        }
                                    }
                                }

                                Label {
                                    Layout.topMargin: 10
                                    text: qsTr("标签列表")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                Label {
                                    text: qsTr("Top 20 标签键在「标签分布」页展示。")
                                    color: text2
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                TabBar {
                    id: viewTabs
                    Layout.fillWidth: true
                    Layout.preferredHeight: 32
                    currentIndex: activeView

                    TabButton { text: qsTr("文件解析") }
                    TabButton { text: qsTr("统计图表") }
                    TabButton { text: qsTr("标签分布") }

                    onCurrentIndexChanged: activeView = currentIndex
                }

                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: activeView

                    Item {
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 18
                            color: bg1
                            radius: 7
                            border.color: line

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 28
                                spacing: 14

                                Label {
                                    text: qsTr("OSM XML / PBF / OSMX PARSER · PHASE 1")
                                    color: accent
                                    font.pixelSize: 11
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("选择 OSM 文件并开始解析")
                                    color: text0
                                    font.pixelSize: 25
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("读取 node、way、relation 和标签数据，后台解析并显示进度。完成后可查看元素数量、耗时、内存占用和标签分布。")
                                    color: text2
                                    wrapMode: Text.WordWrap
                                    font.pixelSize: 12
                                }

                                RowLayout {
                                    spacing: 8

                                    YellowButton {
                                        text: qsTr("选择 OSM 文件")
                                        enabled: !ctrl.busy
                                        implicitHeight: 34
                                        onClicked: fileDialog.open()
                                    }

                                    YellowButton {
                                        text: qsTr("开始解析")
                                        enabled: !ctrl.busy && ctrl.filePath.length > 0
                                        implicitHeight: 34
                                        onClicked: window.beginParse()
                                    }

                                    YellowButton {
                                        text: qsTr("取消")
                                        enabled: ctrl.busy
                                        implicitHeight: 34
                                        onClicked: ctrl.cancel()
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 76
                                    Layout.topMargin: 4
                                    color: bg2
                                    border.color: line
                                    radius: 5

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 12

                                        Rectangle {
                                            Layout.preferredWidth: 34
                                            Layout.preferredHeight: 34
                                            radius: 17
                                            color: accentSoft

                                            Label {
                                                anchors.centerIn: parent
                                                text: "↑"
                                                color: accent
                                                font.pixelSize: 18
                                                font.bold: true
                                            }
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            Label {
                                                text: qsTr("也可以把 .osm / .pbf / .osmx 文件拖到窗口内")
                                                color: text0
                                            }

                                            Label {
                                                text: qsTr("解析在本机完成，文件不会上传到网络。")
                                                color: text3
                                                font.pixelSize: 10
                                            }
                                        }
                                    }
                                }

                                Item { Layout.fillHeight: true }

                                Label {
                                    Layout.fillWidth: true
                                    text: ctrl.filePath.length > 0
                                          ? qsTr("当前文件：%1").arg(ctrl.filePath)
                                          : qsTr("尚未选择文件")
                                    color: text2
                                    elide: Text.ElideMiddle
                                }

                                ProgressBar {
                                    Layout.fillWidth: true
                                    visible: ctrl.busy || ctrl.progress > 0
                                    from: 0
                                    to: 100
                                    value: ctrl.progress
                                }
                            }
                        }
                    }

                    OverviewPage {
                        theme: window
                        statsValid: window.statsValid
                    }
                    TagsPage {
                        theme: window
                        statsValid: window.statsValid
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: window.width >= 1320 ? 292 : 0
                Layout.fillHeight: true
                visible: Layout.preferredWidth > 0
                color: bg1
                border.color: line

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    TabBar {
                        id: rightTabs
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        TabButton { text: qsTr("解析信息") }
                        TabButton { text: qsTr("事件日志") }
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: rightTabs.currentIndex

                        ScrollView {
                            id: propsScroll
                            clip: true

                            ColumnLayout {
                                width: Math.max(0, propsScroll.width - 12)
                                spacing: 0

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    text: qsTr("源文件")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                GridLayout {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 10
                                    Layout.rightMargin: 10
                                    columns: 2
                                    columnSpacing: 8
                                    rowSpacing: 6

                                    Label { text: qsTr("文件名"); color: text3; font.pixelSize: 11 }
                                    ValueText { Layout.fillWidth: true; text: sourceName(ctrl.filePath) }
                                    Label { text: qsTr("格式"); color: text3; font.pixelSize: 11 }
                                    ValueText { Layout.fillWidth: true; text: sourceFormat(ctrl.filePath) }
                                    Label { text: qsTr("状态"); color: text3; font.pixelSize: 11 }
                                    ValueText {
                                        Layout.fillWidth: true
                                        text: window.statusError ? qsTr("解析失败") : (window.hasStats() ? qsTr("解析完成") : (ctrl.busy ? qsTr("正在解析") : qsTr("等待解析")))
                                        color: window.statusError ? window.red : (window.hasStats() ? window.green : window.text1)
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    Layout.topMargin: 16
                                    text: qsTr("解析结果")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.leftMargin: 10
                                    Layout.rightMargin: 10
                                    text: ctrl.statsText
                                    color: text1
                                    font.family: "Cascadia Mono"
                                    font.pixelSize: 11
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        ScrollView {
                            id: eventsScroll
                            clip: true

                            ColumnLayout {
                                width: Math.max(0, eventsScroll.width - 12)
                                spacing: 0

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    text: qsTr("运行事件")
                                    color: text3
                                    font.pixelSize: 10
                                    font.bold: true
                                }

                                ListView {
                                    id: eventList
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.min(620, eventList.contentHeight)
                                    model: events
                                    interactive: false

                                    delegate: Rectangle {
                                        required property var modelData
                                        width: ListView.view.width
                                        height: eventColumn.implicitHeight + 14
                                        color: "transparent"
                                        border.color: lineSoft

                                        RowLayout {
                                            id: eventColumn
                                            anchors.left: parent.left
                                            anchors.right: parent.right
                                            anchors.verticalCenter: parent.verticalCenter
                                            anchors.leftMargin: 9
                                            anchors.rightMargin: 9
                                            spacing: 7

                                            Rectangle {
                                                Layout.preferredWidth: 7
                                                Layout.preferredHeight: 7
                                                radius: 4
                                                color: modelData.kind === "success" ? green
                                                       : modelData.kind === "warning" ? window.yellow
                                                       : modelData.kind === "error" ? window.red
                                                       : text3
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: modelData.message
                                                color: text1
                                                wrapMode: Text.WordWrap
                                                font.pixelSize: 11
                                            }

                                            Label {
                                                text: modelData.time
                                                color: text3
                                                font.family: "Cascadia Mono"
                                                font.pixelSize: 9
                                            }
                                        }
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    Layout.margins: 10
                                    visible: events.length === 0
                                    text: qsTr("暂无运行事件。")
                                    color: text3
                                }
                            }
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            color: bg1
            border.color: line

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                spacing: 10

                Rectangle {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    radius: 4
                    color: window.statusError ? window.red : (window.statusBusy ? window.yellow : window.green)
                }

                Label {
                    text: statusText
                    color: text2
                    font.pixelSize: 11
                }

                ProgressBar {
                    Layout.preferredWidth: Math.min(250, window.width * 0.24)
                    Layout.preferredHeight: 8
                    visible: ctrl.busy || ctrl.progress > 0
                    from: 0
                    to: 100
                    value: ctrl.progress
                }

                Item { Layout.fillWidth: true }

                Label {
                    text: sourceName(ctrl.filePath)
                    color: text3
                    font.family: "Cascadia Mono"
                    font.pixelSize: 10
                    elide: Text.ElideMiddle
                }
            }
        }
    }

    Connections {
        target: ctrl

        function onBusyChanged() {
            statusBusy = ctrl.busy
            if (ctrl.busy) {
                statusError = false
                statusText = window.exporting ? qsTr("正在导出…") : qsTr("正在解析…")
            }
        }

        function onParseFinished() {
            statusBusy = false
            statusError = false
            statsValid = true
            statusText = qsTr("解析完成")
            addEvent(qsTr("解析完成：%1").arg(window.sourceName(ctrl.filePath)), "success")
            activeView = 1
        }

        function onParseFailed(message) {
            statusBusy = false
            statusError = true
            statsValid = false
            statusText = qsTr("解析失败")
            addEvent(message, "error")
            messageDialog.text = message
            messageDialog.open()
        }

        function onExportFinished(path, elapsedMs) {
            window.exporting = false
            statusBusy = false
            statusError = false
            statusText = qsTr("导出完成")
            addEvent(qsTr("导出完成：%1（耗时 %2 s）").arg(window.sourceName(path)).arg((elapsedMs / 1000).toFixed(1)), "success")
        }

        function onExportFailed(message) {
            window.exporting = false
            statusBusy = false
            statusError = true
            statusText = qsTr("导出失败")
            addEvent(message, "error")
            messageDialog.text = message
            messageDialog.open()
        }
    }

    function statValue(prefix) {
        const lines = ctrl.statsText.split("\n")
        for (let i = 0; i < lines.length; ++i) {
            if (lines[i].indexOf(prefix) === 0)
                return lines[i].substring(prefix.length).trim()
        }
        return "—"
    }

    function beginParse() {
        statsValid = false
        statusError = false
        activeView = 0
        ctrl.clearStatistics()
        ctrl.parse()
    }
}


