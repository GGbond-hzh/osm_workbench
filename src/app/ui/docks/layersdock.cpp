// ============================================================================
// layersdock.cpp —— 图层面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：构造三个可勾选图层项（带颜色方块图标），并在统计数据变化时刷新数量。
// 思路：颜色方块用 10×10 的 QPixmap 现画，颜色取自主题（与概览卡片一致：
//       节点=蓝、路径=绿、关系=黄）；刷新数量时用 m_updating 屏蔽 itemChanged，
//       否则 setText 会被当成用户勾选操作而反复回灌信号。
// 调用：MainWindow 装配并连接 layerVisibilityChanged 到画布。
// ============================================================================

#include "layersdock.h"

#include "appcontroller.h"
#include "ui/formatutils.h"
#include "ui/thememanager.h"

#include <QHeaderView>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {

namespace {

// 现画一枚圆角色块图标，作为图层的视觉标识
QIcon colorChip(const QColor &color)
{
    QPixmap pm(12, 12);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(1, 1, 10, 10), 2.5, 2.5);
    p.end();
    return QIcon(pm);
}

} // namespace

LayersDock::LayersDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("图层"), parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("LayersDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    const Theme &t = ThemeManager::instance().theme();

    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({ tr("要素类型"), tr("要素数") });
    m_tree->setRootIsDecorated(false);
    m_tree->setUniformRowHeights(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setSelectionMode(QAbstractItemView::NoSelection);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
    m_tree->header()->resizeSection(1, 76);
    m_tree->header()->setStretchLastSection(false);

    struct LayerDef {
        QString title;
        QColor color;
        QString tip;
    };
    const LayerDef defs[3] = {
        { tr("节点 Node"), t.blue, tr("点要素：POI、交叉口、几何顶点") },
        { tr("路径 Way"), t.green, tr("线/面要素：道路、边界、建筑轮廓") },
        { tr("关系 Relation"), t.yellow, tr("要素组合：多面、路线、行政边界") },
    };

    for (int i = 0; i < 3; ++i) {
        auto *item = new QTreeWidgetItem(m_tree);
        item->setText(0, defs[i].title);
        item->setIcon(0, colorChip(defs[i].color));
        item->setText(1, QStringLiteral("--"));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(0, defs[i].tip);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(0, Qt::Checked);
        m_items[i] = item;
    }

    setWidget(m_tree);

    connect(m_tree, &QTreeWidget::itemChanged, this, &LayersDock::onItemChanged);
    connect(m_ctrl, &AppController::statsChanged, this, &LayersDock::refreshCounts);
    refreshCounts();
}

void LayersDock::onItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updating || column != 0)
        return;
    for (int i = 0; i < 3; ++i) {
        if (m_items[i] == item) {
            emit layerVisibilityChanged(i, item->checkState(0) == Qt::Checked);
            return;
        }
    }
}

void LayersDock::refreshCounts()
{
    const bool has = m_ctrl->hasStats();
    const qint64 counts[3] = { m_ctrl->nodeCount(), m_ctrl->wayCount(), m_ctrl->relationCount() };

    m_updating = true;
    for (int i = 0; i < 3; ++i)
        m_items[i]->setText(1, has ? formatCount(counts[i]) : QStringLiteral("--"));
    m_updating = false;
}

} // namespace app
