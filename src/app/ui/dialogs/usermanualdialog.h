// ============================================================================
// usermanualdialog.h —— 可检索的用户手册查看器
// 所属：src/app/ui/dialogs（osm_workbench 可执行目标）
//
// 作用：左侧章节目录 + 右侧正文 + 顶部搜索框，替代原来塞进 QMessageBox 的
//       长篇富文本。F1、「帮助 → 使用说明」都打开本对话框。
// 思路：章节来自 UserManual（Markdown 资源 + 自动功能参考），按章切换
//       QTextBrowser 的 Markdown 文档；搜索在当前章内查找，找不到时顺序扫描
//       其余章节并自动跳转，因此不必把整本手册拼成一篇超长文档。
// 调用：MainWindow::actShowManual()。
// ============================================================================

#pragma once

#include "ui/usermanual.h"

#include <QDialog>
#include <QVector>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QTextBrowser;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace app {

class UserManualDialog : public QDialog
{
    Q_OBJECT
public:
    explicit UserManualDialog(QWidget *parent = nullptr);

private:
    void buildUi();
    void loadChapter(int index);
    void search(bool forward);
    bool findInCurrent(const QString &query, bool forward);

    QVector<ManualChapter> m_chapters;
    QLineEdit *m_search = nullptr;
    QLabel *m_searchState = nullptr;
    QTreeWidget *m_toc = nullptr;
    QTextBrowser *m_view = nullptr;
    int m_current = -1;
    QString m_lastQuery;
    bool m_freshChapter = true;
};

} // namespace app
