#include "qualityreport.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

namespace osm::qa {
namespace {
constexpr auto rules = "osm-quality-2";
QString caveat()
{
    return QStringLiteral("准确性为坐标、节点序列和已知坐标线段的规则符合率，未与实测真值比对。"
        "时效性反映 OSM 修改时间，不能代表实地核验时间。区域裁剪可能导致外部引用缺失。"
        "子指标在维度内等权；无适用维度按可用权重归一化；缺失时间不参与时效均值，未来时间记 0 分。");
}
QJsonObject snapshot(const QualityReport &report)
{
    QJsonArray dimensions;
    for (int i = 0; i < 4; ++i) {
        const auto &dimension = report.dimensions[i];
        QJsonArray metrics;
        for (const auto &metric : dimension.metrics)
            metrics.append(QJsonObject{{"name", metric.name}, {"checked", metric.checked},
                {"failed", metric.failed}, {"score", metric.checked > 0 ? QJsonValue(metric.score()) : QJsonValue()}});
        dimensions.append(QJsonObject{{"name", dimension.name}, {"weight", report.weights[i]},
            {"available", dimension.available}, {"score", dimension.available ? QJsonValue(dimension.score) : QJsonValue()},
            {"metrics", metrics}});
    }
    return {{"evaluatedAtUtc", report.evaluatedAt.toUTC().toString(Qt::ISODateWithMs)},
        {"freshnessHalfLifeDays", report.freshnessHalfLifeDays}, {"total", report.total},
        {"provisional", report.provisional()}, {"availableDimensions", report.availableDimensions},
        {"elementCount", report.elementCount}, {"timestampCount", report.timestampCount},
        {"futureTimestampCount", report.futureTimestampCount}, {"dimensions", dimensions}};
}
QString number(double value) { return QString::number(value, 'f', 1); }
}

QJsonObject qualityReportJson(const QualityReport &report, const QString &source, const QualityReport &baseline)
{
    QJsonObject root{{"schemaVersion", 1}, {"rulesVersion", QLatin1String(rules)},
        {"source", source}, {"limitations", caveat()}, {"current", snapshot(report)}};
    if (baseline.ok()) root.insert(QStringLiteral("baseline"), snapshot(baseline));
    return root;
}

QString qualityReportHtml(const QualityReport &report, const QString &source, const QualityReport &baseline)
{
    QString html = QStringLiteral("<!doctype html><html lang=\"zh-CN\"><meta charset=\"utf-8\">"
        "<title>OSM 数据质量评分报告</title><style>body{font:16px sans-serif;max-width:960px;margin:32px auto;padding:0 20px;color:#222}"
        "table{border-collapse:collapse;width:100%;margin:20px 0}th,td{border:1px solid #ccc;padding:8px;text-align:left}"
        "small{color:#555}@media print{body{margin:0}}</style><h1>OSM 数据质量评分报告</h1><p>数据：%1</p>"
        "<p>评价时点：%2 UTC；时效半衰期：%3 天；规则版本：%4</p><p>时间覆盖：%5 / %6；未来时间：%7</p>"
        "<p><strong>%8</strong></p><table><tr><th>维度</th><th>权重</th><th>首次评分</th><th>当前评分</th></tr>")
        .arg(source.toHtmlEscaped(), report.evaluatedAt.toUTC().toString(Qt::ISODateWithMs),
             number(report.freshnessHalfLifeDays), QLatin1String(rules))
        .arg(report.timestampCount).arg(report.elementCount).arg(report.futureTimestampCount)
        .arg(report.provisional() ? QStringLiteral("部分数据参考分，不能代表完整四维评价") : QStringLiteral("四维均可评估"));
    for (int i = 0; i < 4; ++i) {
        const auto &dimension = report.dimensions[i];
        html += QStringLiteral("<tr><td>%1</td><td>%2%</td><td>%3</td><td>%4</td></tr>")
            .arg(dimension.name.toHtmlEscaped(), number(report.weights[i] * 100),
                baseline.ok() && baseline.dimensions[i].available ? number(baseline.dimensions[i].score) : QStringLiteral("N/A"),
                dimension.available ? number(dimension.score) : QStringLiteral("N/A"));
    }
    html += QStringLiteral("<tr><th>参考总分</th><td></td><td>%1</td><td>%2</td></tr></table>")
        .arg(baseline.ok() ? number(baseline.total) : QStringLiteral("N/A"), number(report.total));
    if (baseline.ok()) html += QStringLiteral("<p>首次评分时点：%1；时间覆盖：%2 / %3。前后覆盖范围不同或存在缺失维度时，请按各自适用范围解读。</p>")
        .arg(baseline.evaluatedAt.toUTC().toString(Qt::ISODateWithMs)).arg(baseline.timestampCount).arg(baseline.elementCount);
    html += QStringLiteral("<table><tr><th>子指标</th><th>检查数</th><th>未通过数</th><th>得分</th></tr>");
    for (const auto &dimension : report.dimensions) for (const auto &metric : dimension.metrics)
        html += QStringLiteral("<tr><td>%1</td><td>%2</td><td>%3</td><td>%4</td></tr>")
            .arg(metric.name.toHtmlEscaped()).arg(metric.checked).arg(metric.failed)
            .arg(metric.checked > 0 ? number(metric.score()) : QStringLiteral("N/A"));
    return html + QStringLiteral("</table><p>%1</p></html>").arg(caveat().toHtmlEscaped());
}

bool saveQualityReport(const QString &path, const QualityReport &report, const QString &source,
                       const QualityReport &baseline, QString *error)
{
    if (error) error->clear();
    const auto fail = [&](const QString &message) { if (error) *error = message; return false; };
    if (!report.ok()) return fail(QStringLiteral("当前没有有效评分，请重新检查"));
    const QFileInfo target(path), input(source);
    if (!source.isEmpty() && (target.absoluteFilePath() == input.absoluteFilePath()
        || (target.exists() && input.exists() && target.canonicalFilePath() == input.canonicalFilePath())))
        return fail(QStringLiteral("报告不能覆盖源数据文件"));
    const auto suffix = target.suffix().toLower();
    if (suffix != QLatin1String("json") && suffix != QLatin1String("html") && suffix != QLatin1String("htm"))
        return fail(QStringLiteral("报告格式须为 .json 或 .html"));
    const QByteArray bytes = suffix == QLatin1String("json")
        ? QJsonDocument(qualityReportJson(report, source, baseline)).toJson(QJsonDocument::Indented)
        : qualityReportHtml(report, source, baseline).toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return fail(file.errorString());
    if (file.write(bytes) != bytes.size()) return fail(file.errorString());
    if (!file.commit()) return fail(file.errorString());
    return true;
}
} // namespace osm::qa
