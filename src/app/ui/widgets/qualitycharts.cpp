// ============================================================================
// qualitycharts.cpp —— 仪表盘图表绘制
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
// ============================================================================

#include "qualitycharts.h"

#include "ui/thememanager.h"

#include <QFontMetrics>
#include <QPainter>
#include <QPolygonF>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace app {

namespace {

void paintPanel(QPainter &painter, const QRectF &rect, const Theme &theme)
{
    painter.setPen(QPen(theme.line, 1.0));
    painter.setBrush(theme.bg2);
    painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
}

QFont scaledFont(const QFont &base, double factor, bool bold = false)
{
    QFont font = base;
    font.setPointSizeF(std::max(6.0, base.pointSizeF() * factor));
    font.setBold(bold);
    return font;
}

} // namespace

QualityScoreRing::QualityScoreRing(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(176, 176);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, qOverload<>(&QWidget::update));
}

void QualityScoreRing::setPlaceholder(const QString &message)
{
    m_message = message;
    m_report = {};
    setAccessibleName(message);
    update();
}

void QualityScoreRing::setReport(const osm::qa::QualityReport &report)
{
    m_report = report;
    m_message.clear();
    setAccessibleName(tr("质量评分 %1").arg(report.ok() ? QString::number(report.total, 'f', 1) : tr("无法评估")));
    update();
}

QSize QualityScoreRing::sizeHint() const
{
    return {260, 190};
}

QSize QualityScoreRing::minimumSizeHint() const
{
    return {176, 176};
}

void QualityScoreRing::paintEvent(QPaintEvent *)
{
    const Theme &theme = ThemeManager::instance().theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = QRectF(rect()).adjusted(1, 1, -1, -1);
    paintPanel(painter, panel, theme);

    const double side = std::min(panel.height() - 65.0, panel.width() - 42.0);
    const QRectF ring(panel.center().x() - side / 2, panel.top() + 15, side, side);
    const QRectF arc = ring.adjusted(7, 7, -7, -7);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(theme.bg4, 9, Qt::SolidLine, Qt::RoundCap));
    painter.drawEllipse(arc);
    if (m_report.ok()) {
        painter.setPen(QPen(theme.accent, 9, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(arc, 90 * 16, -qRound(m_report.total * 3.6 * 16));
    }
    painter.setFont(scaledFont(font(), 1.8, true));
    painter.setPen(theme.text0);
    painter.drawText(ring.adjusted(0, -8, 0, -8), Qt::AlignCenter,
                     m_report.ok() ? QString::number(m_report.total, 'f', 1) : QStringLiteral("—"));
    painter.setFont(scaledFont(font(), .72));
    painter.setPen(theme.text2);
    painter.drawText(ring.adjusted(0, side * .59, 0, 0), Qt::AlignHCenter | Qt::AlignTop, tr("参考总分 / 100"));
    const QRectF caption(panel.left() + 8, ring.bottom() + 7, panel.width() - 16, 39);
    painter.setFont(scaledFont(font(), .74));
    painter.drawText(caption, Qt::AlignCenter | Qt::TextWordWrap,
        m_report.ok() ? tr("%1/4 维可评估%2").arg(m_report.availableDimensions)
            .arg(m_report.provisional() ? tr(" · 部分数据") : QString())
        : (m_message.isEmpty() ? tr("运行检查后生成评分") : m_message));
}
QualityRadarChart::QualityRadarChart(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(220, 210);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, qOverload<>(&QWidget::update));
}

void QualityRadarChart::setPlaceholder(const QString &message)
{
    m_message = message;
    m_report = {};
    setAccessibleName(message);
    update();
}

void QualityRadarChart::setReport(const osm::qa::QualityReport &report)
{
    m_report = report;
    m_message.clear();
    setAccessibleName(tr("质量评分 %1").arg(report.ok() ? QString::number(report.total, 'f', 1) : tr("无法评估")));
    update();
}

QSize QualityRadarChart::sizeHint() const
{
    return {300, 230};
}

QSize QualityRadarChart::minimumSizeHint() const
{
    return {220, 210};
}

void QualityRadarChart::paintEvent(QPaintEvent *)
{
    const Theme &theme = ThemeManager::instance().theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = QRectF(rect()).adjusted(1, 1, -1, -1);
    paintPanel(painter, panel, theme);

    painter.setFont(scaledFont(font(), 0.82, true));
    painter.setPen(theme.text1);
    painter.drawText(panel.adjusted(12, 8, -12, 0), Qt::AlignLeft | Qt::AlignTop,
                     tr("四维质量评分图表"));

    const QPointF center(panel.center().x(), panel.center().y() + 10.0);
    const double radius = std::max(25.0, std::min(panel.width() * 0.28, panel.height() * 0.29));
    constexpr double angles[] = { -90.0, 0.0, 90.0, 180.0 };
    constexpr double pi = 3.14159265358979323846;
    const auto pointAt = [center, radius](double angle, double ratio) {
        const double rad = angle * pi / 180.0;
        return QPointF(center.x() + std::cos(rad) * radius * ratio,
                       center.y() + std::sin(rad) * radius * ratio);
    };

    painter.setBrush(Qt::NoBrush);
    for (int level = 1; level <= 4; ++level) {
        QPolygonF ring;
        for (double angle : angles)
            ring << pointAt(angle, level / 4.0);
        painter.setPen(QPen(level == 4 ? theme.line : theme.lineSoft, 1.0));
        painter.drawPolygon(ring);
    }
    for (double angle : angles) {
        painter.setPen(QPen(theme.lineSoft, 1.0));
        painter.drawLine(center, pointAt(angle, 1.0));
    }

    if (m_report.ok()) {
        QPolygonF values;
        bool complete = true;
        for (int i = 0; i < 4; ++i) {
            const auto &dimension = m_report.dimensions[i];
            if (!dimension.available) complete = false;
            values << pointAt(angles[i], dimension.available ? dimension.score / 100.0 : 0);
        }
        if (complete) {
            QColor fill = theme.accent; fill.setAlpha(55);
            painter.setBrush(fill);
            painter.setPen(QPen(theme.accent, 2));
            painter.drawPolygon(values);
        }
        // Missing axes are not zero scores: draw only observed points/segments.
        painter.setBrush(theme.accent);
        painter.setPen(QPen(theme.accent, 2));
        for (int i = 0; i < 4; ++i) if (m_report.dimensions[i].available) {
            painter.drawEllipse(values[i], 3, 3);
            const int next = (i + 1) % 4;
            if (!complete && m_report.dimensions[next].available) painter.drawLine(values[i], values[next]);
        }
    } else {
        painter.setFont(scaledFont(font(), .70));
        painter.setPen(theme.text3);
        painter.drawText(QRectF(center.x() - 65, center.y() - 16, 130, 32),
                         Qt::AlignCenter | Qt::TextWordWrap,
                         m_message.isEmpty() ? tr("等待评分") : m_message);
    }

    const QString labels[] = { tr("完整性"), tr("准确性"), tr("一致性"), tr("时效性") };
    painter.setFont(scaledFont(font(), 0.68));
    painter.setPen(theme.text3);
    const QRectF labelRects[] = {
        QRectF(center.x() - 55, panel.top() + 30, 110, 30),
        QRectF(center.x() + radius + 4, center.y() - 18,
               panel.right() - center.x() - radius - 8, 36),
        QRectF(center.x() - 55, center.y() + radius + 4, 110, 30),
        QRectF(panel.left() + 4, center.y() - 18,
               center.x() - radius - panel.left() - 8, 36)
    };
    const Qt::Alignment alignments[] = {
        Qt::AlignHCenter | Qt::AlignTop, Qt::AlignLeft | Qt::AlignVCenter,
        Qt::AlignHCenter | Qt::AlignBottom, Qt::AlignRight | Qt::AlignVCenter
    };
    for (int i = 0; i < 4; ++i)
        painter.drawText(labelRects[i], alignments[i], labels[i] + (m_report.ok()
            ? QStringLiteral("\n") + (m_report.dimensions[i].available ? QString::number(m_report.dimensions[i].score, 'f', 1) : tr("N/A")) : QString()));
}
IssueDistributionChart::IssueDistributionChart(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(218);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, qOverload<>(&QWidget::update));
}

void IssueDistributionChart::setIssues(const IssueSnapshot &issues)
{
    m_issues = issues;
    update();
}

QSize IssueDistributionChart::sizeHint() const
{
    return {420, 230};
}

QSize IssueDistributionChart::minimumSizeHint() const
{
    return {300, 218};
}

void IssueDistributionChart::paintEvent(QPaintEvent *)
{
    const Theme &theme = ThemeManager::instance().theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = QRectF(rect()).adjusted(1, 1, -1, -1);
    paintPanel(painter, panel, theme);

    painter.setFont(scaledFont(font(), 0.83, true));
    painter.setPen(theme.text1);
    painter.drawText(panel.adjusted(12, 8, -12, 0), Qt::AlignLeft | Qt::AlignTop,
                     tr("问题数量分布"));

    if (!m_issues.valid) {
        painter.setFont(scaledFont(font(), 0.88));
        painter.setPen(theme.text3);
        painter.drawText(panel, Qt::AlignCenter, tr("运行检查后显示问题分布"));
        return;
    }

    const QString labels[] = { tr("确认断链"), tr("待确认悬挂"), tr("孤立节点"),
                               tr("重复节点组"), tr("道路缺名"), tr("单行待核实") };
    const qint64 values[] = { m_issues.confirmedDangling, m_issues.unconfirmedDangling,
                              m_issues.isolatedNodes, m_issues.duplicateGroups,
                              m_issues.missingRoadNames, m_issues.onewayIssues };
    const QColor colors[] = { theme.red, theme.yellow, theme.blue, theme.accent,
                              theme.purple, theme.yellow };
    qint64 maximum = 1;
    for (qint64 value : values)
        maximum = std::max(maximum, value);

    const double left = panel.left() + 100.0;
    const double right = panel.right() - 48.0;
    const double top = panel.top() + 36.0;
    const double rowHeight = (panel.height() - 48.0) / 6.0;
    const double trackWidth = std::max(24.0, right - left);

    painter.setFont(scaledFont(font(), 0.72));
    for (int i = 0; i < 6; ++i) {
        const double y = top + rowHeight * i + rowHeight / 2.0;
        painter.setPen(theme.text2);
        painter.drawText(QRectF(panel.left() + 10, y - rowHeight / 2.0, 86, rowHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, labels[i]);

        const QRectF track(left, y - 3.5, trackWidth, 7.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.bg4);
        painter.drawRoundedRect(track, 3.5, 3.5);
        const double width = trackWidth * double(values[i]) / double(maximum);
        if (width > 0.5) {
            painter.setBrush(colors[i]);
            painter.drawRoundedRect(QRectF(left, y - 3.5, width, 7.0), 3.5, 3.5);
        }
        painter.setPen(values[i] > 0 ? theme.text0 : theme.text3);
        painter.drawText(QRectF(right + 6, y - rowHeight / 2.0, 38, rowHeight),
                         Qt::AlignRight | Qt::AlignVCenter, QString::number(values[i]));
    }
}

BeforeAfterChart::BeforeAfterChart(QWidget *parent)
    : QWidget(parent)
{
    setMinimumHeight(270);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, qOverload<>(&QWidget::update));
}

void BeforeAfterChart::setCounts(const IssueSnapshot &before, const IssueSnapshot &after,
                                 bool hasBefore, bool hasAfter)
{
    m_before = before;
    m_after = after;
    m_hasBefore = hasBefore;
    m_hasAfter = hasAfter;
    update();
}

QSize BeforeAfterChart::sizeHint() const
{
    return {420, 300};
}

QSize BeforeAfterChart::minimumSizeHint() const
{
    return {300, 270};
}

void BeforeAfterChart::paintEvent(QPaintEvent *)
{
    const Theme &theme = ThemeManager::instance().theme();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = QRectF(rect()).adjusted(1, 1, -1, -1);
    paintPanel(painter, panel, theme);

    painter.setFont(scaledFont(font(), 0.83, true));
    painter.setPen(theme.text1);
    painter.drawText(panel.adjusted(12, 8, -12, 0), Qt::AlignLeft | Qt::AlignTop,
                     tr("修复前后问题数量对比"));

    if (!m_hasBefore) {
        painter.setFont(scaledFont(font(), 0.88));
        painter.setPen(theme.text3);
        painter.drawText(panel.adjusted(20, 36, -20, -20),
                         Qt::AlignCenter | Qt::TextWordWrap,
                         tr("首次完整检查会建立原始问题计数基线。\n修复并重新检查后，这里显示数量变化。"));
        return;
    }

    painter.setFont(scaledFont(font(), 0.70));
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme.blue);
    painter.drawRoundedRect(QRectF(panel.left() + 14, panel.top() + 29, 13, 5), 2.5, 2.5);
    painter.setPen(theme.text2);
    painter.drawText(QRectF(panel.left() + 32, panel.top() + 23, 66, 18),
                     Qt::AlignLeft | Qt::AlignVCenter, tr("修复前"));
    painter.setPen(Qt::NoPen);
    painter.setBrush(theme.accent);
    painter.drawRoundedRect(QRectF(panel.left() + 99, panel.top() + 29, 13, 5), 2.5, 2.5);
    painter.setPen(theme.text2);
    painter.drawText(QRectF(panel.left() + 117, panel.top() + 23, 66, 18),
                     Qt::AlignLeft | Qt::AlignVCenter, tr("当前"));

    const QString labels[] = { tr("问题总数"), tr("确认断链"), tr("待确认悬挂"),
                               tr("孤立节点"), tr("重复节点组"), tr("道路缺名"),
                               tr("单行待核实") };
    const qint64 beforeValues[] = {
        m_before.totalIssues(), m_before.confirmedDangling, m_before.unconfirmedDangling,
        m_before.isolatedNodes, m_before.duplicateGroups, m_before.missingRoadNames,
        m_before.onewayIssues
    };
    const qint64 afterValues[] = {
        m_after.totalIssues(), m_after.confirmedDangling, m_after.unconfirmedDangling,
        m_after.isolatedNodes, m_after.duplicateGroups, m_after.missingRoadNames,
        m_after.onewayIssues
    };

    const double left = panel.left() + 92.0;
    const double valueWidth = 76.0;
    const double trackWidth = std::max(30.0, panel.right() - left - valueWidth - 8.0);
    const double top = panel.top() + 52.0;
    const double rowHeight = (panel.height() - 62.0) / 7.0;
    painter.setFont(scaledFont(font(), 0.68));

    for (int i = 0; i < 7; ++i) {
        const double y = top + rowHeight * i + rowHeight / 2.0;
        painter.setPen(theme.text2);
        painter.drawText(QRectF(panel.left() + 9, y - rowHeight / 2.0, 78, rowHeight),
                         Qt::AlignLeft | Qt::AlignVCenter, labels[i]);

        const qint64 scale = std::max<qint64>(1, std::max(beforeValues[i], afterValues[i]));
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme.bg4);
        painter.drawRoundedRect(QRectF(left, y - 8, trackWidth, 5.0), 2.5, 2.5);
        painter.drawRoundedRect(QRectF(left, y + 3, trackWidth, 5.0), 2.5, 2.5);
        painter.setBrush(theme.blue);
        painter.drawRoundedRect(QRectF(left, y - 8, trackWidth * beforeValues[i] / scale, 5.0),
                                2.5, 2.5);
        painter.setBrush(theme.accent);
        painter.drawRoundedRect(QRectF(left, y + 3, trackWidth * afterValues[i] / scale, 5.0),
                                2.5, 2.5);

        painter.setPen(theme.text1);
        painter.drawText(QRectF(left + trackWidth + 4, y - rowHeight / 2.0, valueWidth, rowHeight),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QStringLiteral("%1 → %2").arg(beforeValues[i]).arg(afterValues[i]));
    }
}

} // namespace app
