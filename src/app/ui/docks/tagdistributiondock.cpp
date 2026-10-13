// ============================================================================
// tagdistributiondock.cpp —— 标签分布面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：装配 QTableView + TagBarDelegate，维护空态切换与列宽策略。
// 思路：键名列可伸缩、次数列固定宽度，保证条形长度在同一标尺下可比。模型
//       每次 setRows() 都是整体重置，因此用 modelReset 信号统一处理「空/非空」
//       与列宽恢复，不需要逐行通知。
// 调用：MainWindow 装配；数据由 AppController 推送。
// ============================================================================

#include "tagdistributiondock.h"

#include "appcontroller.h"
#include "tagcountmodel.h"
#include "ui/thememanager.h"
#include "ui/widgets/tagbardelegate.h"

#include <QHeaderView>
#include <QLabel>
#include <QStackedWidget>
#include <QTableView>
#include <QVBoxLayout>

namespace app {

namespace {
constexpr int kCountColumnWidth = 96;
} // namespace

TagDistributionDock::TagDistributionDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("标签分布"), parent)
    , m_ctrl(ctrl)
    , m_model(static_cast<TagCountModel *>(ctrl->tagModel()))
{
    setObjectName(QStringLiteral("TagDistributionDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    m_emptyLabel = new QLabel(tr("尚无标签统计\n解析一个文件后，这里会列出出现次数最多的标签键"), this);
    m_emptyLabel->setAlignment(Qt::AlignCenter);
    m_emptyLabel->setWordWrap(true);
    m_emptyLabel->setEnabled(false); // 用禁用态文字色表达「空」，不硬编码颜色

    m_view = new QTableView(this);
    m_view->setModel(m_model);
    m_view->setItemDelegateForColumn(TagCountModel::CountColumn, new TagBarDelegate(m_model, m_view));
    m_view->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setAlternatingRowColors(false);
    m_view->setShowGrid(false);
    m_view->setFrameShape(QFrame::NoFrame);
    m_view->verticalHeader()->setVisible(false);
    m_view->verticalHeader()->setDefaultSectionSize(22);
    m_view->horizontalHeader()->setHighlightSections(false);
    m_view->horizontalHeader()->setSectionResizeMode(TagCountModel::KeyColumn,
                                                    QHeaderView::Stretch);
    m_view->horizontalHeader()->setSectionResizeMode(TagCountModel::CountColumn,
                                                    QHeaderView::Fixed);
    m_view->horizontalHeader()->resizeSection(TagCountModel::CountColumn, kCountColumnWidth);
    m_view->setToolTip(tr("单击任意行可查看完整标签键；次数列的长度代表相对比例"));

    m_stack = new QStackedWidget(this);
    m_stack->addWidget(m_emptyLabel);
    m_stack->addWidget(m_view);
    setWidget(m_stack);

    connect(m_model, &QAbstractItemModel::modelReset, this, &TagDistributionDock::onModelReset);
    // 委托自绘不随全局调色板刷新
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            m_view->viewport(), qOverload<>(&QWidget::repaint));

    onModelReset();
}

void TagDistributionDock::onModelReset()
{
    const bool hasRows = m_model->rowCount() > 0;
    m_stack->setCurrentWidget(hasRows ? static_cast<QWidget *>(m_view)
                                      : static_cast<QWidget *>(m_emptyLabel));
    if (hasRows) {
        // 重置后列宽可能被清掉，重新固定次数列
        m_view->horizontalHeader()->resizeSection(TagCountModel::CountColumn, kCountColumnWidth);
    }
}

} // namespace app
