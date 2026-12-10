#include "featuresearch.h"

#include <QCoreApplication>
#include <QStringList>

#include <algorithm>

namespace app {
namespace {

// 名称字段的优先级：name 是主名称，name:zh / name:en 是语言变体，ref 是编号
// （道路编号、门牌号）。用户想找的字符串通常落在这四个键上；再往下铺
// alt_name / official_name 之类，命中会变多但噪声也跟着涨。
constexpr const char *kNameKeys[] = {"name", "name:zh", "name:en", "ref"};

QString tagValue(const QVector<osm::Tag> &tags, const QString &key)
{
    for (const auto &tag : tags) {
        if (tag.key == key)
            return tag.value;
    }
    return {};
}

bool matchesName(const QVector<osm::Tag> &tags, const QString &needle)
{
    for (const char *key : kNameKeys) {
        const QString value = tagValue(tags, QLatin1String(key));
        if (value.contains(needle, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

// value 为空表示「只要有这个键」：用户输 `amenity=` 时想看的往往就是
// 「这里到底有哪些 amenity」，不必再要求他填值。
bool matchesTag(const QVector<osm::Tag> &tags, const QString &key, const QString &value)
{
    for (const auto &tag : tags) {
        if (tag.key.compare(key, Qt::CaseInsensitive) != 0)
            continue;
        if (value.isEmpty() || tag.value.compare(value, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

bool isAllDigits(const QString &text)
{
    if (text.isEmpty())
        return false;
    return std::all_of(text.cbegin(), text.cend(), [](QChar c) { return c.isDigit(); });
}

// 允许一个可选的 '#' 前缀（`#123`）和一个可选的负号：编辑中新建的要素用负数 ID，
// 用户在下一条的「要素信息」里看到的正是 `-5` 这样的数字，得能直接查回来。
bool looksLikeId(const QString &text)
{
    QString digits = text;
    if (digits.startsWith(QLatin1Char('#')))
        digits.remove(0, 1);
    if (digits.startsWith(QLatin1Char('-')))
        digits.remove(0, 1);
    return isAllDigits(digits);
}

qint64 idFromQuery(const QString &query)
{
    QString digits = query.trimmed();
    if (digits.startsWith(QLatin1Char('#')))
        digits.remove(0, 1);
    return digits.toLongLong();
}

void splitTagExpression(const QString &query, QString *key, QString *value)
{
    const int eq = query.indexOf(QLatin1Char('='));
    if (key)
        *key = query.left(eq).trimmed();
    if (value)
        *value = query.mid(eq + 1).trimmed();
}

QString layerTypeName(int layer)
{
    switch (layer) {
    case 0:
        return QCoreApplication::translate("FeatureSearch", "节点");
    case 2:
        return QCoreApplication::translate("FeatureSearch", "关系");
    default:
        return QCoreApplication::translate("FeatureSearch", "路径");
    }
}

} // namespace

MapSelection FeatureHit::selection() const
{
    MapSelection selection;
    selection.fileId = fileId;
    selection.scene = scene;
    selection.layer = layer;
    selection.index = index;
    return selection;
}

SearchMode searchModeFor(const QString &query)
{
    const QString text = query.trimmed();
    if (looksLikeId(text))
        return SearchMode::Id;
    // '=' 必须出现在第一个字符之后：`=x` 这种是打字手滑，当名称搜更不容易让人困惑
    if (text.indexOf(QLatin1Char('=')) > 0)
        return SearchMode::TagExpression;
    return SearchMode::Name;
}

QString featureDisplayName(const QVector<osm::Tag> &tags, int layer, qint64 id)
{
    for (const char *key : kNameKeys) {
        const QString value = tagValue(tags, QLatin1String(key)).trimmed();
        if (!value.isEmpty())
            return value;
    }
    // 没有名字的要素也要有可读的标题：翻页时至少能看出是「哪一类、哪一条」
    return QStringLiteral("%1 #%2").arg(layerTypeName(layer)).arg(id);
}

QVector<FeatureHit> searchFeatures(const QString &fileId,
                                   const std::shared_ptr<const MapScene> &scene,
                                   const QString &query,
                                   int limit)
{
    QVector<FeatureHit> hits;
    if (!scene || limit <= 0)
        return hits;

    const QString text = query.trimmed();
    if (text.isEmpty())
        return hits;

    const SearchMode mode = searchModeFor(text);
    qint64 wantedId = 0;
    QString tagKey;
    QString tagValueWanted;
    if (mode == SearchMode::Id) {
        wantedId = idFromQuery(text);
    } else if (mode == SearchMode::TagExpression) {
        splitTagExpression(text, &tagKey, &tagValueWanted);
        if (tagKey.isEmpty())
            return hits; // 理论上到不了：searchModeFor() 已排除 '=' 打头的情况
    }

    const auto append = [&](int layer, int index, qint64 id, const QVector<osm::Tag> &tags,
                            const QRectF &bounds) {
        FeatureHit hit;
        hit.fileId = fileId;
        hit.scene = scene;
        hit.layer = layer;
        hit.index = index;
        hit.id = id;
        hit.tags = tags;
        hit.bounds = bounds;
        hit.displayName = featureDisplayName(tags, layer, id);
        hits.append(hit);
    };

    // ---- 节点 ----
    // Id 模式要扫全部节点（未标注的也可能是用户要找的那个点）；名称/键值模式
    // 只可能命中带标签的节点，直接走 pointTags，跳过绝大多数未标注节点。
    const qsizetype pointCount = qMin(scene->points.size(), scene->pointIds.size());
    for (int i = 0; i < pointCount && hits.size() < limit; ++i) {
        const qint64 id = scene->pointIds[i];
        if (mode == SearchMode::Id) {
            if (id != wantedId)
                continue;
        } else {
            const QVector<osm::Tag> tags = scene->pointTags.value(i);
            if (tags.isEmpty())
                continue;
            const bool matched = mode == SearchMode::Name ? matchesName(tags, text)
                                                          : matchesTag(tags, tagKey, tagValueWanted);
            if (!matched)
                continue;
            const QPointF p = scene->points[i];
            append(0, i, id, tags, QRectF(p.x(), p.y(), 0.0, 0.0));
            continue;
        }
        const QVector<osm::Tag> tags = scene->pointTags.value(i);
        const QPointF p = scene->points[i];
        append(0, i, id, tags, QRectF(p.x(), p.y(), 0.0, 0.0));
    }

    // ---- 路径 → 关系 ----
    // features 里关系排在路径之前（buildMapScene 先造关系再追加路径），
    // 直接顺序扫会得到「关系在前」的翻页顺序。用户预期先看路，故分两趟按 layer 过滤。
    for (int layer = 1; layer <= 2; ++layer) {
        for (int i = 0; i < scene->features.size() && hits.size() < limit; ++i) {
            const MapFeature &feature = scene->features[i];
            if (feature.layer != layer)
                continue;
            if (mode == SearchMode::Id) {
                if (feature.id != wantedId)
                    continue;
            } else {
                const bool matched = mode == SearchMode::Name
                    ? matchesName(feature.tags, text)
                    : matchesTag(feature.tags, tagKey, tagValueWanted);
                if (!matched)
                    continue;
            }
            append(layer, i, feature.id, feature.tags, feature.bounds);
        }
    }

    return hits;
}

} // namespace app
