// ============================================================================
// roadmapdock.cpp —— 功能路线图面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：构建「作业 → 功能」两级树，支持「只看未实现」过滤与双击查看规划。
// 思路：顶层节点按 FeatureCatalog::jobs() 的固定顺序建立，只保留真的有功能的
//       分组；子节点把功能 id 存进 Qt::UserRole，双击时用它反查 FeatureSpec，
//       避免在界面上复制一份数据。
// 调用：MainWindow 装配；「帮助 → 功能路线图」显示本面板。
// ============================================================================

#include "roadmapdock.h"

#include "ui/featurecatalog.h"
#include "ui/plannedfeaturedialog.h"
#include "ui/thememanager.h"

#include <QCheckBox>
#include <QHeaderView>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {

namespace {
constexpr int kIdRole = Qt::UserRole + 1;
constexpr int kPlannedRole = Qt::UserRole + 2;
} // namespace

RoadmapDock::RoadmapDock(QWidget *parent)
    : QDockWidget(tr("功能路线图"), parent)
{
    setObjectName(QStringLiteral("RoadmapDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    auto *content = new QWidget(this);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    m_onlyPlanned = new QCheckBox(tr("只看未实现的功能"), content);
    layout->addWidget(m_onlyPlanned);

    m_tree = new QTreeWidget(content);
    m_tree->setColumnCount(3);
    m_tree->setHeaderLabels({ tr("功能"), tr("状态"), tr("依赖模块") });
    m_tree->setUniformRowHeights(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setAlternatingRowColors(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_tree->header()->setSectionResizeMode(2, QHeaderView::Interactive);
    m_tree->header()->resizeSection(1, 62);
    m_tree->header()->resizeSection(2, 140);
    layout->addWidget(m_tree, 1);
    setWidget(content);

    connect(m_onlyPlanned, &QCheckBox::toggled, this, &RoadmapDock::rebuild);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, &RoadmapDock::onItemActivated);
    // 树的文字颜色是逐项设定的，主题变化后必须整棵重建才能换色
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, &RoadmapDock::rebuild);

    loadTree();
}

void RoadmapDock::rebuild()
{
    m_tree->clear();
    loadTree();
}

void RoadmapDock::loadTree()
{
    const bool onlyPlanned = m_onlyPlanned && m_onlyPlanned->isChecked();

    for (FeatureJob job : FeatureCatalog::jobs()) {
        const QVector<const FeatureSpec *> specs = FeatureCatalog::byJob(job);
        if (specs.isEmpty())
            continue;

        // 先收集要显示的条目，若过滤后为空则不建这一组
        QVector<const FeatureSpec *> visible;
        for (const FeatureSpec *s : specs) {
            if (onlyPlanned && s->status != FeatureStatus::Planned)
                continue;
            visible.append(s);
        }
        if (visible.isEmpty())
            continue;

        int plannedCount = 0;
        for (const FeatureSpec *s : visible) {
            if (s->status == FeatureStatus::Planned)
                ++plannedCount;
        }

        auto *group = new QTreeWidgetItem(m_tree);
        group->setText(0, FeatureCatalog::jobTitle(job));
        group->setText(1, tr("%1 / %2").arg(plannedCount).arg(visible.size()));
        group->setFirstColumnSpanned(false);
        group->setToolTip(0, tr("共 %1 项，其中 %2 项尚未实现")
                                 .arg(visible.size())
                                 .arg(plannedCount));
        QFont groupFont = group->font(0);
        groupFont.setBold(true);
        group->setFont(0, groupFont);
        group->setExpanded(true);

        for (const FeatureSpec *s : visible) {
            auto *item = new QTreeWidgetItem(group);
            item->setText(0, s->title);
            item->setText(1, FeatureCatalog::statusText(s->status));
            item->setText(2, s->dependencies.isEmpty()
                                 ? QStringLiteral("--")
                                 : s->dependencies.join(QStringLiteral(", ")));
            item->setData(0, kIdRole, s->id);
            item->setData(0, kPlannedRole, s->status == FeatureStatus::Planned);
            if (!s->summary.isEmpty())
                item->setToolTip(0, s->summary);
            applyItemStyle(item, s->status == FeatureStatus::Planned);
        }
    }

    m_tree->expandAll();
}

void RoadmapDock::applyItemStyle(QTreeWidgetItem *item, bool planned)
{
    const Theme &t = ThemeManager::instance().theme();
    // 规划中：状态列用强调色；已实现：状态列用绿色
    item->setForeground(1, planned ? t.accent : t.green);
    // 规划项的名称弱化一档，与菜单里的观感保持一致
    item->setForeground(0, planned ? t.text1 : t.text0);
    item->setForeground(2, t.text3);
}

void RoadmapDock::onItemActivated(QTreeWidgetItem *item, int column)
{
    Q_UNUSED(column);
    if (!item)
        return;
    const QString id = item->data(0, kIdRole).toString();
    if (id.isEmpty())
        return; // 组节点
    const FeatureSpec *spec = FeatureCatalog::find(id);
    if (!spec)
        return;
    PlannedFeatureDialog dialog(*spec, this);
    dialog.exec();
}

} // namespace app
