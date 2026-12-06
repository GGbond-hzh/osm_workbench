#pragma once

#include <QDockWidget>
#include <QHash>
#include <QStringList>

QT_BEGIN_NAMESPACE
class QAction;
class QLabel;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;
class QMenu;
class QToolButton;
QT_END_NAMESPACE

namespace app {

// The toolbox shares the menu actions, including shortcuts and enabled state.
class ToolboxDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit ToolboxDock(const QHash<QString, QAction *> &actions, QWidget *parent = nullptr);

private:
    void filterTools(const QString &query);
    void refreshShortcuts();
    void updateDescription();
    void toggleFavorite(const QString &id);
    QHash<QString, QAction *> m_tools;
    QStringList m_recent, m_favorites;
    QMenu *m_recentMenu = nullptr;
    QMenu *m_favoritesMenu = nullptr;
    QToolButton *m_favoriteButton = nullptr;
    QLineEdit *m_search = nullptr;
    QTreeWidget *m_tree = nullptr;
    QLabel *m_description = nullptr;
    QLabel *m_empty = nullptr;
    QHash<QTreeWidgetItem *, QAction *> m_actions;
    QHash<QTreeWidgetItem *, bool> m_expandedBeforeSearch;
    bool m_searching = false;
};

} // namespace app
