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

    const double side = std::min(panel.height() - 24.0, panel.width() * 0.52);
    const QRectF ring(panel.left() + 16.0, panel.center().y() - side / 2.0, side, side);
    const QRectF arc = ring.adjusted(9, 9, -9, -9);

    painter.setBrush(Qt::NoBrush);
    QPen dashed(theme.bg4, 9, Qt::DashLine, Qt::RoundCap);
    dashed.setDashPattern({2.0, 2.0});
    painter.setPen(dashed);
    painter.drawArc(arc, 0, 360 * 16);

    painter.setFont(scaledFont(font(), 1.55, true));
    painter.setPen(theme.text3);
    painter.drawText(ring.adjusted(0, -8, 0, -8), Qt::AlignCenter, QStringLiteral("—"));

    painter.setFont(scaledFont(font(), 0.76));
    painter.setPen(theme.text2);
    painter.drawText(ring.adjusted(0, ring.height() * 0.52, 0, 0),
                     Qt::AlignHCenter | Qt::AlignTop, tr("质量评分图表"));

    const QRectF textArea(ring.right() + 12.0, panel.top() + 22.0,
                          panel.right() - ring.right() - 24.0,
                          panel.height() - 44.0);
    painter.setFont(scaledFont(font(), 0.96, true));
    painter.setPen(theme.text2);
    painter.drawText(textArea, Qt::AlignLeft | Qt::AlignTop, tr("质量评价待接入"));
    painter.setFont(scaledFont(font(), 0.76));
    painter.setPen(theme.text3);
    painter.drawText(textArea.adjusted(0, 34, 0, 0),
                     Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                     m_message.isEmpty()
                         ? tr("当前仅展示检测问题与修复变化，不计算质量分。")
                         : m_message);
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

    painter.setFont(scaledFont(font(), 0.70));
    painter.setPen(theme.text3);
    painter.drawText(QRectF(center.x() - 70, center.y() - 16, 140, 32),
                     Qt::AlignCenter | Qt::TextWordWrap,
                     m_message.isEmpty() ? tr("质量评价待接入") : m_message);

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
        painter.drawText(labelRects[i], alignments[i], labels[i]);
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
