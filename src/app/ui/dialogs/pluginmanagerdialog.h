// ============================================================================
// ui/dialogs/pluginmanagerdialog.h —— 「插件 → 管理并安装插件…」
//
// 职责：仿 QGIS 的插件管理器：左侧分类、中间插件列表（勾选 = 启用）、
//       右侧详情、底部安装/卸载/帮助。
// 核心约束：Qt 不能安全地热卸载插件（注册过的 std::function 会悬垂），
//       所以**启用/禁用/卸载一律"下次启动生效"**，界面上必须说清楚，
//       不能让人以为取消勾选当场就停用了。
// ============================================================================

#pragma once

#include <QtWidgets/QDialog>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTextBrowser;
QT_END_NAMESPACE

namespace app {

class PluginManagerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PluginManagerDialog(QWidget *parent = nullptr);

private:
    enum class Category { All, Installed, FromZip, Settings };

    void buildUi();
    void reloadList();
    void showDetail(QListWidgetItem *item);
    void setPluginEnabled(const QString &id, bool enabled);
    void uninstallCurrent();
    void installFromZip();
    void openPluginFolder();
    void showCategory(Category category);

    QLineEdit *m_search = nullptr;
    QListWidget *m_categories = nullptr;
    QListWidget *m_plugins = nullptr;
    QTextBrowser *m_detail = nullptr;
    QPushButton *m_uninstallButton = nullptr;
    QLabel *m_summary = nullptr;

    Category m_category = Category::All;
    QStringList m_disabledIds;
};

} // namespace app
