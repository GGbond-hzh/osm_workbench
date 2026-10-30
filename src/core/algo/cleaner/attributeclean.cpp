// ============================================================================
// attributeclean.cpp —— 道路属性安全清洗实现
// 所属：src/core/algo/cleaner（osm_core 静态库）
// ============================================================================

#include "algo/cleaner/attributeclean.h"

#include <QHash>
#include <QStringList>

#include <algorithm>

namespace osm {
namespace cleaner {

namespace {

QString tagValue(const Way &way, QLatin1String key)
{
    for (const Tag &tag : way.tags)
        if (tag.key == key)
            return tag.value;
    return {};
}

void setTag(Way &way, const QString &key, const QString &value)
{
    for (Tag &tag : way.tags) {
        if (tag.key == key) {
            tag.value = value;
            return;
        }
    }
    way.tags.append({key, value});
}

bool removeTag(Way &way, QLatin1String key)
{
    const qsizetype before = way.tags.size();
    way.tags.erase(std::remove_if(way.tags.begin(), way.tags.end(),
                                  [key](const Tag &tag) { return tag.key == key; }),
                   way.tags.end());
    return way.tags.size() != before;
}

bool validOneway(const QString &value)
{
    return value.isEmpty()
           || value == QLatin1String("yes") || value == QLatin1String("no")
           || value == QLatin1String("true") || value == QLatin1String("false")
           || value == QLatin1String("1") || value == QLatin1String("0")
           || value == QLatin1String("-1") || value == QLatin1String("reversible")
           || value == QLatin1String("alternating");
}

} // namespace

AttributeCleanStats cleanAttributesInPlace(
    OsmData &data, const qa::AttributeReport &report,
    const AttributeCleanOptions &options,
    std::function<void(double)> progress,
    std::atomic_bool *cancel)
{
    AttributeCleanStats stats;
    if (data.summaryOnly) {
        stats.error = QStringLiteral("属性清洗需要完整要素数据");
        return stats;
    }
    if (!report.ok()) {
        stats.error = report.error;
        return stats;
    }

    const auto cancelled = [cancel] {
        return cancel && cancel->load(std::memory_order_relaxed);
    };

    if (options.promoteMultilingualNames) {
        for (qsizetype i = 0; i < report.details[0].size(); ++i) {
            if (cancelled()) {
                stats.error = QStringLiteral("属性清洗已取消");
                return stats;
            }
            const auto &issue = report.details[0][i];
            if (issue.code != QLatin1String("language_only_name"))
                continue;
            auto way = data.ways.find(issue.wayId);
            if (way == data.ways.end() || !tagValue(way.value(), QLatin1String("name")).isEmpty())
                continue;
            QString promoted;
            for (const Tag &tag : way->tags) {
                if (tag.key.startsWith(QLatin1String("name:"))
                    && tag.key != QLatin1String("name:etymology")
                    && !tag.value.trimmed().isEmpty()) {
                    promoted = tag.value.trimmed();
                    break;
                }
            }
            if (!promoted.isEmpty()) {
                setTag(way.value(), QStringLiteral("name"), promoted);
                ++stats.promotedMultilingualNames;
            }
            if (progress && ((i & 255) == 0))
                progress(0.4 * double(i + 1) / std::max<qsizetype>(1, report.details[0].size()));
        }
    }

    for (qsizetype i = 0; i < report.details[2].size(); ++i) {
        if (cancelled()) {
            stats.error = QStringLiteral("属性清洗已取消");
            return stats;
        }
        const auto &issue = report.details[2][i];
        auto way = data.ways.find(issue.wayId);
        if (way == data.ways.end())
            continue;

        QString value = tagValue(way.value(), QLatin1String("oneway"));
        if (options.normalizeInvalidOneway && !validOneway(value)) {
            if (removeTag(way.value(), QLatin1String("oneway")))
                ++stats.normalizedOnewayTags;
            value.clear();
        }

        if (options.fixRoundaboutOneway
            && tagValue(way.value(), QLatin1String("junction")) == QLatin1String("roundabout")
            && value == QLatin1String("no")) {
            if (removeTag(way.value(), QLatin1String("oneway")))
                ++stats.roundaboutOnewayFixed;
        } else if (options.fixMotorwayOneway
                   && tagValue(way.value(), QLatin1String("highway")) == QLatin1String("motorway")
                   && value == QLatin1String("no")) {
            setTag(way.value(), QStringLiteral("oneway"), QStringLiteral("yes"));
            ++stats.motorwayOnewayFixed;
        }

        if (progress && ((i & 255) == 0))
            progress(0.4 + 0.6 * double(i + 1) / std::max<qsizetype>(1, report.details[2].size()));
    }

    stats.unresolvedMissingNames = std::max<qint64>(
        0, report.counts[0] - stats.promotedMultilingualNames);
    stats.unresolvedOnewayConflicts = std::max<qint64>(
        0, report.counts[2] - stats.normalizedOnewayTags
               - stats.roundaboutOnewayFixed - stats.motorwayOnewayFixed);
    if (progress) progress(1.0);
    return stats;
}

} // namespace cleaner
} // namespace osm
