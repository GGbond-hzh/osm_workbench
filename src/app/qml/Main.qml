import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OSMWorkbench

ApplicationWindow {
    id: window
    width: 720
    height: 480
    visible: true
    title: qsTr("OSM 数据工作台")

    // 文件选择对话框（对应原 QFileDialog）
    FileDialog {
        id: fileDialog
        title: qsTr("选择 OSM 文件")
        nameFilters: [qsTr("OSM 文件 (*.osm *.pbf)")]
        onAccepted: {
            // 不在 QML 中调用 QUrl 的 C++ 方法：部分 Qt Creator QML 运行时
            // 未暴露 toLocalFile()，会让选择后的文件路径保持为空。
            ctrl.setFileUrl(fileDialog.selectedFile)
        }
    }

    // 警告 / 错误弹窗（对应原 QMessageBox）
    MessageDialog {
        id: messageDialog
        title: qsTr("OSM 工作台")
        text: ""
        buttons: MessageDialog.Ok
        onAccepted: close()
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // 顶部文件栏（对应原 fileLayout：输入框 + 浏览 / 解析 / 取消）
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 8
            spacing: 6

            TextField {
                id: fileEdit
                Layout.fillWidth: true
                Layout.preferredHeight: 32
                implicitHeight: 32
                placeholderText: qsTr("选择 OSM 文件（.osm / .pbf）…")
                text: ctrl.filePath
                onTextEdited: ctrl.filePath = text
            }
            Button {
                text: qsTr("浏览…")
                enabled: !ctrl.busy
                onClicked: fileDialog.open()
            }
            Button {
                text: qsTr("解析")
                enabled: !ctrl.busy
                onClicked: ctrl.parse()
            }
            Button {
                text: qsTr("取消")
                enabled: ctrl.busy
                onClicked: ctrl.cancel()
            }
        }

        // 进度条（对应原 progressBar，解析期间显示）
        ProgressBar {
            id: progressBar
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            from: 0
            to: 100
            value: ctrl.progress
            visible: ctrl.busy
        }

        // 标签页（对应原 tabWidget：概览 / 标签分布）
        TabBar {
            id: tabBar
            Layout.fillWidth: true
            TabButton { text: qsTr("概览") }
            TabButton { text: qsTr("标签分布") }
        }

        StackLayout {
            id: stack
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabBar.currentIndex

            OverviewPage {}
            TagsPage {}
        }

        // 状态栏（对应原 statusBar，解析完成提示 5 秒；Qt 6 无 StatusBar 组件，用 ToolBar 实现）
        ToolBar {
            Layout.fillWidth: true
            Label {
                id: statusLabel
                text: ""
            }
        }
    }

    // 解析结果反馈：成功 → 状态栏提示 5 秒；失败 → 弹窗
    Connections {
        target: ctrl
        function onParseFinished() {
            statusLabel.text = qsTr("解析完成")
            statusTimer.restart()
        }
        function onParseFailed(message) {
            messageDialog.text = message
            messageDialog.open()
        }
    }

    Timer {
        id: statusTimer
        interval: 5000
        onTriggered: statusLabel.text = ""
    }
}
