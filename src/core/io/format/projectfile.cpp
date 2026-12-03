// ============================================================================
// projectfile.cpp —— 工程文件（.osmwp）读写实现
// 所属：src/core/io/format（osm_core，无 GUI 依赖）
//
// 作用：把 Project 结构体与磁盘上的 JSON 互转，并负责「相对路径 ↔ 绝对路径」
//       的换算与图层文件定位。
// 思路：
//   · 读取时「宽进严出」：字段缺失取默认值、未知字段忽略（向前兼容），只有
//     format 标识不符、版本过低、JSON 语法错误才判失败；可疑但不致命的情况
//     都收进 warnings 交给界面汇总提示。
//   · 写出时用 QSaveFile：写临时文件成功后再 rename，中途失败不会留下半个
//     工程文件把用户原来的配置覆盖掉。
//   · 路径统一存 '/'，读出来交给 QDir 转换；跨盘符无法算相对路径时直接存绝对
//     路径（此时 absolutePath 与 path 相同，重复但不影响正确性）。
// 调用：见 projectfile.h。
// ============================================================================

#include "io/format/projectfile.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QSaveFile>

#include <utility>

namespace osm::project {

namespace {

// 路径统一成 QDir 的规范形式：'/' 分隔、去掉 "." 与多余分隔符。
QString normalized(const QString &path)
{
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

QString absoluteOf(const QString &path)
{
    return normalized(QFileInfo(path).absoluteFilePath());
}

// 读一个可选的整数：类型不符时用默认值
int optionalInt(const QJsonObject &object, const QString &key, int fallback)
{
    const QJsonValue value = object.value(key);
    return value.isDouble() ? value.toInt(fallback) : fallback;
}

// 读一个可选的布尔字段：类型不符时用默认值，不报错
bool optionalBool(const QJsonObject &object, const QString &key, bool fallback)
{
    const QJsonValue value = object.value(key);
    return value.isBool() ? value.toBool() : fallback;
}

const QStringList qualityProfiles{QStringLiteral("general"), QStringLiteral("roads"),
    QStringLiteral("buildings"), QStringLiteral("poi")};

// A malformed optional block falls back as a whole, never to a mixture of rules.
bool readQualityOptions(const QJsonValue &value, qa::QualityOptions *options, const QString &projectPath)
{
    if (value.isUndefined()) return true; // Old projects retain the general defaults.
    if (!value.isObject()) return false;
    const auto object = value.toObject();
    const auto version = object.value(QStringLiteral("version"));
    if (!version.isUndefined() && (!version.isDouble() || version.toDouble() != 1)) return false;
    const auto profile = object.value(QStringLiteral("profile"));
    const int index = profile.isUndefined() ? 0 : qualityProfiles.indexOf(profile.toString());
    if (index < 0) return false;
    auto parsed = qa::qualityPreset(static_cast<qa::QualityProfile>(index));
    const auto evidence = object.value(QStringLiteral("evidenceFile"));
    if (!evidence.isUndefined()) {
        if (!evidence.isString()) return false;
        if (!evidence.toString().isEmpty()) parsed.evidenceFile = normalized(
            QDir(QFileInfo(projectPath).absolutePath()).absoluteFilePath(evidence.toString()));
    }
    const auto groups = object.value(QStringLiteral("requiredTagGroups"));
    const auto region = object.value(QStringLiteral("roadRegion"));
    if (!region.isUndefined() && !region.isString()) return false;
    parsed.roadRegion = region.toString();
    if (!groups.isUndefined()) {
        if (!groups.isArray() || groups.toArray().size() > 32) return false;
        parsed.requiredTagGroups.clear();
        for (const auto &group : groups.toArray()) {
            if (!group.isString()) return false;
            parsed.requiredTagGroups.append(group.toString());
        }
    }
    const auto weights = object.value(QStringLiteral("weights"));
    if (!weights.isUndefined()) {
        if (!weights.isArray() || weights.toArray().size() != 4) return false;
        for (int i = 0; i < 4; ++i) {
            if (!weights.toArray()[i].isDouble()) return false;
            parsed.weights[i] = weights.toArray()[i].toDouble();
        }
    }
    const auto number = [&](const char *key, double *target) {
        const auto field = object.value(QLatin1String(key));
        if (field.isUndefined()) return true;
        if (!field.isDouble()) return false;
        *target = field.toDouble(); return true;
    };
    if (!number("roadToleranceMeters", &parsed.roadToleranceMeters)
        || !number("freshnessHalfLifeDays", &parsed.freshnessHalfLifeDays)
        || !number("recentDays", &parsed.recentDays) || !number("staleDays", &parsed.staleDays)
        || !qa::validateQualityOptions(parsed).isEmpty()) return false;
    // Reject weights that would underflow when the controller normalizes them.
    double sum = 0; for (double weight : parsed.weights) sum += weight;
    for (double &weight : parsed.weights) weight /= sum;
    if (!qa::validateQualityOptions(parsed).isEmpty()) return false;
    *options = parsed;
    return true;
}

QJsonObject writeQualityOptions(const qa::QualityOptions &options, const QString &projectPath)
{
    QJsonArray weights;
    for (double weight : options.weights) weights.append(weight);
    return {{"version", 1}, {"profile", qualityProfiles.at(static_cast<int>(options.profile))},
        {"requiredTagGroups", QJsonArray::fromStringList(options.requiredTagGroups)}, {"weights", weights},
        {"freshnessHalfLifeDays", options.freshnessHalfLifeDays},
        {"recentDays", options.recentDays}, {"staleDays", options.staleDays},
        {"roadRegion", options.roadRegion}, {"roadToleranceMeters", options.roadToleranceMeters},
        {"evidenceFile", options.evidenceFile.isEmpty() ? QString() : normalized(
            QDir(QFileInfo(projectPath).absolutePath()).relativeFilePath(absoluteOf(options.evidenceFile)))}};
}

// 数据库图层的连接与表定位部分
DatabaseSource readDatabaseSource(const QJsonObject &object)
{
    DatabaseSource source;
    source.provider = object.value(QStringLiteral("provider")).toString().trimmed().toLower();
    source.host = object.value(QStringLiteral("host")).toString().trimmed();
    source.port = optionalInt(object, QStringLiteral("port"), 5432);
    source.database = object.value(QStringLiteral("database")).toString().trimmed();
    source.userName = object.value(QStringLiteral("user")).toString().trimmed();
    source.schema = object.value(QStringLiteral("schema")).toString().trimmed();
    source.table = object.value(QStringLiteral("table")).toString().trimmed();
    source.geometryColumn =
        object.value(QStringLiteral("geometryColumn")).toString().trimmed();
    source.keyColumn = object.value(QStringLiteral("keyColumn")).toString().trimmed();
    source.crsAuthId = object.value(QStringLiteral("crs")).toString().trimmed();
    return source;
}

} // namespace

bool isProjectPath(const QString &path)
{
    if (path.isEmpty())
        return false;
    return QFileInfo(path).suffix().compare(QLatin1String(kExtension), Qt::CaseInsensitive) == 0;
}

QString projectSuffix()
{
    return QLatin1String(".") + QLatin1String(kExtension);
}

QString projectFilter()
{
    // 与 QFileDialog 的过滤器语法一致：说明文字 (*.扩展名)
    return QStringLiteral("OSM Workbench 工程文件 (*.%1)").arg(QLatin1String(kExtension));
}

LoadResult read(const QString &filePath)
{
    LoadResult result;

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("无法读取工程文件：%1\n%2")
                           .arg(normalized(filePath), file.errorString());
        return result;
    }
    const QByteArray data = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        result.error = QStringLiteral("工程文件格式损坏（第 %1 字节）：%2")
                           .arg(parseError.offset)
                           .arg(parseError.errorString());
        return result;
    }
    if (!document.isObject()) {
        result.error = QStringLiteral("工程文件格式损坏：根节点不是 JSON 对象。");
        return result;
    }

    const QJsonObject root = document.object();
    // 先认门：format 不符的文件（例如随手选的 .json）绝不能按工程读，否则
    // 用户会看到「打开了一个空工作区」这种比报错更糟的结果。
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(kFormatId)) {
        result.error = QStringLiteral("不是 OSM Workbench 工程文件（缺少 format 标识 %1）。")
                           .arg(QLatin1String(kFormatId));
        return result;
    }

    const QJsonValue versionValue = root.value(QStringLiteral("formatVersion"));
    const int version = versionValue.isDouble() ? versionValue.toInt() : 0;
    if (version < 1) {
        result.error = QStringLiteral("工程文件缺少有效的 formatVersion，无法确认格式版本。");
        return result;
    }
    if (version > kFormatVersion) {
        // 更高版本可能是后续程序写的：尽量按已知字段读，但要如实告知
        result.warnings.append(
            QStringLiteral("工程文件由更新版本的程序保存（格式版本 %1，本程序支持到 %2），"
                           "仅读取已识别的字段。")
                .arg(version)
                .arg(kFormatVersion));
    }

    Project &project = result.project;
    project.savedAt = root.value(QStringLiteral("savedAt")).toString();
    project.applicationVersion = root.value(QStringLiteral("applicationVersion")).toString();

    const QJsonObject workspace = root.value(QStringLiteral("workspace")).toObject();
    const QJsonValue layersValue = workspace.value(QStringLiteral("layers"));
    if (layersValue.isArray()) {
        const QJsonArray layers = layersValue.toArray();
        for (int i = 0; i < layers.size(); ++i) {
            const QJsonObject entry = layers.at(i).toObject();

            // 先判类型：数据库图层没有文件路径，不能先按 path 过滤掉
            const QString kind =
                entry.value(QStringLiteral("kind")).toString(QLatin1String(kLayerKindOsmFile));

            if (kind == QLatin1String(kLayerKindDatabase)) {
                Layer layer;
                layer.kind = kind;
                layer.id = entry.value(QStringLiteral("id")).toString();
                layer.path = normalized(entry.value(QStringLiteral("path")).toString());
                layer.absolutePath =
                    normalized(entry.value(QStringLiteral("absolutePath")).toString());
                layer.visible = optionalBool(entry, QStringLiteral("visible"), true);
                layer.database = readDatabaseSource(entry.value(QStringLiteral("database")).toObject());
                layer.style = entry.value(QStringLiteral("style")).toObject();

                // 半截条目（手改坏了、或别的程序写的）宁可跳过并说明，也不要
                // 留下一个「打开就报错」的图层
                if (!layer.database.isValid()) {
                    result.warnings.append(
                        QStringLiteral("第 %1 个数据库图层缺少 provider/table 字段，已跳过。")
                            .arg(i + 1));
                    continue;
                }
                if (layer.database.isSqlite() && layer.path.isEmpty()) {
                    result.warnings.append(
                        QStringLiteral("第 %1 个 SQLite 图层缺少 path 字段，已跳过。").arg(i + 1));
                    continue;
                }
                if (layer.id.isEmpty()) {
                    // id 只用于回查活动图层与去重；缺失时给一个稳定替代值
                    layer.id = QStringLiteral("db:%1|%2|%3|%4")
                                   .arg(layer.database.provider,
                                        layer.database.database.isEmpty()
                                            ? layer.path
                                            : layer.database.database,
                                        layer.database.schema.isEmpty()
                                            ? layer.database.table
                                            : layer.database.schema + QLatin1Char('.')
                                                  + layer.database.table,
                                        layer.database.geometryColumn);
                }
                project.layers.append(layer);
                continue;
            }

            if (kind != QLatin1String(kLayerKindOsmFile)) {
                // v1 程序读到数据库图层也走这里：明确跳过并记录，而不是当成
                // OSM 文件硬解析
                result.warnings.append(
                    QStringLiteral("第 %1 个图层类型「%2」本版本不支持，已跳过。")
                        .arg(i + 1)
                        .arg(kind));
                continue;
            }

            const QString path = entry.value(QStringLiteral("path")).toString();
            if (path.isEmpty()) {
                result.warnings.append(
                    QStringLiteral("第 %1 个图层缺少 path 字段，已跳过。").arg(i + 1));
                continue;
            }

            Layer layer;
            layer.path = normalized(path);
            layer.absolutePath = normalized(entry.value(QStringLiteral("absolutePath")).toString());
            layer.visible = optionalBool(entry, QStringLiteral("visible"), true);
            const QJsonObject elements = entry.value(QStringLiteral("elements")).toObject();
            layer.nodes = optionalBool(elements, QStringLiteral("nodes"), true);
            layer.ways = optionalBool(elements, QStringLiteral("ways"), true);
            layer.relations = optionalBool(elements, QStringLiteral("relations"), true);
            // 样式是「可选的显示配置」：解析失败不该拦住工程打开，交给 app 层
            // 按内置默认样式兜底，因此这里只做类型检查
            const QJsonValue styleValue = entry.value(QStringLiteral("style"));
            if (styleValue.isObject())
                layer.style = styleValue.toObject();
            else if (!styleValue.isUndefined() && !styleValue.isNull())
                result.warnings.append(QStringLiteral("第 %1 个图层的样式字段格式无效，已使用默认样式。")
                                           .arg(i + 1));
            if (!readQualityOptions(entry.value(QStringLiteral("qualityScoring")), &layer.qualityOptions, filePath))
                result.warnings.append(QStringLiteral("第 %1 个图层的评分参数无效或版本不支持，已恢复通用默认方案。")
                    .arg(i + 1));
            project.layers.append(layer);
        }
    }

    // 活动图层只在「确实指向一个读入的图层」时才保留：源文件缺失被跳过的图层
    // 不该继续占据活动状态。数据库图层没有路径，用 id 作为键。
    const QString active = workspace.value(QStringLiteral("activeLayer")).toString();
    if (!active.isEmpty()) {
        const QString wanted = normalized(active);
        bool matched = false;
        for (const Layer &layer : std::as_const(project.layers)) {
            if (layer.key() == active || (!layer.path.isEmpty() && layer.path == wanted)) {
                matched = true;
                break;
            }
        }
        if (matched)
            project.activeLayer = active;
        else
            result.warnings.append(QStringLiteral("工程记录的当前图层「%1」不在图层列表中，已忽略。")
                                       .arg(active));
    }

    return result;
}

bool write(const QString &filePath, const Project &project, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    if (filePath.isEmpty())
        return fail(QStringLiteral("工程文件路径为空。"));

    QJsonArray layers;
    for (const Layer &layer : project.layers) {
        QJsonObject entry;
        if (layer.isDatabase()) {
            const DatabaseSource &db = layer.database;
            entry.insert(QStringLiteral("kind"), QLatin1String(kLayerKindDatabase));
            if (!layer.id.isEmpty())
                entry.insert(QStringLiteral("id"), layer.id);
            // SQLite 的库文件路径与 OSM 文件图层共用同一套相对路径规则
            if (!layer.path.isEmpty())
                entry.insert(QStringLiteral("path"), layer.path);
            if (!layer.absolutePath.isEmpty())
                entry.insert(QStringLiteral("absolutePath"), layer.absolutePath);
            entry.insert(QStringLiteral("visible"), layer.visible);
            if (!layer.style.isEmpty())
                entry.insert(QStringLiteral("style"), layer.style);

            QJsonObject source;
            source.insert(QStringLiteral("provider"), db.provider);
            source.insert(QStringLiteral("host"), db.host);
            source.insert(QStringLiteral("port"), db.port);
            source.insert(QStringLiteral("database"), db.database);
            source.insert(QStringLiteral("user"), db.userName);
            if (!db.schema.isEmpty())
                source.insert(QStringLiteral("schema"), db.schema);
            source.insert(QStringLiteral("table"), db.table);
            if (!db.geometryColumn.isEmpty())
                source.insert(QStringLiteral("geometryColumn"), db.geometryColumn);
            if (!db.keyColumn.isEmpty())
                source.insert(QStringLiteral("keyColumn"), db.keyColumn);
            if (!db.crsAuthId.isEmpty())
                source.insert(QStringLiteral("crs"), db.crsAuthId);
            // 密码永远不落盘：这里连字段都不写，避免有人从工程文件里读到它
            entry.insert(QStringLiteral("database"), source);
            layers.append(entry);
            continue;
        }

        QJsonObject elements;
        elements.insert(QStringLiteral("nodes"), layer.nodes);
        elements.insert(QStringLiteral("ways"), layer.ways);
        elements.insert(QStringLiteral("relations"), layer.relations);

        entry.insert(QStringLiteral("kind"), QLatin1String(kLayerKindOsmFile));
        entry.insert(QStringLiteral("path"), layer.path);
        if (!layer.absolutePath.isEmpty())
            entry.insert(QStringLiteral("absolutePath"), layer.absolutePath);
        entry.insert(QStringLiteral("visible"), layer.visible);
        entry.insert(QStringLiteral("elements"), elements);
        if (!layer.style.isEmpty())
            entry.insert(QStringLiteral("style"), layer.style);
        // Validate before opening QSaveFile so invalid options preserve an existing project.
        const auto qualityError = qa::validateQualityOptions(layer.qualityOptions);
        if (!qualityError.isEmpty()) return fail(QStringLiteral("图层 %1 的评分参数无效：%2")
            .arg(layer.path, qualityError));
        auto normalizedOptions = layer.qualityOptions;
        double weightSum = 0; for (double weight : normalizedOptions.weights) weightSum += weight;
        for (double &weight : normalizedOptions.weights) weight /= weightSum;
        if (!qa::validateQualityOptions(normalizedOptions).isEmpty())
            return fail(QStringLiteral("图层 %1 的评分权重在归一化后无效。").arg(layer.path));
        entry.insert(QStringLiteral("qualityScoring"), writeQualityOptions(layer.qualityOptions, filePath));
        layers.append(entry);
    }

    QJsonObject workspace;
    if (!project.activeLayer.isEmpty())
        workspace.insert(QStringLiteral("activeLayer"), project.activeLayer);
    workspace.insert(QStringLiteral("layers"), layers);

    QJsonObject root;
    root.insert(QStringLiteral("application"), QStringLiteral("OSM Workbench"));
    root.insert(QStringLiteral("applicationVersion"), project.applicationVersion);
    root.insert(QStringLiteral("format"), QLatin1String(kFormatId));
    root.insert(QStringLiteral("formatVersion"), kFormatVersion);
    root.insert(QStringLiteral("savedAt"),
                project.savedAt.isEmpty()
                    ? QDateTime::currentDateTime().toString(Qt::ISODate)
                    : project.savedAt);
    root.insert(QStringLiteral("workspace"), workspace);

    // 缩进 2 空格 + UTF-8 无 BOM：既是合法 JSON，也便于人工查看与版本管理
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Indented);

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return fail(QStringLiteral("无法写入工程文件：%1\n%2")
                        .arg(normalized(filePath), file.errorString()));
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return fail(QStringLiteral("写入工程文件失败：%1\n%2")
                        .arg(normalized(filePath), file.errorString()));
    }
    // commit() 才真正落盘（内部 rename）；不检查返回值等于放弃了错误处理
    if (!file.commit())
        return fail(QStringLiteral("保存工程文件失败：%1\n%2")
                        .arg(normalized(filePath), file.errorString()));

    if (error)
        error->clear();
    return true;
}

QString resolveLayerPath(const QString &projectFilePath, const Layer &layer, QString *attempted)
{
    const QString baseDir = QFileInfo(projectFilePath).absolutePath();
    const QString stored = normalized(layer.path);

    // 首选：相对路径按工程文件所在目录解析（绝对路径则原样）
    const QString primary = QDir::isAbsolutePath(stored) ? stored : QDir(baseDir).absoluteFilePath(stored);
    if (attempted)
        *attempted = normalized(primary);
    if (QFileInfo(primary).isFile())
        return absoluteOf(primary);

    // 兜底：工程文件被单独拷贝到别处时，用保存当时的绝对路径再试一次
    if (!layer.absolutePath.isEmpty()) {
        const QString fallback = normalized(layer.absolutePath);
        if (attempted && !QDir::isAbsolutePath(stored))
            *attempted = QStringLiteral("%1（或 %2）").arg(normalized(primary), fallback);
        if (QFileInfo(fallback).isFile())
            return absoluteOf(fallback);
    }

    return {};
}

Layer makeLayer(const QString &projectFilePath, const QString &absoluteLayerPath, bool visible,
                bool nodes, bool ways, bool relations)
{
    Layer layer;
    const QString absolute = absoluteOf(absoluteLayerPath);
    const QString baseDir = QFileInfo(projectFilePath).absolutePath();

    QString relative = QDir(baseDir).relativeFilePath(absolute);
    relative = normalized(relative);
    // 跨盘符时 relativeFilePath() 会直接返回绝对路径，此时相对与绝对没区别
    layer.path = QDir::isAbsolutePath(relative) ? absolute : relative;
    layer.absolutePath = absolute;
    layer.visible = visible;
    layer.nodes = nodes;
    layer.ways = ways;
    layer.relations = relations;
    return layer;
}

Layer makeDatabaseLayer(const QString &projectFilePath, const DatabaseSource &source,
                        const QString &id, const QString &sqliteAbsPath, bool visible)
{
    Layer layer;
    layer.kind = QLatin1String(kLayerKindDatabase);
    layer.id = id;
    layer.visible = visible;
    layer.database = source;

    if (source.isSqlite() && !sqliteAbsPath.isEmpty()) {
        // SQLite 的库文件就是图层的数据来源，和 OSM 文件一样走相对路径换算
        const Layer fileLike = makeLayer(projectFilePath, sqliteAbsPath, visible);
        layer.path = fileLike.path;
        layer.absolutePath = fileLike.absolutePath;
    }
    return layer;
}

} // namespace osm::project
