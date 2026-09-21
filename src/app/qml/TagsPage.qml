import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// 标签分布页：对应原 tagsTab 的 tagTable（两列表格：标签键 / 出现次数，最多 20 行）
Item {
    id: root

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // 表头（对应原 QTableWidget 表头，count 列固定宽度与数据行对齐）
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 28
            color: "#f5f5f5"
            border.color: "#d0d0d0"

            RowLayout {
                anchors.fill: parent
                spacing: 0
                Label {
                    text: qsTr("标签键")
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    font.bold: true
                }
                Label {
                    text: qsTr("出现次数")
                    Layout.preferredWidth: 120
                    Layout.leftMargin: 8
                    font.bold: true
                }
            }
        }

        // 数据行（对应原 QTableWidget 单元格）
        ListView {
            id: tagList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: ctrl.tagModel
            delegate: Rectangle {
                width: tagList.width
                height: 24
                color: index % 2 ? "#fafafa" : "#ffffff"

                RowLayout {
                    anchors.fill: parent
                    spacing: 0
                    Label {
                        text: model.key
                        Layout.fillWidth: true
                        Layout.leftMargin: 8
                    }
                    Label {
                        text: model.count
                        Layout.preferredWidth: 120
                        Layout.leftMargin: 8
                    }
                }

                Rectangle {
                    width: parent.width
                    height: 1
                    color: "#e0e0e0"
                    anchors.bottom: parent.bottom
                }
            }
        }
    }
}
