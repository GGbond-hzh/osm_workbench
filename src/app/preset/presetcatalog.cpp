// ============================================================================
// presetcatalog.cpp —— 预设 JSON 解析、几何筛选、反查打分与标签合并
// 所属：src/app/preset（osm_workbench 可执行目标）
//
// 作用：见 presetcatalog.h 的契约说明。这里只写纯逻辑，不碰界面、不开线程。
// 思路：
//   · 解析走「宽容」策略——单条预设坏掉只跳过它，不整体失败；数据是人手写的
//     JSON，一处笔误不该让整个编辑功能打不开。problems() 负责事后体检。
//   · 反查打分按「固定标签命中程度」加权后归一化：值相同 1.0、值是该预设
//     自己的候选值 0.8、同键但不认识 0.15、缺键 0。0.6 是「认得出来」的下限，
//     这条阈值让 building=house 仍算建筑物，而 natural=bare_rock 不会被
//     硬塞给「水体」。
//   · 合并的删除条件写成「值仍等于旧预设默认值」，是为了让用户手改过的
//     building=house 在换成植被时不被无声吃掉。
// 调用：PresetBar / EditorDock / mainwindow；tests/tst_presetcatalog。
// ============================================================================

#include "presetcatalog.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QVariant>

#include <algorithm>

namespace app {
namespace preset {
namespace {

const char *const kResourcePath = ":/presets/features.json";

int indexOfKey(const QVector<osm::Tag> &tags, const QString &key)
{
    for (int i = 0; i < tags.size(); ++i)
        if (tags[i].key == key)
            return i;
    return -1;
}

QStringList stringList(const QJsonValue &value)
{
    QStringList out;
    const QJsonArray array = value.toArray();
    out.reserve(array.size());
    for (const QJsonValue &item : array) {
        const QString text = item.toVariant().toString().trimmed();
        if (!text.isEmpty())
            out.append(text);
    }
    return out;
}

FieldType fieldTypeFromId(const QString &id)
{
    if (id == QLatin1String("enum") || id == QLatin1String("select"))
        return FieldType::Enum;
    if (id == QLatin1String("number") || id == QLatin1String("numeric"))
        return FieldType::Number;
    if (id == QLatin1String("check") || id == QLatin1String("bool"))
        return FieldType::Check;
    return FieldType::Text;
}

QString &builtinError()
{
    static QString error;
    return error;
}

} // namespace

// ---------------------------------------------------------------- Preset

bool Preset::supports(int kind, bool area) const
{
    if (kind == 0)
        return (geometry & Point) != 0;
    if (kind == 1)
        return (geometry & (area ? Area : Line)) != 0;
    return false; // 关系（kind == 2）不参与预设：成员语义无法靠预设表达
}

QString geometryText(quint8 geometry)
{
    const bool point = (geometry & Point) != 0;
    const bool line = (geometry & Line) != 0;
    const bool areaBit = (geometry & Area) != 0;
    if (point && !line && !areaBit)
        return QStringLiteral("点");
    if (!point && line && !areaBit)
        return QStringLiteral("线");
    if (!point && !line && areaBit)
        return QStringLiteral("面");
    if (!point && line && areaBit)
        return QStringLiteral("线或面");
    if (point && line && areaBit)
        return QStringLiteral("点线面");
    return QStringLiteral("未定义");
}

QString Preset::tagSummary() const
{
    QStringList parts;
    parts.reserve(tags.size());
    for (const osm::Tag &tag : tags) {
        if (tag.value.isEmpty())
            parts.append(tag.key);
        else
            parts.append(QStringLiteral("%1=%2").arg(tag.key, tag.value));
    }
    return parts.join(QStringLiteral(" + "));
}

const Field *Preset::field(const QString &key) const
{
    for (const Field &item : fields)
        if (item.key == key)
            return &item;
    return nullptr;
}

// ---------------------------------------------------------------- Catalog

const Preset *Catalog::byId(const QString &id) const
{
    for (const Preset &item : presets)
        if (item.id == id)
            return &item;
    return nullptr;
}

QVector<const Preset *> Catalog::forGeometry(int kind, bool area) const
{
    QVector<const Preset *> out;
    out.reserve(presets.size());
    for (const Preset &item : presets) {
        // kind < 0 表示「还没开始画，不按几何过滤」：先把地物摆出来让用户选，
        // 选完再由主窗口把绘制工具切到该地物支持的几何。
        if (kind < 0 || item.supports(kind, area))
            out.append(&item);
    }
    return out;
}

QVector<const Preset *> Catalog::search(const QString &query) const
{
    const QString needle = query.trimmed();
    if (needle.isEmpty()) {
        QVector<const Preset *> all;
        all.reserve(presets.size());
        for (const Preset &item : presets)
            all.append(&item);
        return all;
    }
    QVector<const Preset *> out;
    for (const Preset &item : presets) {
        bool hit = item.name.contains(needle, Qt::CaseInsensitive)
                   || item.id.contains(needle, Qt::CaseInsensitive)
                   || item.group.contains(needle, Qt::CaseInsensitive)
                   || item.tagSummary().contains(needle, Qt::CaseInsensitive);
        if (!hit) {
            for (const QString &alias : item.aliases) {
                if (alias.contains(needle, Qt::CaseInsensitive)) {
                    hit = true;
                    break;
                }
            }
        }
        if (hit)
            out.append(&item);
    }
    return out;
}

const Preset *Catalog::identify(const QVector<osm::Tag> &tags, double *confidence) const
{
    if (confidence)
        *confidence = 0.0;
    if (tags.isEmpty())
        return nullptr;

    const Preset *best = nullptr;
    double bestScore = 0.0;
    for (const Preset &item : presets) {
        // 兜底预设（一般点/线/面）没有固定标签，任何要素都能「匹配」上它，
        // 让它参与打分会把所有未识别要素都归成「一般面」。直接排除。
        if (item.tags.isEmpty())
            continue;
        double total = 0.0;
        for (const osm::Tag &tag : item.tags) {
            const int index = indexOfKey(tags, tag.key);
            if (index < 0)
                continue; // 缺键不加分：一条预设可以有多个键，缺一个就少一分
            const QString value = tags[index].value;
            if (value.compare(tag.value, Qt::CaseInsensitive) == 0) {
                total += 1.0;
            } else if (const Field *field = item.field(tag.key);
                       field && field->type == FieldType::Enum
                           && field->options.contains(value, Qt::CaseInsensitive)) {
                // 键命中、值是该预设自己列过的候选（building=house 之于 building=yes）：
                // 语义同族，给高分但仍不满分，界面会显示「识别为 建筑物（0.8）」
                total += 0.8;
            } else {
                // 同键但值不认识（natural=bare_rock 之于 natural=water）：
                // 只给一点点分，任何一条固定标签的预设都到不了识别阈值
                total += 0.15;
            }
        }
        const double score = total / double(item.tags.size());
        // 同分时偏向固定标签更多的预设（更具体），避免「树丛」抢走「林地」
        if (score > bestScore + 1e-9
            || (qAbs(score - bestScore) <= 1e-9 && best && item.tags.size() > best->tags.size())) {
            bestScore = score;
            best = &item;
        }
    }
    if (confidence)
        *confidence = qBound(0.0, bestScore, 1.0);
    return bestScore >= kIdentifyThreshold ? best : nullptr;
}

QStringList Catalog::problems() const
{
    QStringList out;
    QVector<QString> seen;
    for (const Preset &item : presets) {
        if (item.id.trimmed().isEmpty())
            out.append(QStringLiteral("存在没有 id 的预设「%1」").arg(item.name));
        else if (seen.contains(item.id))
            out.append(QStringLiteral("预设 id 重复：%1").arg(item.id));
        else
            seen.append(item.id);
        if (item.name.trimmed().isEmpty())
            out.append(QStringLiteral("预设 %1 缺少名称").arg(item.id));
        if (item.geometry == 0)
            out.append(QStringLiteral("预设 %1 没有可用几何").arg(item.id));
        for (const osm::Tag &tag : item.tags) {
            if (!validTagKey(tag.key))
                out.append(QStringLiteral("预设 %1 的标签键非法：%2").arg(item.id, tag.key));
        }
        for (const Field &field : item.fields) {
            if (!validTagKey(field.key))
                out.append(QStringLiteral("预设 %1 的字段键非法：%2").arg(item.id, field.key));
            if (field.type == FieldType::Enum && field.options.isEmpty())
                out.append(QStringLiteral("预设 %1 的枚举字段 %2 没有候选值").arg(item.id, field.key));
        }
    }
    return out;
}

// ---------------------------------------------------------------- 解析

Catalog parseCatalog(const QByteArray &json, QString *error)
{
    if (error)
        error->clear();
    Catalog catalog;

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (error)
            *error = QStringLiteral("预设 JSON 解析失败（第 %1 字节）：%2")
                         .arg(parseError.offset)
                         .arg(parseError.errorString());
        return catalog;
    }
    if (!document.isObject()) {
        if (error)
            *error = QStringLiteral("预设 JSON 顶层必须是对象");
        return catalog;
    }

    const QJsonArray array = document.object().value(QStringLiteral("presets")).toArray();
    if (array.isEmpty()) {
        if (error)
            *error = QStringLiteral("预设 JSON 里没有 presets 数组");
        return catalog;
    }

    catalog.presets.reserve(array.size());
    for (const QJsonValue &value : array) {
        const QJsonObject object = value.toObject();
        Preset item;
        item.id = object.value(QStringLiteral("id")).toString().trimmed();
        if (item.id.isEmpty())
            continue; // 坏条目跳过，不整体失败（见文件头「宽容」说明）
        item.name = object.value(QStringLiteral("name")).toString().trimmed();
        if (item.name.isEmpty())
            item.name = item.id;
        item.group = object.value(QStringLiteral("group")).toString().trimmed();
        item.icon = object.value(QStringLiteral("icon")).toString().trimmed();
        item.aliases = stringList(object.value(QStringLiteral("aliases")));
        item.styleCategory = styleCategoryFromId(object.value(QStringLiteral("style")).toString());

        const QJsonArray geometry = object.value(QStringLiteral("geometry")).toArray();
        quint8 bits = 0;
        for (const QJsonValue &entry : geometry) {
            const QString id = entry.toString().trimmed();
            if (id == QLatin1String("point"))
                bits |= Point;
            else if (id == QLatin1String("line"))
                bits |= Line;
            else if (id == QLatin1String("area"))
                bits |= Area;
        }
        item.geometry = bits != 0 ? bits : quint8(Area);

        const QJsonObject tags = object.value(QStringLiteral("tags")).toObject();
        for (auto it = tags.constBegin(); it != tags.constEnd(); ++it) {
            const QString key = it.key().trimmed();
            const QString tagValueText = it.value().toVariant().toString();
            if (key.isEmpty() || tagValueText.isEmpty())
                continue;
            item.tags.append(osm::Tag{key, tagValueText});
        }

        const QJsonArray fields = object.value(QStringLiteral("fields")).toArray();
        for (const QJsonValue &entry : fields) {
            const QJsonObject fieldObject = entry.toObject();
            Field field;
            field.key = fieldObject.value(QStringLiteral("key")).toString().trimmed();
            if (!validTagKey(field.key))
                continue;
            field.label = fieldObject.value(QStringLiteral("label")).toString().trimmed();
            if (field.label.isEmpty())
                field.label = field.key;
            field.type = fieldTypeFromId(fieldObject.value(QStringLiteral("type")).toString());
            field.options = stringList(fieldObject.value(QStringLiteral("options")));
            field.required = fieldObject.value(QStringLiteral("required")).toBool(false);
            field.defaultValue = fieldObject.value(QStringLiteral("default")).toVariant().toString();
            field.unit = fieldObject.value(QStringLiteral("unit")).toString();
            field.placeholder = fieldObject.value(QStringLiteral("placeholder")).toString();
            item.fields.append(field);
        }

        catalog.presets.append(item);
    }
    return catalog;
}

const Catalog &builtinCatalog()
{
    static const Catalog catalog = [] {
        QFile file(QString::fromLatin1(kResourcePath));
        if (!file.open(QIODevice::ReadOnly)) {
            builtinError() = QStringLiteral("找不到内置地物预设资源 %1").arg(QString::fromLatin1(kResourcePath));
            return Catalog{};
        }
        QString error;
        Catalog parsed = parseCatalog(file.readAll(), &error);
        if (!error.isEmpty()) {
            builtinError() = error;
            return Catalog{};
        }
        const QStringList issues = parsed.problems();
        if (!issues.isEmpty())
            builtinError() = QStringLiteral("内置预设数据有问题：%1").arg(issues.join(QStringLiteral("；")));
        return parsed;
    }();
    return catalog;
}

QString builtinCatalogError()
{
    builtinCatalog(); // 确保 static 已初始化（内部会填错误信息）
    return builtinError();
}

// ---------------------------------------------------------------- 合并

MergeResult mergePreset(const Preset *preset, const Preset *previous,
                        const QVector<osm::Tag> &current)
{
    MergeResult result;
    result.tags = current;

    // 1) 清掉旧预设的固定键，但只清「值没被用户改过」的那些
    if (preset && previous && previous != preset) {
        for (const osm::Tag &tag : previous->tags) {
            const int index = indexOfKey(result.tags, tag.key);
            if (index < 0)
                continue;
            const QString existing = result.tags[index].value;
            if (existing.compare(tag.value, Qt::CaseInsensitive) == 0) {
                result.tags.removeAt(index);
            } else {
                result.notes.append(QStringLiteral("保留了手工修改的 %1=%2（该地物默认是 %3）")
                                        .arg(tag.key, existing, tag.value));
            }
        }
    }

    // 2) 写入新预设的固定键（同键覆盖为预设值）
    if (preset) {
        for (const osm::Tag &tag : preset->tags)
            setTagValue(result.tags, tag.key, tag.value);
    }
    return result;
}

// ---------------------------------------------------------------- 工具

QString tagValue(const QVector<osm::Tag> &tags, const QString &key)
{
    const int index = indexOfKey(tags, key);
    return index < 0 ? QString() : tags[index].value;
}

bool setTagValue(QVector<osm::Tag> &tags, const QString &key, const QString &value)
{
    const int index = indexOfKey(tags, key);
    if (value.isEmpty()) {
        if (index < 0)
            return false;
        tags.removeAt(index);
        return true;
    }
    if (index >= 0) {
        if (tags[index].value == value)
            return false;
        tags[index].value = value;
        return true;
    }
    tags.append(osm::Tag{key, value});
    return true;
}

bool validTagKey(const QString &key)
{
    return !key.isEmpty() && !key.contains(QLatin1Char(' '))
           && !key.contains(QLatin1Char('=')) && !key.contains(QLatin1Char('\t'));
}

QString geometryId(quint8 geometry)
{
    const bool point = (geometry & Point) != 0;
    const bool line = (geometry & Line) != 0;
    const bool areaBit = (geometry & Area) != 0;
    if (point && line && areaBit)
        return QStringLiteral("point,line,area");
    if (!point && line && areaBit)
        return QStringLiteral("line-area");
    if (point && !line && !areaBit)
        return QStringLiteral("point");
    if (!point && line && !areaBit)
        return QStringLiteral("line");
    if (!point && !line && areaBit)
        return QStringLiteral("area");
    return QStringLiteral("area");
}

quint8 geometryFromId(const QString &id)
{
    const QString text = id.trimmed();
    if (text == QLatin1String("line-area") || text == QLatin1String("line_or_area"))
        return LineOrArea;
    quint8 bits = 0;
    for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QString item = part.trimmed();
        if (item == QLatin1String("point"))
            bits |= Point;
        else if (item == QLatin1String("line"))
            bits |= Line;
        else if (item == QLatin1String("area"))
            bits |= Area;
    }
    return bits;
}

QString styleCategoryId(int category)
{
    static const char *const names[] = {"land", "water", "building", "generic",
                                        "waterway", "railway", "road", "majorroad"};
    if (category < 0 || category >= 8)
        return QStringLiteral("generic");
    return QString::fromLatin1(names[category]);
}

int styleCategoryFromId(const QString &id, int fallback)
{
    const QString text = id.trimmed();
    static const char *const names[] = {"land", "water", "building", "generic",
                                        "waterway", "railway", "road", "majorroad"};
    for (int i = 0; i < 8; ++i) {
        if (text.compare(QString::fromLatin1(names[i]), Qt::CaseInsensitive) == 0)
            return i;
    }
    bool ok = false;
    const int numeric = text.toInt(&ok);
    if (ok && numeric >= 0 && numeric < 8)
        return numeric;
    return fallback;
}

} // namespace preset
} // namespace app
