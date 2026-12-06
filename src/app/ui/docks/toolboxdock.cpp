#include "toolboxdock.h"

#include "ui/featurecatalog.h"
#include "ui/glassstyle.h"
#include "ui/icons.h"
#include "ui/thememanager.h"

#include <QAction>
#include <QCursor>
#include <QElapsedTimer>
#include <QLabel>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPainter>
#include <QMenu>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>

namespace app {
namespace {

constexpr int GroupPathRole = Qt::UserRole + 1;
constexpr int SearchTermsRole = Qt::UserRole + 2;

class ToolboxRowDelegate final : public QStyledItemDelegate
{
public:
    explicit ToolboxRowDelegate(QTreeWidget *tree) : QStyledItemDelegate(tree), m_tree(tree)
    {
        m_clock.start();
        m_beam.setInterval(45);
        connect(&m_beam, &QTimer::timeout, this, [this] {
            auto *viewport = m_tree->viewport();
            const QPoint point = viewport->mapFromGlobal(QCursor::pos());
            if (!viewport->isVisible() || !viewport->rect().contains(point)) {
                m_beam.stop();
                return;
            }
            viewport->update(m_tree->visualRect(m_tree->indexAt(point)));
        });
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QSize size = QStyledItemDelegate::sizeHint(option, index);
        return QSize(size.width() + 8, qMax(30, size.height() + 4));
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const auto &theme = ThemeManager::instance().theme();
        const QRectF surface = QRectF(option.rect).adjusted(1, 1, -2, -1);
        const QPointF light = m_tree->viewport()->mapFromGlobal(QCursor::pos());
        paintFrostedSurface(*painter, surface, 8, theme.accent, light, hovered ? 0.85 : 0.0);
        if (selected) {
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(QPen(theme.accentSoft, 2));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(surface, 8, 8);
            painter->restore();
        }
        const qreal beamStrength = hovered ? 0.8 : (selected ? 0.4 : 0.12);
        paintBorderBeam(*painter, surface, 8, theme.accent,
                        m_clock.elapsed() * 0.16 + option.rect.top() * 1.2, beamStrength);
        if (hovered && !m_beam.isActive())
            m_beam.start();
        QStyleOptionViewItem label(option);
        label.rect.adjust(4, 0, -4, 0);
        label.state &= ~(QStyle::State_MouseOver | QStyle::State_Selected);
        QStyledItemDelegate::paint(painter, label, index);
    }

private:
    QTreeWidget *m_tree;
    QElapsedTimer m_clock;
    mutable QTimer m_beam;
};

} // namespace

ToolboxDock::ToolboxDock(const QHash<QString, QAction *> &actions,
                         QWidget *parent)
    : QDockWidget(tr("工具箱"), parent)
{
    setObjectName(QStringLiteral("ToolboxDock"));
    setMinimumWidth(250);
    auto *body = new QWidget(this);
    auto *layout = new QVBoxLayout(body);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    auto *heading = new QHBoxLayout;
    heading->setSpacing(6);
    auto *sparkle = new QLabel(body);
    sparkle->setFixedSize(20, 20);
    heading->addWidget(sparkle);
    auto *title = new QLabel(tr("分析与处理工具"), body);
    title->setObjectName(QStringLiteral("ToolboxSectionTitle"));
    heading->addWidget(title, 1);
    auto *count = new QLabel(body);
    count->setObjectName(QStringLiteral("ToolboxCountBadge"));
    heading->addWidget(count);
    layout->addLayout(heading);
    m_search = new QLineEdit(body);
    m_search->setObjectName(QStringLiteral("ToolboxSearch"));
    m_search->setPlaceholderText(tr("搜索工具，如断链、缺名、转坐标"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumHeight(30);
    layout->addWidget(m_search);
    auto *shortcuts = new QHBoxLayout;
    for (int i = 0; i < 2; ++i) {
        auto *button = new QToolButton(body);
        button->setObjectName(i == 0 ? QStringLiteral("RecentTools") : QStringLiteral("FavoriteTools"));
        button->setText(i == 0 ? tr("最近使用") : tr("收藏工具"));
        button->setPopupMode(QToolButton::InstantPopup);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        auto *menu = new QMenu(button); button->setMenu(menu);
        if (i == 0) m_recentMenu = menu; else m_favoritesMenu = menu;
        shortcuts->addWidget(button);
    }
    layout->addLayout(shortcuts);
    m_tree = new QTreeWidget(body);
    m_tree->setObjectName(QStringLiteral("ToolboxTree"));
    m_tree->setItemDelegate(new ToolboxRowDelegate(m_tree));
    m_tree->setMouseTracking(true);
    m_tree->viewport()->setAttribute(Qt::WA_Hover);
    m_tree->setHeaderHidden(true);
    m_tree->setIndentation(16);
    m_tree->setUniformRowHeights(true);
    m_tree->setAnimated(true);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tree->setTextElideMode(Qt::ElideRight);
    m_tree->setMinimumWidth(0);
    layout->addWidget(m_tree, 1);
    m_empty = new QLabel(tr("没有找到匹配的工具\n请尝试名称或分组关键词"), body);
    m_empty->setObjectName(QStringLiteral("ToolboxEmpty"));
    m_empty->setAlignment(Qt::AlignCenter);
    m_empty->setWordWrap(true);
    m_empty->hide();
    layout->addWidget(m_empty);
    m_description = new QLabel(tr("双击工具或按 Enter 运行。\n标记“规划中”的工具可查看方案。"), body);
    m_description->setObjectName(QStringLiteral("ToolboxDescription"));
    m_description->setTextFormat(Qt::PlainText);
    m_description->setWordWrap(true);
    m_description->setMinimumHeight(54);
    layout->addWidget(m_description);
    m_favoriteButton = new QToolButton(body);
    m_favoriteButton->setObjectName(QStringLiteral("ToggleToolFavorite"));
    m_favoriteButton->setText(tr("收藏选中工具"));
    m_favoriteButton->setEnabled(false);
    layout->addWidget(m_favoriteButton);
    connect(m_favoriteButton, &QToolButton::clicked, this, [this] {
        if (auto *action = m_actions.value(m_tree->currentItem())) toggleFavorite(action->data().toString());
    });
    setWidget(body);

    QHash<QString, QTreeWidgetItem *> groups;
    const QHash<QString, QString> aliases = {
        {QStringLiteral("job2.topology.dangling"), tr("断链 断路 路网断线 尽头路")},
        {QStringLiteral("job2.topology.isolated"), tr("孤点 散点 未引用节点")},
        {QStringLiteral("job2.topology.duplicate"), tr("重合点 重复点 去重")},
        {QStringLiteral("job2.attr.roadname"), tr("缺名 无名道路 路名")},
        {QStringLiteral("job2.attr.roadclass"), tr("道路分类 道路类型 等级")},
        {QStringLiteral("job2.attr.oneway"), tr("单向 方向 通行方向")},
        {QStringLiteral("job2.allchecks"), tr("一键质检 全部检查 六项检查")},
        {QStringLiteral("job2.quality.score"), tr("质量分 质检评分")},
        {QStringLiteral("job3.coord.convert"), tr("转坐标 换坐标 经纬度 WGS84 GCJ02 BD09")},
        {QStringLiteral("job3.coord.projection"), tr("重投影 墨卡托 UTM EPSG")}
    };
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        // Keep implemented and planned processing modules. Ordinary workspace
        // commands stay in the menus/toolbars, sharing their existing actions.
        // 插件命令也进工具箱：它们是"用户装进来的工具"，与内置处理模块同质，
        // 单独归到「插件」分组，一眼能看出哪些是装上去的。
        // 「管理并安装插件…」是管理入口，不是工具，不要进工具箱
        if (spec.id == QLatin1String("plugin.manager"))
            continue;
        const bool isPlugin = spec.menu == FeatureMenu::Plugins;
        if (!spec.toolboxVisible)
            continue;
        if (spec.id.startsWith(QLatin1String("edit.")) ||
            (!isPlugin && spec.job != FeatureJob::Job2CleanQa &&
             spec.job != FeatureJob::Job3GeoExport && spec.job != FeatureJob::Job4Toolkit)) continue;
        QAction *action = actions.value(spec.id);
        if (!action) continue;
        QString group;
        if (isPlugin) group = tr("插件");
        else if (spec.id.startsWith(QLatin1String("job2.topology."))) group = tr("数据检查/拓扑检查");
        else if (spec.id.startsWith(QLatin1String("job2.attr."))) group = tr("数据检查/道路属性分析");
        else if (spec.id.startsWith(QLatin1String("job2.quality."))) group = tr("数据质量/评分与报告");
        else if (spec.id.startsWith(QLatin1String("job2.clean."))) group = tr("数据质量/自动清洗");
        else if (spec.id.startsWith(QLatin1String("job2."))) group = tr("数据检查");
        else if (spec.id.startsWith(QLatin1String("job3.coord."))) group = tr("坐标与投影");
        else if (spec.id.startsWith(QLatin1String("tool."))) group = tr("地图工具");
        else if (spec.job == FeatureJob::Job4Toolkit) group = tr("效率与配置");
        else if (spec.id.startsWith(QLatin1String("edit."))) group = tr("要素编辑");
        else if (spec.id.startsWith(QLatin1String("file."))) group = tr("文件与工程");
        else if (spec.id.startsWith(QLatin1String("view."))) group = tr("视图与布局");
        else group = tr("帮助");
        QTreeWidgetItem *parentItem = nullptr;
        QString path;
        for (const auto &part : group.split(QLatin1Char('/'))) {
            path += QLatin1Char('/') + part;
            auto *node = groups.value(path);
            if (!node) {
                node = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_tree);
                node->setText(0, part);
                QFont font = node->font(0); font.setBold(true); node->setFont(0, font);
                groups.insert(path, node);
            }
            parentItem = node;
        }
        auto *item = new QTreeWidgetItem(parentItem);
        item->setData(0, Qt::UserRole, spec.id);
        item->setData(0, GroupPathRole, QString(group).replace(QLatin1Char('/'), QStringLiteral(" / ")));
        item->setData(0, SearchTermsRole, aliases.value(spec.id));
        const bool planned = spec.status == FeatureStatus::Planned;
        const auto sync = [this, item, action, planned] {
            const QString title = action->text().remove(QLatin1Char('&'))
                + (planned ? tr(" · 规划中") : !action->isEnabled() ? tr(" · 不可用") : QString());
            const bool titleChanged = title != item->text(0);
            item->setText(0, title);
            item->setIcon(0, action->icon().isNull()
                ? makeIcon(planned ? QStringLiteral("gear") : QStringLiteral("check"),
                           planned ? ThemeManager::instance().theme().text3 : ThemeManager::instance().theme().accent, 16)
                : action->icon());
            QString tip = item->data(0, GroupPathRole).toString() + QLatin1Char('\n') + action->toolTip();
            if (!action->isEnabled() && !action->statusTip().isEmpty() && action->statusTip() != action->toolTip())
                tip += QLatin1Char('\n') + action->statusTip();
            item->setToolTip(0, tip);
            // Keep unavailable tools selectable so their explanation remains readable.
            item->setForeground(0, action->isEnabled() ? ThemeManager::instance().theme().text0
                                                     : ThemeManager::instance().theme().text3);
            if (action->isCheckable()) item->setCheckState(0, action->isChecked() ? Qt::Checked : Qt::Unchecked);
            item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
            if (titleChanged && !m_search->text().isEmpty()) filterTools(m_search->text());
            if (m_tree->currentItem() == item) updateDescription();
        };
        m_actions.insert(item, action);
        m_tools.insert(spec.id, action);
        connect(action, &QAction::triggered, this, [this, id = spec.id] {
            m_recent.removeAll(id); m_recent.prepend(id);
            while (m_recent.size() > 5) m_recent.removeLast();
            QSettings().setValue(QStringLiteral("Toolbox/recentTools"), m_recent);
            // Rebuild after the menu activation has returned.
            QTimer::singleShot(0, this, &ToolboxDock::refreshShortcuts);
        });
        connect(action, &QAction::changed, this, sync);
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, sync);
        sync();
    }
    const QStringList order = {tr("数据检查"), tr("数据质量"), tr("地图工具"), tr("要素编辑"),
        tr("坐标与投影"), tr("文件与工程"), tr("视图与布局"),
        tr("效率与配置"), tr("帮助")};
    int position = 0;
    for (const auto &name : order) {
        if (auto *item = groups.value(QLatin1Char('/') + name)) {
            m_tree->takeTopLevelItem(m_tree->indexOfTopLevelItem(item));
            m_tree->insertTopLevelItem(position++, item);
        }
    }
    m_tree->collapseAll();
    for (const auto &name : {tr("数据检查"), tr("数据质量")})
        if (auto *item = groups.value(QLatin1Char('/') + name)) item->setExpanded(true);
    int plannedCount = 0;
    for (auto *action : m_actions)
        if (const auto *spec = FeatureCatalog::find(action->data().toString()); spec && spec->status == FeatureStatus::Planned)
            ++plannedCount;
    count->setText(tr("%1 项").arg(m_actions.size()));
    count->setToolTip(tr("已实现 %1 项 · 规划中 %2 项").arg(m_actions.size() - plannedCount).arg(plannedCount));
    auto *searchAdornment = m_search->addAction(QIcon(), QLineEdit::LeadingPosition);
    const auto refreshDecorations = [this, groups, sparkle, searchAdornment] {
        const auto &t = ThemeManager::instance().theme();
        sparkle->setPixmap(makeIcon(QStringLiteral("sparkle"), t.accent, 18).pixmap(18));
        searchAdornment->setIcon(makeIcon(QStringLiteral("search"), t.text2, 16));
        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
            const auto &name = it.key();
            QString key = QStringLiteral("toolbox");
            QColor color = t.accent;
            if (name.contains(tr("拓扑"))) { key = QStringLiteral("browser-geometry"); color = t.blue; }
            else if (name.contains(tr("道路"))) { key = QStringLiteral("road"); color = t.cyan; }
            else if (name.contains(tr("评分")) || name.contains(tr("质量"))) { key = QStringLiteral("check"); color = t.green; }
            else if (name.contains(tr("坐标"))) { key = QStringLiteral("browser-geometry"); color = t.purple; }
            else if (name.contains(tr("导出"))) { key = QStringLiteral("export"); color = t.blue; }
            else if (name.contains(tr("配置"))) { key = QStringLiteral("gear"); color = t.purple; }
            QPixmap pm(22, 22); pm.fill(Qt::transparent);
            QPainter painter(&pm); painter.setRenderHint(QPainter::Antialiasing);
            auto soft = color; soft.setAlpha(24);
            painter.setPen(Qt::NoPen); painter.setBrush(soft); painter.drawRoundedRect(QRectF(0, 0, 22, 22), 6, 6);
            painter.drawPixmap(3, 3, makeIcon(key, color, 16).pixmap(16));
            painter.end();
            it.value()->setIcon(0, QIcon(pm));
        }
    };
    refreshDecorations();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, refreshDecorations);
    connect(m_search, &QLineEdit::textChanged, this, &ToolboxDock::filterTools);
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        if (auto *action = m_actions.value(item)) {
            if (action->isEnabled()) action->trigger();
        }
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this] {
        updateDescription();
        refreshShortcuts();
    });
    connect(m_search, &QLineEdit::returnPressed, this, [this] {
        if (auto *item = m_tree->currentItem(); item && !item->isHidden()) {
            if (auto *action = m_actions.value(item); action && action->isEnabled()) action->trigger();
        }
    });
    QSettings settings;
    const auto validIds = [this](const QStringList &ids, int limit) {
        QStringList result;
        for (const auto &id : ids)
            if (m_tools.contains(id) && !result.contains(id) && result.size() < limit) result.append(id);
        return result;
    };
    m_recent = validIds(settings.value(QStringLiteral("Toolbox/recentTools")).toStringList(), 5);
    m_favorites = validIds(settings.value(QStringLiteral("Toolbox/favoriteTools")).toStringList(), 10);
    refreshShortcuts();
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &point) {
        auto *item = m_tree->itemAt(point);
        auto *action = m_actions.value(item); if (!action) return;
        m_tree->setCurrentItem(item);
        QMenu menu(this);
        menu.addAction(m_favorites.contains(action->data().toString()) ? tr("取消收藏") : tr("收藏此工具"),
                       this, [this, action] { toggleFavorite(action->data().toString()); });
        menu.exec(m_tree->viewport()->mapToGlobal(point));
    });
}

void ToolboxDock::refreshShortcuts()
{
    const auto populate = [this](QMenu *menu, const QStringList &ids, const QString &empty) {
        menu->clear();
        for (const auto &id : ids) if (auto *action = m_tools.value(id)) menu->addAction(action);
        if (menu->isEmpty()) menu->addAction(empty)->setEnabled(false);
    };
    populate(m_recentMenu, m_recent, tr("使用工具后会显示在这里"));
    populate(m_favoritesMenu, m_favorites, tr("选中工具后点击下方收藏按钮"));
    auto *action = m_actions.value(m_tree->currentItem());
    const bool saved = action && m_favorites.contains(action->data().toString());
    m_favoriteButton->setEnabled(action && (saved || m_favorites.size() < 10));
    m_favoriteButton->setText(saved ? tr("取消收藏") : tr("收藏选中工具"));
    m_favoriteButton->setToolTip(tr("最多收藏 10 个工具；收藏只保存入口，不运行工具。"));
}

void ToolboxDock::toggleFavorite(const QString &id)
{
    if (!m_tools.contains(id)) return;
    if (m_favorites.contains(id)) m_favorites.removeAll(id);
    else if (m_favorites.size() < 10) m_favorites.append(id);
    QSettings().setValue(QStringLiteral("Toolbox/favoriteTools"), m_favorites);
    refreshShortcuts();
}

void ToolboxDock::filterTools(const QString &query)
{
    const auto text = query.simplified();
    const auto terms = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const bool searching = !text.isEmpty();
    if (searching && !m_searching) {
        m_expandedBeforeSearch.clear();
        std::function<void(QTreeWidgetItem *)> remember = [&](QTreeWidgetItem *node) {
            if (node->childCount()) m_expandedBeforeSearch.insert(node, node->isExpanded());
            for (int i = 0; i < node->childCount(); ++i) remember(node->child(i));
        };
        for (int i = 0; i < m_tree->topLevelItemCount(); ++i) remember(m_tree->topLevelItem(i));
    }
    m_searching = searching;
    std::function<bool(QTreeWidgetItem *, bool)> visit = [&](QTreeWidgetItem *item, bool parentMatches) {
        const QString searchable = item->text(0) + QLatin1Char(' ')
            + item->data(0, GroupPathRole).toString() + QLatin1Char(' ')
            + item->data(0, SearchTermsRole).toString();
        const bool matches = parentMatches || std::all_of(terms.cbegin(), terms.cend(), [&](const QString &term) {
            return searchable.contains(term, Qt::CaseInsensitive);
        });
        bool visible = matches;
        for (int i = 0; i < item->childCount(); ++i) visible = visit(item->child(i), matches) || visible;
        item->setHidden(!visible);
        if (searching && visible && item->childCount()) item->setExpanded(true);
        else if (!searching && m_expandedBeforeSearch.contains(item)) item->setExpanded(m_expandedBeforeSearch.value(item));
        return visible;
    };
    bool found = false;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) found = visit(m_tree->topLevelItem(i), false) || found;
    m_empty->setVisible(!found);
    m_tree->setVisible(found);
    const auto visibleLeaf = [](QTreeWidgetItem *item) {
        if (!item || item->childCount()) return false;
        for (auto *node = item; node; node = node->parent())
            if (node->isHidden()) return false;
        return true;
    };
    if (searching && !visibleLeaf(m_tree->currentItem())) {
        m_tree->setCurrentItem(nullptr);
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (visibleLeaf(*it)) { m_tree->setCurrentItem(*it); break; }
    }
    if (!searching) m_expandedBeforeSearch.clear();
}

void ToolboxDock::updateDescription()
{
    auto *item = m_tree->currentItem();
    auto *action = m_actions.value(item);
    if (!action) {
        m_description->setText(tr("双击工具或按 Enter 运行。"));
        return;
    }
    QString text = item->data(0, GroupPathRole).toString();
    if (!action->isEnabled()) {
        const auto reason = action->statusTip();
        text += QLatin1Char('\n') + (!reason.isEmpty() && reason != action->toolTip()
                                     ? reason : tr("该命令当前不可用。"));
    }
    text += QLatin1Char('\n') + action->toolTip();
    m_description->setText(text);
}

} // namespace app
