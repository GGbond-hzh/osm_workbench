// ============================================================================
// overviewdock.cpp —— 概览统计面板实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：装配数据源信息组、2×2 统计卡片网格与解析结果文本，并在
//       statsChanged/filePathChanged 时刷新。
// 思路：卡片用 2×2 而非一行四个——停靠面板宽度有限，横排会把数字挤成省略号。
//       各卡片的「注释行」承担次要信息：三个计数卡片显示占比，耗时卡片显示
//       本次解析的内存净增量。
// 调用：MainWindow 装配；refresh() 由控制器信号触发。
// ============================================================================

#include "overviewdock.h"

#include "appcontroller.h"
#include "ui/formatutils.h"
#include "ui/thememanager.h"
#include "ui/widgets/statcardwidget.h"
#include "ui/widgets/collapsiblesection.h"

#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

namespace app {

namespace {

// 把标签染成主题色（走调色板，主题切换时由 applyTheme 重新设置）
void tint(QLabel *label, const QColor &color)
{
    QPalette p = label->palette();
    p.setColor(QPalette::WindowText, color);
    p.setColor(QPalette::Text, color);
    label->setPalette(p);
}

QLabel *valueLabel(const QString &text = QString())
{
    auto *label = new QLabel(text);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}

} // namespace

OverviewDock::OverviewDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("概览"), parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("OverviewDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);

    auto *content = new QWidget(this);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(8);

    // ---- 数据源信息 ----
    auto *sourceGroup = new QGroupBox(tr("数据源"), content);
    auto *sourceForm = new QFormLayout(sourceGroup);
    sourceForm->setContentsMargins(10, 8, 10, 8);
    sourceForm->setHorizontalSpacing(10);
    sourceForm->setVerticalSpacing(5);
    sourceForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_fileName = valueLabel();
    m_fileFormat = valueLabel();
    m_fileSize = valueLabel();
    sourceForm->addRow(tr("文件名"), m_fileName);
    sourceForm->addRow(tr("格式"), m_fileFormat);
    sourceForm->addRow(tr("大小"), m_fileSize);
    layout->addWidget(sourceGroup);

    // ---- 统计卡片（2×2）----
    const Theme &t = ThemeManager::instance().theme();
    m_nodes = new StatCardWidget(tr("节点 Node"), content);
    m_ways = new StatCardWidget(tr("路径 Way"), content);
    m_relations = new StatCardWidget(tr("关系 Relation"), content);
    m_elapsed = new StatCardWidget(tr("解析耗时"), content);
    m_nodes->setValue(QStringLiteral("--"), t.blue);
    m_ways->setValue(QStringLiteral("--"), t.green);
    m_relations->setValue(QStringLiteral("--"), t.yellow);
    m_elapsed->setValue(QStringLiteral("--"), t.accent);

    auto *cards = new QGridLayout;
    cards->setContentsMargins(0, 0, 0, 0);
    cards->setHorizontalSpacing(8);
    cards->setVerticalSpacing(8);
    cards->addWidget(m_nodes, 0, 0);
    cards->addWidget(m_ways, 0, 1);
    cards->addWidget(m_relations, 1, 0);
    cards->addWidget(m_elapsed, 1, 1);
    layout->addLayout(cards);

    // ---- 解析结果（与 CLI --stats 同口径的文本）----
    auto *resultGroup = new QGroupBox(tr("解析结果"), content);
    auto *resultLayout = new QVBoxLayout(resultGroup);
    resultLayout->setContentsMargins(10, 8, 10, 8);
    m_resultText = valueLabel(tr("尚未解析数据"));
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_resultText->setFont(mono);
    resultLayout->addWidget(m_resultText);
    layout->addWidget(collapsibleSection(tr("解析详情"), QStringLiteral("OverviewDetails"), resultGroup, content));

    layout->addStretch(1);
    content->setMinimumWidth(220);
    // The compact inspector can be resized independently of the map.
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    setWidget(scroll);

    // 主题变化时重新给标签上色（自绘卡片由 StatCardWidget 自己处理）
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        const Theme &th = ThemeManager::instance().theme();
        tint(m_fileName, th.text0);
        tint(m_fileFormat, th.text1);
        tint(m_fileSize, th.text1);
        tint(m_resultText, th.text1);
    });

    connect(m_ctrl, &AppController::statsChanged, this, &OverviewDock::refresh);
    connect(m_ctrl, &AppController::filePathChanged, this, &OverviewDock::refresh);

    refresh();
}

void OverviewDock::refresh()
{
    const Theme &th = ThemeManager::instance().theme();

    // 数据源
    const QString name = m_ctrl->sourceFileName();
    m_fileName->setText(name.isEmpty() ? tr("（未选择文件）") : name);
    m_fileName->setToolTip(m_ctrl->filePath());
    m_fileFormat->setText(name.isEmpty() ? QStringLiteral("--") : m_ctrl->sourceFormat());
    m_fileSize->setText(name.isEmpty() ? QStringLiteral("--")
                                       : formatBytes(m_ctrl->fileSizeBytes()));

    // 统计卡片
    if (!m_ctrl->hasStats()) {
        m_nodes->setPlaceholder(QStringLiteral("--"));
        m_ways->setPlaceholder(QStringLiteral("--"));
        m_relations->setPlaceholder(QStringLiteral("--"));
        m_elapsed->setPlaceholder(QStringLiteral("--"));
        m_nodes->setNote(QString());
        m_ways->setNote(QString());
        m_relations->setNote(QString());
        m_elapsed->setNote(QString());
    } else {
        const qint64 n = m_ctrl->nodeCount();
        const qint64 w = m_ctrl->wayCount();
        const qint64 r = m_ctrl->relationCount();
        const qint64 total = n + w + r;

        auto share = [total](qint64 part) {
            if (total <= 0)
                return QString();
            return tr("占全部要素 %1%").arg(QString::number(100.0 * double(part) / double(total), 'f', 1));
        };

        m_nodes->setValue(formatCount(n), th.blue);
        m_ways->setValue(formatCount(w), th.green);
        m_relations->setValue(formatCount(r), th.yellow);
        m_nodes->setNote(share(n));
        m_ways->setNote(share(w));
        m_relations->setNote(share(r));

        const qint64 ms = qint64(m_ctrl->lastElapsedMs());
        m_elapsed->setValue(formatElapsed(ms), th.accent);
        // 这个值是 parseworker 算出的「本次解析净增量」（峰值工作集 − 解析前基线），
        // 不是进程整体的峰值工作集，所以不能写成「峰值内存」。CLI --stats 报的是
        // 后者（ProcessMemoryCounters::PeakWorkingSetSize，含 Qt/GUI 启动开销数 MB），
        // 两者本就不同量级，对照数据时不要误以为是同一个口径。
        m_elapsed->setNote(tr("解析内存 %1").arg(formatBytes(m_ctrl->lastPeakMemoryBytes())));
    }

    m_resultText->setText(m_ctrl->statsText());
}

} // namespace app
