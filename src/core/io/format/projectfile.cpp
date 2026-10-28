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

// 读一个可选的布尔字段：类型不符时用默认值，不报错
bool optionalBool(const QJsonObject &object, const QString &key, bool fallback)
{
    const QJsonValue value = object.value(key);
    return value.isBool() ? value.toBool() : fallback;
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
            const QString path = entry.value(QStringLiteral("path")).toString();
            if (path.isEmpty()) {
                result.warnings.append(
                    QStringLiteral("第 %1 个图层缺少 path 字段，已跳过。").arg(i + 1));
                continue;
            }

            // 图层类型判别：v1 只认 osm-file。别的类型（数据库图层等）留给后续
            // 版本实现，这里明确跳过并记录，而不是当成 OSM 文件硬解析。
            const QString kind = entry.value(QStringLiteral("kind")).toString();
            if (!kind.isEmpty() && kind != QLatin1String(kLayerKindOsmFile)) {
                result.warnings.append(
                    QStringLiteral("第 %1 个图层类型「%2」本版本不支持，已跳过：%3")
                        .arg(i + 1)
                        .arg(kind, path));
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
            project.layers.append(layer);
        }
    }

    // 活动图层只在「确实指向一个读入的图层」时才保留：源文件缺失被跳过的图层
    // 不该继续占据活动状态。
    const QString active = workspace.value(QStringLiteral("activeLayer")).toString();
    if (!active.isEmpty()) {
        const QString wanted = normalized(active);
        bool matched = false;
        for (const Layer &layer : std::as_const(project.layers)) {
            if (layer.path == wanted) {
                matched = true;
                break;
            }
        }
        if (matched)
            project.activeLayer = wanted;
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
        QJsonObject elements;
        elements.insert(QStringLiteral("nodes"), layer.nodes);
        elements.insert(QStringLiteral("ways"), layer.ways);
        elements.insert(QStringLiteral("relations"), layer.relations);

        QJsonObject entry;
        entry.insert(QStringLiteral("kind"), QLatin1String(kLayerKindOsmFile));
        entry.insert(QStringLiteral("path"), layer.path);
        if (!layer.absolutePath.isEmpty())
            entry.insert(QStringLiteral("absolutePath"), layer.absolutePath);
        entry.insert(QStringLiteral("visible"), layer.visible);
        entry.insert(QStringLiteral("elements"), elements);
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

} // namespace osm::project
