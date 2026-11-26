// ============================================================================
// coordinatedock.cpp —— 坐标转换面板实现（整层重投影）
//
// 面板只做三件事：说明当前工作流、发「重投影图层…」请求、显示后台任务的
// 进度与结果。数值换算全部在 core::CoordinateTransform 与 ReprojectWorker。
// ============================================================================

#include "coordinatedock.h"

#include <QGroupBox>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

namespace app {

CoordinateDock::CoordinateDock(QWidget *parent)
    : QDockWidget(tr("坐标转换"), parent)
{
    setObjectName(QStringLiteral("CoordinateDock"));
    setMinimumWidth(380);
    setWidget(buildReprojectSection(this));
}

QWidget *CoordinateDock::buildReprojectSection(QWidget *parent)
{
    auto *box = new QGroupBox(tr("重投影图层（整层）"), parent);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(6);

    auto *hint = new QLabel(
        tr("选输入图层与目标坐标系（WGS84 / GCJ02 / BD09 / EPSG:3857），确认后"
           "生成一张完整的只读内存图层并显示在地图上；需要保存时在左侧图层列表"
           "选中它，点工具栏「导出」写 CSV / OSMX / JSON。\n"
           "源文件与工作区数据都不会被改写。"),
        box);
    hint->setWordWrap(true);
    hint->setTextFormat(Qt::PlainText);
    layout->addWidget(hint);

    m_reprojectButton = new QPushButton(tr("重投影图层…"), box);
    m_reprojectButton->setObjectName(QStringLiteral("ReprojectLayerButton"));
    m_reprojectButton->setToolTip(tr("对应 QGIS 的「重投影图层」：先得到新图层，不直接写文件"));
    layout->addWidget(m_reprojectButton);

    m_reprojectProgress = new QProgressBar(box);
    m_reprojectProgress->setObjectName(QStringLiteral("ReprojectProgress"));
    m_reprojectProgress->setRange(0, 100);
    m_reprojectProgress->setTextVisible(true);
    m_reprojectProgress->hide();
    layout->addWidget(m_reprojectProgress);

    m_reprojectStatus = new QLabel(tr("尚未重投影。"), box);
    m_reprojectStatus->setObjectName(QStringLiteral("ReprojectStatus"));
    m_reprojectStatus->setWordWrap(true);
    m_reprojectStatus->setTextFormat(Qt::PlainText);
    layout->addWidget(m_reprojectStatus);

    connect(m_reprojectButton, &QPushButton::clicked, this, &CoordinateDock::reprojectRequested);
    return box;
}

void CoordinateDock::setReprojectBusy(bool busy)
{
    if (m_reprojectButton)
        m_reprojectButton->setEnabled(!busy);
    if (busy) {
        m_reprojectProgress->setValue(0);
        m_reprojectProgress->show();
        m_reprojectStatus->setText(tr("正在重投影…"));
    } else {
        m_reprojectProgress->hide();
    }
}

void CoordinateDock::setReprojectProgress(int percent)
{
    m_reprojectProgress->setValue(percent);
    m_reprojectStatus->setText(tr("正在重投影… %1%").arg(percent));
}

void CoordinateDock::setReprojectFinished(const QString &name, qint64 nodes, qint64 ways,
                                         double elapsedMs, qint64 peakMemoryBytes)
{
    const QString seconds = elapsedMs >= 60000.0
                                ? tr("%1 分钟").arg(elapsedMs / 60000.0, 0, 'f', 1)
                                : tr("%1 秒").arg(elapsedMs / 1000.0, 0, 'f', 1);
    // 与解析/清洗/拓扑的「峰值内存」同一口径：进程历史峰值工作集，含 GUI 自身开销
    const QString memory = peakMemoryBytes >= 0
                               ? tr("，峰值内存 %1 MB")
                                     .arg(QString::number(peakMemoryBytes / 1048576.0, 'f', 0))
                               : QString();
    m_reprojectStatus->setText(
        tr("已生成内存图层：%1（节点 %2 / 路径 %3，用时 %4%5）。\n"
           "在左侧图层列表选中它，点「导出」即可写盘。")
            .arg(name)
            .arg(nodes)
            .arg(ways)
            .arg(seconds, memory));
    m_reprojectProgress->hide();
    m_reprojectButton->setEnabled(true);
}

void CoordinateDock::setReprojectFailed(const QString &message)
{
    m_reprojectStatus->setText(message);
    m_reprojectProgress->hide();
    m_reprojectButton->setEnabled(true);
}

} // namespace app
