// ============================================================================
// shortcutsdialog.h —— 可搜索的快捷键一览
// 所属：src/app/ui/dialogs（osm_workbench 可执行目标）
//
// 作用：把 ShortcutRegistry 的条目按“文件 / 编辑 / 视图与地图 / 工具 / 帮助 /
//       画布手势”分组展示，支持按功能名、快捷键或说明过滤。
// 思路：树形控件只建一次，搜索时隐藏不匹配的行；分组在子项全部隐藏时一起
//       隐藏。内容来自功能目录，避免文档与程序各写一份。
// 调用：MainWindow::actShowShortcuts()（F1 旁边的 Ctrl+F1）。
// ============================================================================

#pragma once

#include <QDialog>

QT_BEGIN_NAMESPACE
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace app {

class ShortcutsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ShortcutsDialog(QWidget *parent = nullptr);

private:
    void applyFilter(const QString &text);

    QLineEdit *m_search = nullptr;
    QTreeWidget *m_tree = nullptr;
};

} // namespace app
