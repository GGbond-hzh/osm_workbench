// ============================================================================
// tst_qualitydashboard.cpp —— 仪表盘图表离屏渲染测试
// 所属：tests（Qt Test，-platform offscreen）
//
// 作用：验证评分图表占位、问题分布和修复前后问题数量对比在停靠面板宽度下
//       可以完成渲染，并检查修复前后计数确实产生不同的绘图结果。
// ============================================================================

#include "issuecounts.h"
#include "ui/thememanager.h"
#include "ui/widgets/qualitycharts.h"

#include <QHBoxLayout>
#include <QImage>
#include <QPainter>
#include <QVBoxLayout>
#include <QWidget>
#include <QtTest>

namespace {

app::IssueSnapshot makeIssues(qint64 confirmed, qint64 isolated, qint64 duplicates,
                              qint64 missingNames, qint64 oneway)
{
    app::IssueSnapshot issues;
    issues.valid = true;
    issues.topologyAvailable = true;
    issues.attributesAvailable = true;
    issues.confirmedDangling = confirmed;
    issues.unconfirmedDangling = 3;
    issues.isolatedNodes = isolated;
    issues.duplicateGroups = duplicates;
    issues.duplicateNodes = duplicates * 2;
    issues.missingRoadNames = missingNames;
    issues.roadClassSuggestions = 4;
    issues.onewayIssues = oneway;
    return issues;
}

QImage renderWidget(QWidget *widget, const QSize &size)
{
    widget->resize(size);
    widget->show();
    QCoreApplication::processEvents();
    QImage image(widget->size() * widget->devicePixelRatioF(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    widget->render(&painter);
    painter.end();
    return image;
}

int opaquePixels(const QImage &image)
{
    int count = 0;
    for (int y = 0; y < image.height(); y += 3)
        for (int x = 0; x < image.width(); x += 3)
            if (qAlpha(image.pixel(x, y)) > 0)
                ++count;
    return count;
}

} // namespace

class TstQualityDashboard : public QObject
{
    Q_OBJECT

private slots:
    void chartsRenderAtDockWidth();
    void themeSwitchRedraws();
    void scoresAndMissingAxisRender();
};

void TstQualityDashboard::chartsRenderAtDockWidth()
{
    app::ThemeManager::instance().setMode(app::ThemeMode::Dark);
    const auto before = makeIssues(12, 9, 4, 18, 7);
    const auto after = makeIssues(2, 1, 1, 14, 6);

    auto *host = new QWidget;
    host->setStyleSheet(QStringLiteral("background: #1e1e1e;"));
    auto *layout = new QVBoxLayout(host);
    auto *row = new QHBoxLayout;
    auto *ring = new app::QualityScoreRing(host);
    auto *radar = new app::QualityRadarChart(host);
    ring->setPlaceholder();
    radar->setPlaceholder();
    row->addWidget(ring);
    row->addWidget(radar);
    layout->addLayout(row);
    auto *issues = new app::IssueDistributionChart(host);
    issues->setIssues(after);
    layout->addWidget(issues);
    auto *comparison = new app::BeforeAfterChart(host);
    comparison->setCounts(before, after, true, true);
    layout->addWidget(comparison);

    const QImage image = renderWidget(host, QSize(430, 760));
    QVERIFY(!image.isNull());
    QVERIFY(opaquePixels(image) > 10000);

    const QString screenshotPath = qEnvironmentVariable("OSM_DASHBOARD_SCREENSHOT");
    if (!screenshotPath.isEmpty())
        QVERIFY(image.save(screenshotPath));

    const QImage changed = renderWidget(host, QSize(520, 760));
    QCOMPARE(changed.size().width(), 520);
    QVERIFY(image != changed);

    host->deleteLater();
}

void TstQualityDashboard::themeSwitchRedraws()
{
    const auto issues = makeIssues(4, 2, 1, 6, 3);
    app::IssueDistributionChart chart;
    chart.setIssues(issues);

    app::ThemeManager::instance().setMode(app::ThemeMode::Dark);
    const QImage dark = renderWidget(&chart, QSize(330, 230));
    app::ThemeManager::instance().setMode(app::ThemeMode::Light);
    const QImage light = renderWidget(&chart, QSize(330, 230));
    QVERIFY(!dark.isNull());
    QVERIFY(!light.isNull());
    QVERIFY(dark != light);
    QVERIFY(opaquePixels(light) > 2000);
}

void TstQualityDashboard::scoresAndMissingAxisRender()
{
    osm::qa::QualityReport report; report.total = 75; report.availableDimensions = 4;
    report.elementCount = report.timestampCount = 10;
    for (auto &dimension : report.dimensions) { dimension.available = true; dimension.score = 75; }
    app::QualityScoreRing ring; app::QualityRadarChart radar;
    ring.setPlaceholder(); radar.setPlaceholder();
    const auto emptyRing = renderWidget(&ring, QSize(176, 190));
    const auto emptyRadar = renderWidget(&radar, QSize(220, 230));
    ring.setReport(report); radar.setReport(report);
    QVERIFY(renderWidget(&ring, QSize(176, 190)) != emptyRing);
    const auto full = renderWidget(&radar, QSize(220, 230)); QVERIFY(full != emptyRadar);
    report.dimensions[3].available = false; report.availableDimensions = 3; report.timestampCount = 0;
    radar.setReport(report); const auto partial = renderWidget(&radar, QSize(220, 230));
    QVERIFY(partial != full);
    radar.setPlaceholder(); QCOMPARE(renderWidget(&radar, QSize(220, 230)), emptyRadar);
}

QTEST_MAIN(TstQualityDashboard)
#include "tst_qualitydashboard.moc"
