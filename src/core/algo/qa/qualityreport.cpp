#include "qualityreport.h"
#include "qualityevidence.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

namespace osm::qa {
namespace {
constexpr auto rules = "osm-quality-4";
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
        {"attributeProfile", qualityProfileName(report.profile)},
        {"requiredTagGroups", QJsonArray::fromStringList(report.requiredTagGroups)},
        {"profileElementCount", report.profileElementCount}, {"evaluationScope", "all-input-elements"},
        {"accuracyEvidence", QJsonObject{{"kind", "rule-conformance"}, {"referenceVerified", false}}},
        {"evidenceNotes", QJsonArray::fromStringList(report.evidenceNotes)},
        {"externalEvidence", report.externalEvidence},
        {"availableWeightPercent", report.availableWeightPercent()},
        {"ageDistribution", QJsonObject{{"recentDays", report.recentDays}, {"staleDays", report.staleDays},
            {"recent", report.ageBuckets[0]}, {"intermediate", report.ageBuckets[1]},
            {"old", report.ageBuckets[2]}, {"future", report.ageBuckets[3]}, {"unknown", report.ageBuckets[4]}}},
        {"freshnessHalfLifeDays", report.freshnessHalfLifeDays}, {"total", report.total},
        {"provisional", report.provisional()}, {"availableDimensions", report.availableDimensions},
        {"elementCount", report.elementCount}, {"timestampCount", report.timestampCount},
        {"futureTimestampCount", report.futureTimestampCount}, {"dimensions", dimensions}};
}
QString number(double value) { return QString::number(value, 'f', 1); }
}

QJsonObject qualityReportJson(const QualityReport &report, const QString &source, const QualityReport &baseline)
{
    QJsonObject root{{"schemaVersion", 2}, {"rulesVersion", QLatin1String(rules)},
        {"source", source}, {"limitations", caveat()}, {"current", snapshot(report)}};
    if (baseline.ok()) root.insert(QStringLiteral("baseline"), snapshot(baseline));
    root.insert(QStringLiteral("baselineComparable"), comparableQualityTotals(report, baseline));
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
    double weightSum = 0; for (double weight : report.weights) weightSum += weight;
    for (int i = 0; i < 4; ++i) {
        const auto &dimension = report.dimensions[i];
        html += QStringLiteral("<tr><td>%1</td><td>%2%</td><td>%3</td><td>%4</td></tr>")
            .arg(dimension.name.toHtmlEscaped(), number(weightSum > 0 ? report.weights[i] / weightSum * 100 : 0),
                baseline.ok() && baseline.dimensions[i].available ? number(baseline.dimensions[i].score) : QStringLiteral("N/A"),
                dimension.available ? number(dimension.score) : QStringLiteral("N/A"));
    }
    html += QStringLiteral("<tr><th>参考总分</th><td></td><td>%1</td><td>%2</td></tr></table>")
        .arg(baseline.ok() ? number(baseline.total) : QStringLiteral("N/A"), number(report.total));
    if (baseline.ok()) html += QStringLiteral("<p>首次评分时点：%1；时间覆盖：%2 / %3。前后覆盖范围不同或存在缺失维度时，请按各自适用范围解读。</p>")
        .arg(baseline.evaluatedAt.toUTC().toString(Qt::ISODateWithMs)).arg(baseline.timestampCount).arg(baseline.elementCount);
    html += QStringLiteral("<p>业务属性方案：%1；适用对象 %2；必需属性组：%3。各组均需满足，组内 | 表示任选一项。"
        "其余维度仍评价整份输入。可评估维度的权重覆盖：%4%（不代表统计置信度）。</p>")
        .arg(qualityProfileName(report.profile).toHtmlEscaped()).arg(report.profileElementCount)
        .arg(report.requiredTagGroups.join(QStringLiteral("; ")).toHtmlEscaped(), number(report.availableWeightPercent()));
    html += QStringLiteral("<p>时间分布：0–%1 天 %2；%1–%3 天 %4；超过 %3 天 %5；未来 %6；未知 %7。</p>")
        .arg(number(report.recentDays)).arg(report.ageBuckets[0]).arg(number(report.staleDays))
        .arg(report.ageBuckets[1]).arg(report.ageBuckets[2]).arg(report.ageBuckets[3]).arg(report.ageBuckets[4]);
    if (baseline.ok() && !comparableQualityTotals(report, baseline))
        html += QStringLiteral("<p>首次与当前评分的参数、评价时点或覆盖范围不支持直接比较总分。</p>");
    for (const auto &note : report.evidenceNotes) html += QStringLiteral("<p>%1</p>").arg(note.toHtmlEscaped());
    html += QStringLiteral("<h2>外部参照与提取证据</h2><p>%1</p>")
        .arg(qualityEvidenceSummary(report.externalEvidence).toHtmlEscaped().replace(QLatin1Char('\n'),QStringLiteral("<br/>")));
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
    for (const auto &evidence : {report.externalEvidence, baseline.externalEvidence}) {
        const auto roads=evidence.value("roadComparison").toObject();
        const auto extraction=evidence.value("extraction").toObject();
        const QStringList paths{evidence.value("manifestPath").toString(),roads.value("referenceFilePath").toString(),
            extraction.value("boundaryPath").toString(),extraction.value("upstreamPath").toString()};
        for (const auto &evidencePath : paths) {
            if (evidencePath.isEmpty()) continue;
            const QFileInfo file(evidencePath);
            if (target.absoluteFilePath()==file.absoluteFilePath()
                || (target.exists() && file.exists() && target.canonicalFilePath()==file.canonicalFilePath()))
                return fail(QStringLiteral("报告不能覆盖外部评价证据文件"));
        }
    }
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
