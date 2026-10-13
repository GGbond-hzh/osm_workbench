// ============================================================================
// propertiesdock.cpp —— 解析信息面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：搭好表单骨架，并在 refresh() 中填充全部字段。
// 思路：数值一律走 app::formatutils.h 的格式化函数，与概览面板保持同一口径；
//       地理范围在 bounds 无效时明确写「源文件未携带」——PBF 解析器不产出
//       bounds，这是正常情况而非错误，界面必须说清楚而不是显示 0,0。
// 调用：MainWindow 装配到右侧停靠区。
// ============================================================================

#include "propertiesdock.h"

#include "appcontroller.h"
#include "ui/formatutils.h"
#include "ui/thememanager.h"

#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QWidget>

namespace app {

namespace {

void tint(QLabel *label, const QColor &color)
{
    QPalette p = label->palette();
    p.setColor(QPalette::WindowText, color);
    p.setColor(QPalette::Text, color);
    label->setPalette(p);
}

} // namespace

PropertiesDock::PropertiesDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("解析信息"), parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("PropertiesDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    auto *content = new QWidget(this);
    m_form = new QFormLayout(content);
    m_form->setContentsMargins(10, 10, 10, 10);
    m_form->setHorizontalSpacing(10);
    m_form->setVerticalSpacing(6);
    m_form->setLabelAlignment(Qt::AlignRight | Qt::AlignTop);
    m_form->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    m_fileName = addRow(tr("文件名"));
    m_filePath = addRow(tr("完整路径"), true);
    m_format = addRow(tr("格式"));
    m_size = addRow(tr("文件大小"));
    m_status = addRow(tr("状态"));
    m_nodes = addRow(tr("节点数"));
    m_ways = addRow(tr("路径数"));
    m_relations = addRow(tr("关系数"));
    m_elapsed = addRow(tr("解析耗时"));
    // 与概览面板同一口径：这是「本次解析净增量」，不是进程峰值工作集
    m_memory = addRow(tr("解析内存"));
    m_bounds = addRow(tr("地理范围"), true);

    content->setMinimumWidth(260);
    setWidget(content);

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        const Theme &t = ThemeManager::instance().theme();
        const QList<QLabel *> values = { m_fileName, m_filePath, m_format, m_size, m_status,
                                         m_nodes, m_ways, m_relations, m_elapsed, m_memory,
                                         m_bounds };
        for (QLabel *l : values)
            tint(l, t.text1);
        tint(m_fileName, t.text0);
    });

    connect(m_ctrl, &AppController::filePathChanged, this, &PropertiesDock::refresh);
    connect(m_ctrl, &AppController::statsChanged, this, &PropertiesDock::refresh);
    connect(m_ctrl, &AppController::boundsChanged, this, &PropertiesDock::refresh);
    connect(m_ctrl, &AppController::busyChanged, this, &PropertiesDock::refresh);

    refresh();
}

QLabel *PropertiesDock::addRow(const QString &label, bool mono)
{
    auto *value = new QLabel(QStringLiteral("--"));
    value->setWordWrap(true);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    if (mono) {
        QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        f.setPointSizeF(qMax(6.0, f.pointSizeF() * 0.95));
        value->setFont(f);
    }
    m_form->addRow(label, value);
    return value;
}

void PropertiesDock::refresh()
{
    const bool hasFile = !m_ctrl->filePath().isEmpty();

    m_fileName->setText(hasFile ? m_ctrl->sourceFileName() : tr("（未选择文件）"));
    m_filePath->setText(hasFile ? m_ctrl->filePath() : QStringLiteral("--"));
    m_format->setText(hasFile ? m_ctrl->sourceFormat() : QStringLiteral("--"));
    m_size->setText(hasFile ? formatBytes(m_ctrl->fileSizeBytes()) : QStringLiteral("--"));

    if (m_ctrl->busy())
        m_status->setText(tr("正在处理… %1%").arg(m_ctrl->progress()));
    else if (m_ctrl->hasStats())
        m_status->setText(tr("已解析"));
    else if (hasFile)
        m_status->setText(tr("已选择，尚未解析"));
    else
        m_status->setText(tr("空闲"));

    const bool has = m_ctrl->hasStats();
    m_nodes->setText(has ? formatCount(m_ctrl->nodeCount()) : QStringLiteral("--"));
    m_ways->setText(has ? formatCount(m_ctrl->wayCount()) : QStringLiteral("--"));
    m_relations->setText(has ? formatCount(m_ctrl->relationCount()) : QStringLiteral("--"));
    m_elapsed->setText(has ? formatElapsed(qint64(m_ctrl->lastElapsedMs()))
                           : QStringLiteral("--"));
    m_memory->setText(has ? formatBytes(m_ctrl->lastPeakMemoryBytes()) : QStringLiteral("--"));

    if (!has) {
        m_bounds->setText(QStringLiteral("--"));
    } else if (!m_ctrl->boundsValid()) {
        // PBF 与部分 OSM XML 不携带 <bounds>，这是数据源特性而非解析失败
        m_bounds->setText(tr("源文件未携带范围信息（PBF 常见），地图画布将显示空态"));
    } else {
        const osm::Bounds &b = m_ctrl->bounds();
        m_bounds->setText(QStringLiteral("%1, %2\n%3, %4")
                              .arg(QString::number(b.minLat, 'f', 6),
                                   QString::number(b.minLon, 'f', 6),
                                   QString::number(b.maxLat, 'f', 6),
                                   QString::number(b.maxLon, 'f', 6)));
    }
}

} // namespace app
