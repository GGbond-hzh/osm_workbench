// ============================================================================
// shortcutsdialog.cpp —— 快捷键一览实现
// 所属：src/app/ui/dialogs（osm_workbench 可执行目标）
//
// 作用：装配搜索框与分组表格，并实现过滤。
// 思路：先按固定分组顺序建树，再按“功能名 + 快捷键 + 状态 + 说明”的拼接文本
//       做大小写不敏感过滤；分组行不参与匹配，只随子项显隐。
// 调用：MainWindow::actShowShortcuts()。
// ============================================================================

#include "ui/dialogs/shortcutsdialog.h"

#include "ui/shortcutregistry.h"

#include <QBrush>
#include <QColor>
#include <QDialogButtonBox>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {

ShortcutsDialog::ShortcutsDialog(QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("ShortcutsDialog"));
    setWindowTitle(tr("快捷键一览 — OSM Workbench"));
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(720, 480);
    resize(820, 620);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *row = new QHBoxLayout;
    row->addWidget(new QLabel(tr("搜索："), this));
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("ShortcutSearch"));
    m_search->setPlaceholderText(tr("按功能名、快捷键或说明过滤，例如“导出”“Ctrl+F5”"));
    m_search->setClearButtonEnabled(true);
    row->addWidget(m_search, 1);
    layout->addLayout(row);

    m_tree = new QTreeWidget(this);
    m_tree->setObjectName(QStringLiteral("ShortcutTree"));
    m_tree->setColumnCount(4);
    m_tree->setHeaderLabels({ tr("功能"), tr("快捷键"), tr("状态"), tr("说明") });
    m_tree->setRootIsDecorated(true);
    m_tree->setAlternatingRowColors(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_tree->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    layout->addWidget(m_tree, 1);

    QHash<QString, QTreeWidgetItem *> groups;
    const auto entries = shortcutEntries();
    for (const ShortcutEntry &entry : entries) {
        if (!groups.contains(entry.group)) {
            auto *group = new QTreeWidgetItem(m_tree, QStringList{ entry.group });
            QFont font = group->font(0);
            font.setBold(true);
            group->setFont(0, font);
            group->setFirstColumnSpanned(true);
            groups.insert(entry.group, group);
        }
        QTreeWidgetItem *group = groups.value(entry.group);
        auto *item = new QTreeWidgetItem(group,
                                         { entry.action,
                                           entry.keys,
                                           entry.available ? tr("可用") : tr("待实现"),
                                           entry.note });
        item->setData(0, Qt::UserRole,
                      QStringLiteral("%1 %2 %3 %4")
                          .arg(entry.action, entry.keys,
                               entry.available ? tr("可用") : tr("待实现"), entry.note));
        if (!entry.available)
            item->setForeground(0, QBrush(QColor("#8a97a8")));
    }
    // 功能目录本身按文件/编辑/视图/工具/帮助排列，分组顺序随之固定
    m_tree->expandAll();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    if (auto *close = buttons->button(QDialogButtonBox::Close))
        close->setText(tr("关闭"));
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(m_search, &QLineEdit::textChanged, this, &ShortcutsDialog::applyFilter);
}

void ShortcutsDialog::applyFilter(const QString &text)
{
    const QString needle = text.trimmed();
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *group = m_tree->topLevelItem(i);
        bool anyVisible = false;
        for (int j = 0; j < group->childCount(); ++j) {
            QTreeWidgetItem *item = group->child(j);
            const bool match = needle.isEmpty()
                || item->data(0, Qt::UserRole).toString().contains(needle, Qt::CaseInsensitive);
            item->setHidden(!match);
            anyVisible = anyVisible || match;
        }
        group->setHidden(!anyVisible);
        if (!needle.isEmpty() && anyVisible)
            group->setExpanded(true);
    }
}

} // namespace app
