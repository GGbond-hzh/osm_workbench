#include "agent/workbenchagent.h"
#include "appcontroller.h"
#include "featuresearch.h"
#include "osmfileutil.h"
#include "plugin/pluginmanager.h"
#include "plugin/referencegallery.h"
#include "plugin/mcptools.h"
#include "agent/mcpcommon.h"
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QSet>
#include "ui/actionregistry.h"
#include "ui/widgets/mapcanvaswidget.h"

#include <QAction>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPixmap>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#include <cmath>

namespace app {
namespace {
QJsonObject schema(const QJsonObject &fields)
{
    QJsonObject properties;
    for (auto it = fields.begin(); it != fields.end(); ++it) {
        // A plain string declares a primitive field; an object is an embedded
        // JSON Schema (arrays of records etc.). Inputs stay primitive strings.
        properties.insert(it.key(), it.value().isString()
            ? QJsonValue(QJsonObject{{"type", it.value().toString()}})
            : it.value());
    }
    return {{"type","object"}, {"properties",properties},
            {"required",QJsonArray::fromStringList(fields.keys())}, {"additionalProperties",false}};
}

QJsonObject error(const QString &message)
{
    return {{"ok",false},{"message",message}};
}

QJsonObject stringField() { return {{"type","string"}}; }
QJsonObject integerField() { return {{"type","integer"}}; }
QJsonObject numberField() { return {{"type","number"}}; }
QJsonObject booleanField() { return {{"type","boolean"}}; }

bool matchesSchema(const QJsonValue &value, const QJsonObject &schema)
{
    const QString type = schema.value("type").toString();
    if (type=="string") return value.isString();
    if (type=="number") return value.isDouble() && std::isfinite(value.toDouble());
    if (type=="integer") {
        if (!value.isDouble()) return false;
        const double number = value.toDouble();
        return std::isfinite(number) && std::floor(number)==number
               && std::fabs(number)<=9007199254740992.0;
    }
    if (type=="boolean") return value.isBool();
    if (type=="array") {
        if (!value.isArray()) return false;
        const QJsonObject items = schema.value("items").toObject();
        if (items.isEmpty()) return true;
        for (const auto &item : value.toArray())
            if (!matchesSchema(item, items)) return false;
        return true;
    }
    if (type=="object") {
        if (!value.isObject()) return false;
        const auto object = value.toObject();
        const QJsonObject properties = schema.value("properties").toObject();
        const QJsonValue extra = schema.value("additionalProperties");
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (properties.contains(it.key())) {
                if (!matchesSchema(it.value(), properties.value(it.key()).toObject())) return false;
            } else if (extra.isObject()) {
                if (!matchesSchema(it.value(), extra.toObject())) return false;
            } else return false;
        }
        for (const auto &required : schema.value("required").toArray())
            if (!object.contains(required.toString())) return false;
        return true;
    }
    return false;
}

// Tag object ({"key":"value"}) -> OSM tag list. Mirrors the rules enforced by
// applyEdit so obvious mistakes fail before the background edit task starts.
bool tagsFromObject(const QJsonValue &value, QVector<osm::Tag> *tags, QString *message)
{
    const auto object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString key = it.key();
        const QString val = it.value().toString();
        if (key.isEmpty() || key != key.trimmed() || key.contains(' ') || key.contains('=')) {
            *message = QString("标签键无效：%1（不能为空、首尾不能有空格、不能包含空格或 =）").arg(key);
            return false;
        }
        if (val.trimmed().isEmpty()) {
            *message = QString("标签「%1」的值不能为空；要删除标签请从 tags 中去掉该键。").arg(key);
            return false;
        }
        tags->append({key, val});
    }
    return true;
}

int layerForType(const QString &type)
{
    return QStringList{"node","way","relation"}.indexOf(type);
}

QString typeForLayer(int layer)
{
    return QStringList{"node","way","relation"}.value(layer);
}
}

WorkbenchAgent::WorkbenchAgent(AppController *ctrl, MapCanvasWidget *map,
                               const QHash<QString, QAction *> &commands, Dispatch route)
    : controller(ctrl), canvas(map), actions(commands), dispatch(std::move(route))
{
    const QJsonObject view{{"zoom","number"}};
    const QJsonObject identity{{"id","string"},{"type","string"},{"layerId","string"}};
    const QJsonObject dialog{{"command","string"},{"dispatched","boolean"}};
    const QJsonObject layerItem{
        {"type","object"},
        {"properties",QJsonObject{{"id",stringField()},{"name",stringField()},{"kind",stringField()},
            {"featureCount",integerField()},{"visible",booleanField()},{"active",booleanField()},
            {"modified",booleanField()}}},
        {"required",QJsonArray{"id","name","kind","featureCount","visible","active","modified"}}};
    const QJsonObject tagItem{
        {"type","object"},
        {"properties",QJsonObject{{"key",stringField()},{"value",stringField()}}},
        {"required",QJsonArray{"key","value"}}};
    const QJsonObject matchItem{
        {"type","object"},
        {"properties",QJsonObject{{"id",stringField()},{"type",stringField()},
            {"layerId",stringField()},{"name",stringField()}}},
        {"required",QJsonArray{"id","type","layerId","name"}}};
    const auto arrayOf = [](const QJsonObject &items) {
        return QJsonObject{{"type","array"},{"items",items}};
    };
    const QJsonObject tagsInput{
        {"type","object"},{"additionalProperties",QJsonObject{{"type","string"}}}};
    const QJsonObject memberItem{
        {"type","object"},
        {"properties",QJsonObject{{"type",stringField()},{"ref",stringField()},{"role",stringField()}}},
        {"required",QJsonArray{"type","ref","role"}}};
    const QJsonObject editAppliedOutput{
        {"type","string"},{"id","string"},{"editing","boolean"},{"canUndo","boolean"},
        {"canRedo","boolean"},{"undoDepth","integer"},{"redoDepth","integer"},
        {"label","string"},{"undone","boolean"}};
    const QJsonObject coordinateItem{
        {"type","object"},
        {"properties",QJsonObject{{"lon",numberField()},{"lat",numberField()}}},
        {"required",QJsonArray{"lon","lat"}}};
    const QJsonObject coordinatesSchema = arrayOf(coordinateItem);
    // Native tools and the legacy reference-gallery adapter keep stable ids.
    catalog = {
        {"selection.read", "查看选区",
         Effect::Read, {{"id","string"},{"type","string"},{"layerId","string"},{"name","string"}}, {}, {},
         "读取当前选中地物的图层 ID、类型、字符串 ID 与名称；没有选区时失败。"},
        {"selection.tags", "读取选区标签",
         Effect::Read, {{"id","string"},{"type","string"},{"layerId","string"},{"name","string"},
            {"tagCount","integer"},{"tags",arrayOf(tagItem)}}, {}, {},
         "读取当前选中地物的全部 OSM 标签（键值对）；没有选区时失败。"},
        {"selection.select", "选中并定位地物",
         Effect::View, {{"id","string"},{"type","string"},{"layerId","string"},{"name","string"},
            {"zoom","number"}}, {}, identity,
         "按 id/type/layerId（可取自 feature.search 或 selection.read）选中地物并把地图定位到它。"},
        {"selection.focus", "定位选中地物",
         Effect::View, view, {}, identity,
         "把当前选中地物移到视野中央；id/type/layerId 必须与当前选区一致，否则失败。"},
        {"workspace.summary", "查看工作区", Effect::Read,
         {{"files","integer"},{"vectors","integer"},{"editing","boolean"}}, {}, {},
         "返回文件图层数、数据库图层数与是否处于编辑状态。"},
        {"layer.list", "列出图层", Effect::Read,
         {{"count","integer"},{"activeLayerId","string"},{"layers",arrayOf(layerItem)}}, {}, {},
         "列出当前工作区的全部图层：id、名称、类型（file/vector）、要素数、可见性、是否激活、是否有未导出修改。"},
        {"feature.search", "检索地物", Effect::Read,
         {{"query","string"},{"count","integer"},{"truncated","boolean"},{"matches",arrayOf(matchItem)}},
         {}, {{"query","string"}},
         "在已加载的文件图层中按名称、纯数字 ID 或 key=value 检索地物，最多返回 20 条匹配；配合 selection.select 定位。"},
        {"qa.summary", "查看质检摘要", Effect::Read,
         {{"topologyChecked","boolean"},{"topologyIssues","integer"},{"confirmedBroken","integer"},
            {"isolatedNodes","integer"},{"duplicateGroups","integer"},{"attributesChecked","boolean"},
            {"attributeIssues","integer"},{"qualityAvailable","boolean"},{"qualityTotal","number"},
            {"cleanAvailable","boolean"},{"editing","boolean"},{"busy","boolean"}}, {}, {},
         "汇总当前工作区已有的拓扑检查、属性检查与质量评分结果及清洗报告是否可用；不会触发新的检查任务。"},
        {"view.snapshot", "地图截图", Effect::Read,
         {{"path","string"},{"width","integer"},{"height","integer"}}, {}, {},
         "抓取当前地图画布显示内容保存为临时 PNG 文件，返回本机文件路径与宽高。"},
        {"view.zoomin", "放大一级", Effect::View, view, {}, {}, "把地图放大一级。"},
        {"view.zoomout", "缩小一级", Effect::View, view, {}, {}, "把地图缩小一级。"},
        {"view.zoomfit", "显示全图", Effect::View, view, {}, {}, "缩放地图以显示工作区全部内容。"},
        {"view.center", "定位到经纬度", Effect::View,
         {{"lon","number"},{"lat","number"},{"spanMeters","number"}}, {},
         {{"lon","number"},{"lat","number"},{"spanMeters","number"}},
         "把地图视野定位到指定 WGS84 经纬度（lon、lat 单位为度；spanMeters 为显示范围边长，10～200000 米），新建的空白图层也用它确定编辑区域。"},
        {"edit.state", "查看编辑状态", Effect::Read,
         {{"editing","boolean"},{"busy","boolean"},{"canUndo","boolean"},{"canRedo","boolean"},
            {"undoDepth","integer"},{"redoDepth","integer"},{"activeLayerId","string"}}, {}, {},
         "返回是否处于编辑会话、忙碌状态、撤销/重做可用步数与当前激活图层 ID。"},
        {"element.read", "读取要素", Effect::Read,
         {{"type","string"},{"id","string"},{"exists","boolean"},{"editing","boolean"},
            {"tagCount","integer"},{"tags",arrayOf(tagItem)},{"lon","number"},{"lat","number"},
            {"nodeIds",arrayOf(QJsonObject{{"type","integer"}})},
            {"members",arrayOf(memberItem)}}, {}, {{"type",stringField()},{"id",integerField()}},
         "按类型（node/way/relation）与整数 ID 读取当前数据中的一个要素：标签；节点返回经纬度，路径返回引用节点 ID 列表，关系返回成员列表。"},
        {"edit.begin", "开始编辑", Effect::Edit, {{"editing","boolean"}}, {}, {},
         "开始当前激活文件图层的编辑会话（首次会准备完整数据，可能需要一点时间）。修改只作用于工作区，源文件不会被覆盖。"},
        {"edit.end", "结束编辑", Effect::Edit, {{"editing","boolean"}}, {}, {},
         "结束编辑会话：工作区修改保留在内存图层中，可导出保存；撤销历史清空。"},
        {"edit.create_node", "新建节点", Effect::Edit, editAppliedOutput, {},
         {{"lon",numberField()},{"lat",numberField()},{"tags",tagsInput}},
         "在编辑会话中新建节点（经纬度 + 标签对象，tags 传 {} 表示无标签）；返回新节点的负数 ID。"},
        {"edit.create_way", "新建路径", Effect::Edit, editAppliedOutput, {},
         {{"nodeIds",arrayOf(QJsonObject{{"type","integer"}})},{"tags",tagsInput}},
         "在编辑会话中用已有节点 ID 列表新建路径（至少 2 个节点）与标签；新路径返回负数 ID。"},
        {"edit.create_line", "按坐标新建路径", Effect::Edit, editAppliedOutput, {},
         {{"coordinates",coordinatesSchema},{"tags",tagsInput}},
         "按经纬度坐标序列（[{lon,lat},...]，至少 2 个不同点）一步新建路径并自动创建其节点，适合道路、河流等线状地物。"},
        {"edit.create_area", "按坐标新建区域", Effect::Edit, editAppliedOutput, {},
         {{"coordinates",coordinatesSchema},{"tags",tagsInput}},
         "按经纬度坐标序列（[{lon,lat},...]，至少 3 个不同点）一步新建闭合区域（自动闭合、补 area=yes）并自动创建其节点，适合建筑、水体、绿地等面状地物。"},
        {"edit.move_node", "移动节点", Effect::Edit, editAppliedOutput, {},
         {{"id",integerField()},{"lon",numberField()},{"lat",numberField()}},
         "把已有节点移动到新的经纬度，保留原有标签。"},
        {"edit.set_tags", "修改标签", Effect::Edit, editAppliedOutput, {},
         {{"type",stringField()},{"id",integerField()},{"tags",tagsInput}},
         "用给定的标签对象整体替换一个节点/路径/关系的标签（传 {} 表示清空全部标签）。"},
        {"edit.delete", "删除要素", Effect::Edit, editAppliedOutput, {},
         {{"type",stringField()},{"id",integerField()}},
         "删除指定节点、路径或关系；被关系引用的要素、或删除后会让路径不足节点的操作会被拒绝。"},
        {"edit.undo", "撤销编辑", Effect::Edit, editAppliedOutput, {}, {}, "撤销编辑会话中的上一步修改。"},
        {"edit.redo", "重做编辑", Effect::Edit, editAppliedOutput, {}, {}, "重做编辑会话中刚被撤销的修改。"},
        {"layer.new", "新建空白 OSM 文件图层", Effect::File,
         {{"layerId","string"},{"path","string"},{"name","string"},{"featureCount","integer"}}, {},
         {{"path",stringField()}},
         "在指定路径创建一个空白 OSM XML（.osm）文件并加载为新的文件图层（自动激活）；目标文件必须不存在，当前不能处于编辑会话，父目录必须已存在。"},
        {"layer.export", "导出图层", Effect::File,
         {{"path","string"},{"format","string"},{"nodes","integer"},{"ways","integer"},
            {"relations","integer"},{"workspaceLayers","integer"},{"bytes","integer"},
            {"elapsedMs","number"}}, {}, {{"layerId",stringField()},{"path",stringField()}},
         "把指定文件图层按当前工作区数据（含已应用编辑）导出到本机文件；格式按后缀：.osm（OSM XML）、.osmx、.json、.geojson、.sqlite、.osmnav。目标文件必须不存在且不能是工作区源文件。"},
        {"loomscape.gallery", "读取当前地物图库", Effect::Read,
         {{"count","integer"},{"images",arrayOf(QJsonObject{{"type","object"}})}},
         "org.osmworkbench.loomscape",identity,
         "使用 selection.read 的 layerId、type 和 id，列出当前地物图片的 hash、标题、描述、用途和部位，不返回原图或路径。"},
        {"loomscape.attach", "关联本地图片", Effect::File,
         {{"hash","string"},{"added","boolean"}}, "org.osmworkbench.loomscape",
         {{"layerId","string"},{"type","string"},{"id","string"},{"path","string"}},
         "将用户指定的本地图片绝对路径关联到当前地物。先调用 selection.read，不覆盖已有标注。"},
        {"loomscape.link", "复用已关联图片", Effect::Edit,
         {{"hash","string"},{"added","boolean"}}, "org.osmworkbench.loomscape",
         {{"layerId","string"},{"type","string"},{"id","string"},{"hash","string"}},
         "将 loomscape.gallery 返回的图片 hash 关联到同图层当前选中的地物，不修改原关联。"},
    };
    QSet<QString> names;
    for (const auto &tool : catalog) names.insert(mcpToolName(tool.id));
    auto add = [&](Tool tool) {
        static const QRegularExpression valid("^[A-Za-z0-9_-]{1,64}$");
        QString name=mcpToolName(tool.id);
        if (!valid.match(name).hasMatch() || names.contains(name)) {
            const auto key=(tool.plugin+"/"+tool.command+"/"+tool.method).toUtf8();
            name="plugin_"+QString::fromLatin1(QCryptographicHash::hash(key,QCryptographicHash::Sha256).toHex().left(24));
            if (names.contains(name)) return;
            tool.id=name;
        }
        names.insert(name);
        catalog.append(tool);
    };
    auto ids=commands.keys();
    ids.sort();
    const auto &registry=ActionRegistry::instance();
    for (const auto &entry : PluginManager::instance().entries()) {
        if (entry.status!=PluginManager::Status::Loaded || !entry.instance || entry.id.isEmpty()) continue;
        for (const auto &id : ids) {
            if (registry.ownerFile(id)!=entry.file || !registry.hasHandler(id)) continue;
            auto *action=commands.value(id);
            if (!action) continue;
            add({id,action->text(),Effect::Plugin,dialog,entry.id,{},
                 action->statusTip()+" 调用插件已注册的命令，可能打开交互窗口。",id,entry.file});
        }
        auto *provider=dynamic_cast<core::plugin::McpToolsV1 *>(entry.instance.data());
        if (!provider) continue;
        QSet<QString> methods;
        for (const auto &spec : provider->mcpTools()) {
            if (spec.name.isEmpty() || methods.contains(spec.name)) continue;
            methods.insert(spec.name);
            add({entry.id+"."+spec.name,spec.title,Effect::Plugin,spec.outputs,entry.id,
                 spec.inputs,spec.description,{},entry.file,spec.name});
        }
    }
}

static core::plugin::ReferenceGalleryV1 *galleryProvider()
{
    const auto owner = ActionRegistry::instance().ownerFile("org.osmworkbench.loomscape.bind");
    for (const auto &entry : PluginManager::instance().entries())
        if (entry.file==owner && entry.id=="org.osmworkbench.loomscape"
            && entry.status==PluginManager::Status::Loaded)
            return dynamic_cast<core::plugin::ReferenceGalleryV1 *>(entry.instance.data());
    return nullptr;
}

bool WorkbenchAgent::available(const Tool &tool) const
{
    if (tool.plugin.isEmpty() && (tool.effect==Effect::Read || tool.effect==Effect::Edit || tool.effect==Effect::File)) return true;
    // No QAction exists for these view tools: they are driven by the agent with
    // validated identity arguments, so availability is about the workspace.
    if (tool.id=="selection.select") return true;
    if (tool.id=="view.center") return true;
    if (tool.id=="selection.focus") return canvas->selectedElement().valid();
    const bool gallery = tool.plugin=="org.osmworkbench.loomscape" && tool.effect!=Effect::Plugin;
    const auto command = gallery ? QStringLiteral("org.osmworkbench.loomscape.bind")
                                 : tool.command.isEmpty() ? tool.id : tool.command;
    auto *action = actions.value(command);
    if (tool.method.isEmpty() && (!action || !action->isEnabled())) return false;
    if (tool.plugin.isEmpty()) return tool.effect==Effect::View;

    const auto &registry = ActionRegistry::instance();
    const auto owner = tool.method.isEmpty() ? registry.ownerFile(command) : tool.providerFile;
    if (tool.method.isEmpty() && !registry.hasHandler(command)) return false;
    if (owner.isEmpty() || !QFileInfo(owner).isFile() ||
        (!tool.providerFile.isEmpty() && owner!=tool.providerFile)) return false;
    // The manager retains DLLs until exit. Revoke the Agent's capability as soon
    // as the normal settings dialog marks a file for removal or disables it.
    const QSettings settings;
    if (settings.value("plugins/disabled").toStringList().contains(tool.plugin)
        || settings.value("plugins/pendingRemove").toStringList().contains(owner)) return false;
    const auto &manager = PluginManager::instance();
    if (manager.disabledIds().contains(tool.plugin)) return false;
    if (gallery) {
        auto *provider = galleryProvider();
        return provider && provider->galleryReady();
    }
    for (const auto &entry : manager.entries()) {
        if (entry.file==owner && entry.id==tool.plugin && entry.instance && entry.status==PluginManager::Status::Loaded)
            return true;
    }
    return false;
}

const WorkbenchAgent::Tool *WorkbenchAgent::lookup(const QString &id) const
{
    for (const auto &tool : catalog)
        if (tool.id==id && available(tool)) return &tool;
    return nullptr;
}

QJsonArray WorkbenchAgent::tools() const
{
    QJsonArray items;
    for (const auto &tool : catalog) {
        if (!available(tool)) continue;
        const char *effect = tool.effect==Effect::Read ? "read" :
                             tool.effect==Effect::View ? "view" :
                             tool.effect==Effect::Edit ? "edit" :
                             tool.effect==Effect::File ? "file" : "plugin";
        items.append(QJsonObject{{"id",tool.id}, {"title",tool.title},
            {"summary",tool.summary},
            {"source",tool.plugin.isEmpty() ? QString("native") : tool.plugin},
            {"inputSchema",schema(tool.inputs)}, {"outputSchema",schema(tool.outputs)}, {"effect",effect}});
    }
    return items;
}

QJsonObject WorkbenchAgent::call(const QString &id, const QJsonObject &arguments) const
{
    const auto *tool = lookup(id);
    if (!tool) return error("工具未授权、已禁用或不可用。");
    if (arguments.keys()!=tool->inputs.keys()) return error("工具输入缺失或包含未知参数。");
    for (auto it = arguments.begin(); it!=arguments.end(); ++it) {
        const QJsonValue spec = tool->inputs.value(it.key());
        const QJsonObject fieldSchema = spec.isString()
            ? QJsonObject{{"type", spec.toString()}} : spec.toObject();
        if (!matchesSchema(it.value(), fieldSchema))
            return error(QString("工具参数「%1」类型无效。").arg(it.key()));
    }
    if (controller->busy() && id!="edit.state") return error("工作区正忙，请稍后重试。");
    QJsonObject output;
    QString message;
    if (tool->effect==Effect::Plugin) {
        if (tool->method.isEmpty()) {
            dispatch(tool->command);
            output={{"command",tool->command},{"dispatched",true}};
        } else {
            core::plugin::McpToolsV1 *provider=nullptr;
            for (const auto &entry : PluginManager::instance().entries())
                if (entry.file==tool->providerFile && entry.id==tool->plugin)
                    provider=dynamic_cast<core::plugin::McpToolsV1 *>(entry.instance.data());
            if (!provider) return error("插件工具已不可用。");
            const auto failure=provider->callMcp(tool->method,arguments,output);
            if (!failure.isEmpty()) return error(failure);
            if (!matchesSchema(output,schema(tool->outputs))) return error("插件返回值不符合工具声明。");
        }
        message="已调用插件 · "+tool->title;
    } else if (tool->plugin=="org.osmworkbench.loomscape") {
        auto *provider = galleryProvider();
        if (!provider) return error("图库不可用。");
        const auto failure = provider->galleryCall(id,arguments,output);
        if (!failure.isEmpty()) return error(failure);
        message = tool->title;
    } else if (id=="selection.read") {
        const auto s = canvas->selectedElement();
        if (!s.valid() || s.layer<0 || s.layer>2) return error("请先在地图上选择一个地物。");
        const QString type = QStringList{"node","way","relation"}.at(s.layer);
        const auto name = MapCanvasWidget::featureName(s);
        output = {{"id",QString::number(s.id())},{"type",type},{"layerId",s.fileId},{"name",name}};
        message = QString("选中 %1/%2  %3").arg(type,QString::number(s.id()),name);
    } else if (id=="selection.tags") {
        const auto s = canvas->selectedElement();
        if (!s.valid() || s.layer<0 || s.layer>2) return error("请先在地图上选择一个地物。");
        const QString type = QStringList{"node","way","relation"}.at(s.layer);
        QJsonArray tags;
        for (const auto &tag : s.tags())
            tags.append(QJsonObject{{"key",tag.key},{"value",tag.value}});
        output = {{"id",QString::number(s.id())},{"type",type},{"layerId",s.fileId},
                  {"name",MapCanvasWidget::featureName(s)},{"tagCount",int(tags.size())},{"tags",tags}};
        message = tags.isEmpty() ? QString("选中 %1/%2 没有标签。").arg(type,QString::number(s.id()))
                                 : QString("选中 %1/%2 共 %3 个标签。").arg(type,QString::number(s.id())).arg(tags.size());
    } else if (id=="selection.select") {
        const QString type = arguments["type"].toString();
        const int layer = QStringList{"node","way","relation"}.indexOf(type);
        if (layer<0) return error("地物类型必须是 node、way 或 relation。");
        bool numeric = false;
        const qint64 featureId = arguments["id"].toString().toLongLong(&numeric);
        if (!numeric) return error("地物 ID 必须是数字。");
        for (const auto &file : controller->fileLayers()) {
            if (file.id!=arguments["layerId"].toString() || !file.scene) continue;
            int index = -1;
            if (layer==0) {
                const auto found = file.scene->pointIds.indexOf(featureId);
                if (found>=0) index = int(found);
            } else {
                for (int i=0; i<file.scene->features.size(); ++i)
                    if (file.scene->features.at(i).id==featureId
                        && file.scene->features.at(i).layer==layer) { index = i; break; }
            }
            if (index<0) return error("在该图层中找不到指定地物。");
            const MapSelection selection{file.id, file.scene, layer, index};
            if (layer==0 && index>=file.scene->points.size()) return error("选中对象缺少坐标。");
            const auto rect = layer==0 ? QRectF(file.scene->points.at(index),QSizeF(0,0))
                                       : file.scene->features.at(index).bounds;
            const auto name = MapCanvasWidget::featureName(selection);
            canvas->selectFeature(selection);
            osm::Bounds bounds;
            bounds.valid = true;
            bounds.minLon = rect.left();
            bounds.maxLon = rect.right();
            bounds.minLat = rect.top();
            bounds.maxLat = rect.bottom();
            canvas->focusOnBounds(bounds, name);
            output = {{"id",QString::number(featureId)},{"type",type},{"layerId",file.id},
                      {"name",name},{"zoom",canvas->zoom()}};
            message = QString("已选中并定位 %1/%2  %3").arg(type,QString::number(featureId),name);
            return {{"ok",true},{"tool",id},{"output",output},{"message",message}};
        }
        return error("找不到指定图层。");
    } else if (id=="workspace.summary") {
        const int files = controller->fileLayers().size(), vectors = controller->vectorLayers().size();
        output = {{"files",files},{"vectors",vectors},{"editing",controller->editing()}};
        message = QString("文件图层 %1，矢量图层 %2，%3").arg(files).arg(vectors)
                  .arg(controller->editing() ? "正在编辑" : "未编辑");
    } else if (id=="layer.list") {
        QJsonArray layers;
        const QString active = controller->activeLayerId();
        for (const auto &file : controller->fileLayers()) {
            const qint64 count = file.scene
                ? qint64(file.scene->points.size()) + qint64(file.scene->features.size()) : 0;
            layers.append(QJsonObject{{"id",file.id},{"name",QFileInfo(file.path).fileName()},
                {"kind","file"},{"featureCount",count},{"visible",file.visible},
                {"active",file.id==active},{"modified",file.modified}});
        }
        for (const auto &layer : controller->vectorLayers())
            layers.append(QJsonObject{{"id",layer.id},{"name",layer.name},{"kind","vector"},
                {"featureCount",layer.featureCount},{"visible",layer.visible},
                {"active",layer.id==active},{"modified",false}});
        output = {{"count",int(layers.size())},{"activeLayerId",active},{"layers",layers}};
        message = QString("共 %1 个图层%2").arg(layers.size())
                  .arg(active.isEmpty() ? QString() : "，当前激活 "+active);
    } else if (id=="feature.search") {
        const QString query = arguments["query"].toString().trimmed();
        if (query.isEmpty()) return error("查询内容不能为空。");
        constexpr int limit = 20;
        QJsonArray matches;
        bool truncated = false;
        for (const auto &file : controller->fileLayers()) {
            if (!file.scene || matches.size()>=limit) {
                if (file.scene && matches.size()>=limit) {
                    const auto probe = searchFeatures(file.id, file.scene, query, 1);
                    if (!probe.isEmpty()) truncated = true;
                }
                continue;
            }
            const int remaining = limit - matches.size();
            const auto hits = searchFeatures(file.id, file.scene, query, remaining+1);
            if (hits.size()>remaining) truncated = true;
            for (int i=0; i<hits.size() && matches.size()<limit; ++i) {
                const auto &hit = hits.at(i);
                matches.append(QJsonObject{{"id",QString::number(hit.id)},
                    {"type",QStringList{"node","way","relation"}.value(hit.layer,"node")},
                    {"layerId",hit.fileId},{"name",hit.displayName}});
            }
        }
        output = {{"query",query},{"count",int(matches.size())},{"truncated",truncated},{"matches",matches}};
        message = matches.isEmpty() ? QString("没有找到与「%1」匹配的地物。").arg(query)
                  : QString("找到 %1 条匹配%2").arg(matches.size()).arg(truncated ? "（结果已截断）" : "");
    } else if (id=="qa.summary") {
        const auto *topology = controller->topologyReport();
        const auto attributes = controller->attributeReport();
        const auto &quality = controller->qualityReport();
        const bool topologyChecked = topology && topology->ok();
        const bool attributesChecked = attributes && attributes->ok();
        const bool qualityAvailable = quality.ok();
        qint64 attributeIssues = 0;
        if (attributesChecked)
            for (const auto count : attributes->counts) attributeIssues += count;
        output = {{"topologyChecked",topologyChecked},
            {"topologyIssues",topologyChecked ? qint64(topology->issueCount()) : qint64(0)},
            {"confirmedBroken",topologyChecked ? topology->danglingConfirmedCount : qint64(0)},
            {"isolatedNodes",topologyChecked ? topology->isolatedCount : qint64(0)},
            {"duplicateGroups",topologyChecked ? topology->duplicateGroupCount : qint64(0)},
            {"attributesChecked",attributesChecked},
            {"attributeIssues",attributesChecked ? attributeIssues : qint64(0)},
            {"qualityAvailable",qualityAvailable},
            {"qualityTotal",qualityAvailable ? quality.total : 0.0},
            {"cleanAvailable",controller->hasCleanReport()},
            {"editing",controller->editing()},{"busy",controller->busy()}};
        message = QString("拓扑检查%1，属性检查%2，质量评分%3，清洗报告%4")
            .arg(topologyChecked ? QString("已完成（%1 个问题）").arg(topology->issueCount()) : "未完成")
            .arg(attributesChecked ? QString("已完成（%1 个问题）").arg(attributeIssues) : "未完成")
            .arg(qualityAvailable ? QString("可用（总分 %1）").arg(quality.total,0,'f',1) : "不可用")
            .arg(controller->hasCleanReport() ? "可用" : "不可用");
    } else if (id=="view.snapshot") {
        const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("osm_workbench_snapshots"));
        if (!QDir().mkpath(dir)) return error("无法创建截图目录。");
        const QString path = QDir(dir).filePath("canvas-"
            + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".png");
        const QPixmap pixmap = canvas->grab();
        if (pixmap.isNull() || !pixmap.save(path, "PNG")) return error("无法保存地图截图。");
        output = {{"path",path},{"width",pixmap.width()},{"height",pixmap.height()}};
        message = "已保存地图截图：" + path;
    } else if (id=="edit.state") {
        output = {{"editing",controller->editing()},{"busy",controller->busy()},
                  {"canUndo",controller->canUndo()},{"canRedo",controller->canRedo()},
                  {"undoDepth",controller->undoDepth()},{"redoDepth",controller->redoDepth()},
                  {"activeLayerId",controller->activeLayerId()}};
        message = controller->editing()
            ? QString("正在编辑（可撤销 %1 步，可重做 %2 步）").arg(controller->undoDepth()).arg(controller->redoDepth())
            : QString("未处于编辑会话。");
    } else if (id=="element.read") {
        const QString type = arguments["type"].toString();
        const int layer = layerForType(type);
        if (layer<0) return error("要素类型必须是 node、way 或 relation。");
        const qint64 elementId = static_cast<qint64>(arguments["id"].toDouble());
        std::shared_ptr<const osm::OsmData> data = controller->editableData();
        if (!data) {
            for (const auto &file : controller->fileLayers()) {
                if (!file.data) continue;
                if (file.id==controller->activeLayerId()) { data = file.data; break; }
                if (!data) data = file.data;
            }
        }
        if (!data) return error("当前没有可读取的完整数据：请先加载并解析数据文件。");
        QJsonObject result{{"type",type},{"id",QString::number(elementId)},
            {"exists",false},{"editing",controller->editing()},{"tagCount",0},{"tags",QJsonArray{}}};
        QVector<osm::Tag> tags;
        bool exists = false;
        if (layer==0) {
            const auto it = data->nodes.constFind(elementId);
            if (it!=data->nodes.cend()) {
                exists = true; tags = it->tags;
                result.insert("lon", it->lon);
                result.insert("lat", it->lat);
            }
        } else if (layer==1) {
            const auto it = data->ways.constFind(elementId);
            if (it!=data->ways.cend()) {
                exists = true; tags = it->tags;
                QJsonArray nodeIds;
                for (const qint64 node : it->nodeIds) nodeIds.append(QJsonValue(node));
                result.insert("nodeIds", nodeIds);
            }
        } else {
            const auto it = data->relations.constFind(elementId);
            if (it!=data->relations.cend()) {
                exists = true; tags = it->tags;
                QJsonArray members;
                for (const auto &member : it->members) {
                    const QString memberType = member.type==osm::RelationMember::Type::Node ? "node"
                        : member.type==osm::RelationMember::Type::Way ? "way" : "relation";
                    members.append(QJsonObject{{"type",memberType},{"ref",QString::number(member.ref)},
                                                {"role",member.role}});
                }
                result.insert("members", members);
            }
        }
        QJsonArray tagItems;
        for (const auto &tag : tags)
            tagItems.append(QJsonObject{{"key",tag.key},{"value",tag.value}});
        result.insert("exists", exists);
        result.insert("tags", tagItems);
        result.insert("tagCount", int(tagItems.size()));
        output = result;
        message = exists ? QString("找到 %1 #%2，共 %3 个标签。").arg(type).arg(elementId).arg(tagItems.size())
                         : QString("当前数据中不存在 %1 #%2。").arg(type).arg(elementId);
    } else if (id=="edit.begin") {
        if (controller->editing()) {
            output = {{"editing",true}};
            message = "当前已在编辑会话中。";
        } else if (!controller->beginEditing()) {
            return error("无法开始编辑：请先加载并解析一个数据文件，并等待当前任务完成。");
        } else if (controller->editing()) {
            output = {{"editing",true}};
            message = "已进入编辑会话。";
        } else if (controller->busy()) {
            return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                    {"message","正在准备编辑数据…"}};
        } else {
            return error("无法开始编辑。");
        }
    } else if (id=="edit.end") {
        if (!controller->editing()) return error("当前没有进行中的编辑会话。");
        controller->stopEditing();
        output = {{"editing",false}};
        message = "已结束编辑会话：工作区修改保留在内存图层中，可导出保存；源文件不会被覆盖。";
    } else if (id=="edit.create_node") {
        if (!controller->editing() || !controller->editableData()) return error("请先进入编辑会话（edit.begin）。");
        const double lon = arguments["lon"].toDouble(), lat = arguments["lat"].toDouble();
        if (!(lon>=-180 && lon<=180 && lat>=-90 && lat<=90))
            return error("经纬度超出有效范围（经度 -180~180，纬度 -90~90）。");
        EditRequest request;
        request.type = 0; request.id = 0; request.lon = lon; request.lat = lat;
        QString tagError;
        if (!tagsFromObject(arguments["tags"], &request.tags, &tagError)) return error(tagError);
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message","已提交新建节点，正在应用…"}};
    } else if (id=="edit.create_way") {
        const auto editable = controller->editableData();
        if (!controller->editing() || !editable) return error("请先进入编辑会话（edit.begin）。");
        QVector<qint64> nodeIds;
        for (const auto &value : arguments["nodeIds"].toArray()) {
            const qint64 nodeId = static_cast<qint64>(value.toDouble());
            if (nodeId==0) return error("节点 ID 必须是非零整数。");
            if (!editable->nodes.contains(nodeId))
                return error(QString("节点 %1 不存在；请先用 edit.create_node 创建或改用已有节点。").arg(nodeId));
            nodeIds.append(nodeId);
        }
        if (nodeIds.size()<2) return error("路径至少需要引用 2 个节点。");
        EditRequest request;
        request.type = 1; request.id = 0; request.nodeIds = nodeIds;
        QString tagError;
        if (!tagsFromObject(arguments["tags"], &request.tags, &tagError)) return error(tagError);
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message","已提交新建路径，正在应用…"}};
    } else if (id=="edit.create_line" || id=="edit.create_area") {
        const bool area = id=="edit.create_area";
        if (!controller->editing() || !controller->editableData()) return error("请先进入编辑会话（edit.begin）。");
        QVector<QPointF> coordinates;
        for (const auto &value : arguments["coordinates"].toArray()) {
            const auto point = value.toObject();
            const double lon = point.value("lon").toDouble(), lat = point.value("lat").toDouble();
            if (!(lon>=-180 && lon<=180 && lat>=-90 && lat<=90))
                return error("经纬度超出有效范围（经度 -180~180，纬度 -90~90）。");
            coordinates.append(QPointF(lon, lat));
        }
        if (coordinates.size() < (area ? 3 : 2))
            return error(area ? "区域至少需要 3 个坐标点。" : "路径至少需要 2 个坐标点。");
        EditRequest request;
        request.type = 1; request.id = 0; request.area = area; request.coordinates = coordinates;
        QString tagError;
        if (!tagsFromObject(arguments["tags"], &request.tags, &tagError)) return error(tagError);
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message", area ? "已提交新建区域，正在应用…" : "已提交新建路径，正在应用…"}};
    } else if (id=="edit.move_node") {
        const auto editable = controller->editableData();
        if (!controller->editing() || !editable) return error("请先进入编辑会话（edit.begin）。");
        const qint64 nodeId = static_cast<qint64>(arguments["id"].toDouble());
        const auto found = editable->nodes.constFind(nodeId);
        if (found==editable->nodes.cend()) return error(QString("找不到节点 %1。").arg(nodeId));
        const double lon = arguments["lon"].toDouble(), lat = arguments["lat"].toDouble();
        if (!(lon>=-180 && lon<=180 && lat>=-90 && lat<=90))
            return error("经纬度超出有效范围（经度 -180~180，纬度 -90~90）。");
        EditRequest request;
        request.type = 0; request.id = nodeId; request.lon = lon; request.lat = lat;
        request.tags = found->tags;
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message","已提交移动节点，正在应用…"}};
    } else if (id=="edit.set_tags") {
        const auto editable = controller->editableData();
        if (!controller->editing() || !editable) return error("请先进入编辑会话（edit.begin）。");
        const QString type = arguments["type"].toString();
        const int layer = layerForType(type);
        if (layer<0) return error("要素类型必须是 node、way 或 relation。");
        const qint64 elementId = static_cast<qint64>(arguments["id"].toDouble());
        EditRequest request;
        request.type = layer; request.id = elementId;
        if (layer==0) {
            const auto found = editable->nodes.constFind(elementId);
            if (found==editable->nodes.cend()) return error(QString("找不到节点 %1。").arg(elementId));
            request.lon = found->lon; request.lat = found->lat;
        } else if (layer==1) {
            const auto found = editable->ways.constFind(elementId);
            if (found==editable->ways.cend()) return error(QString("找不到路径 %1。").arg(elementId));
            request.nodeIds = found->nodeIds;
        } else {
            const auto found = editable->relations.constFind(elementId);
            if (found==editable->relations.cend()) return error(QString("找不到关系 %1。").arg(elementId));
            request.members = found->members;
        }
        QString tagError;
        if (!tagsFromObject(arguments["tags"], &request.tags, &tagError)) return error(tagError);
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message","已提交标签修改，正在应用…"}};
    } else if (id=="edit.delete") {
        const auto editable = controller->editableData();
        if (!controller->editing() || !editable) return error("请先进入编辑会话（edit.begin）。");
        const QString type = arguments["type"].toString();
        const int layer = layerForType(type);
        if (layer<0) return error("要素类型必须是 node、way 或 relation。");
        const qint64 elementId = static_cast<qint64>(arguments["id"].toDouble());
        const bool exists = layer==0 ? editable->nodes.contains(elementId)
                          : layer==1 ? editable->ways.contains(elementId)
                                     : editable->relations.contains(elementId);
        if (!exists)
            return error(QString("找不到%1 %2。").arg(layer==0?"节点":layer==1?"路径":"关系").arg(elementId));
        EditRequest request;
        request.type = layer; request.id = elementId; request.remove = true;
        controller->submitEdit(request);
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message","已提交删除，正在应用…"}};
    } else if (id=="edit.undo" || id=="edit.redo") {
        if (!controller->editing()) return error("请先进入编辑会话（edit.begin）。");
        const bool undo = id=="edit.undo";
        if (undo && !controller->canUndo()) return error("没有可撤销的编辑。");
        if (!undo && !controller->canRedo()) return error("没有可重做的编辑。");
        if (undo) controller->undoEdit(); else controller->redoEdit();
        return {{"ok",true},{"tool",id},{"pending",true},{"output",QJsonObject{}},
                {"message", undo ? "已提交撤销，正在应用…" : "已提交重做，正在应用…"}};
    } else if (id=="layer.new") {
        if (controller->editing())
            return error("请先结束当前编辑会话（edit.end），再新建文件图层。");
        const QString input = arguments["path"].toString().trimmed();
        if (input.isEmpty()) return error("请提供新文件的路径。");
        const QFileInfo info(input);
        const QString path = info.absoluteFilePath();
        if (info.suffix().compare(QLatin1String("osm"), Qt::CaseInsensitive) != 0)
            return error("新建文件图层仅支持 .osm 后缀。");
        if (QFileInfo::exists(path))
            return error(QString("目标文件已存在：%1；新建操作不会覆盖已有文件，请换一个新路径。")
                             .arg(QDir::toNativeSeparators(path)));
        if (!info.absoluteDir().exists())
            return error(QString("目标目录不存在：%1").arg(QDir::toNativeSeparators(info.absolutePath())));
        QString writeError;
        if (!writeBlankOsmFile(path, &writeError)) return error("无法创建 OSM 文件：" + writeError);
        if (!controller->addFiles({path}))
            return error("无法把新文件加载为图层（可能正在编辑或有任务在运行）。");
        return {{"ok",true},{"tool",id},{"pending",true},
                {"output",QJsonObject{{"path",QDir::fromNativeSeparators(path)}}},
                {"message","已创建空白 OSM 文件，正在加载图层…"}};
    } else if (id=="layer.export") {
        const QString layerId = arguments["layerId"].toString();
        bool found = false;
        for (const auto &layer : controller->fileLayers())
            if (layer.id == layerId) { found = true; break; }
        if (!found) return error(QString("找不到文件图层：%1").arg(layerId));
        if (!controller->fileLayerExportable(layerId))
            return error("该文件图层尚未成功解析，无法导出。");
        const QString input = arguments["path"].toString().trimmed();
        if (input.isEmpty()) return error("请提供导出文件路径。");
        const QFileInfo info(input);
        const QString path = info.absoluteFilePath();
        const QString suffix = info.suffix().toLower();
        if (!QStringList{"osm","osmx","json","geojson","sqlite","osmnav"}.contains(suffix))
            return error("不支持的导出后缀：请使用 .osm、.osmx、.json、.geojson、.sqlite 或 .osmnav。");
        if (QFileInfo::exists(path))
            return error(QString("目标文件已存在：%1；导出不会覆盖已有文件，请换一个新文件名。")
                             .arg(QDir::toNativeSeparators(path)));
        if (!info.absoluteDir().exists())
            return error(QString("目标目录不存在：%1").arg(QDir::toNativeSeparators(info.absolutePath())));
        for (const auto &layer : controller->fileLayers()) {
            const QFileInfo source(layer.path);
            if (source.absoluteFilePath().compare(info.absoluteFilePath(), Qt::CaseInsensitive) == 0)
                return error("不能覆盖工作区中的源文件，请使用新的文件名。");
        }
        controller->exportLayerTo(layerId, QUrl::fromLocalFile(path));
        return {{"ok",true},{"tool",id},{"pending",true},
                {"output",QJsonObject{{"path",QDir::fromNativeSeparators(path)},{"format",suffix}}},
                {"message","已开始导出图层…"}};
    } else if (id=="selection.focus") {
        const auto s = canvas->selectedElement();
        if (!s.valid() || s.layer<0 || s.layer>2 || s.fileId!=arguments["layerId"].toString()
            || QString::number(s.id())!=arguments["id"].toString()
            || QStringList{"node","way","relation"}.at(s.layer)!=arguments["type"].toString())
            return error("选区已变化，请重新选择。");
        if (s.layer==0 && s.index>=s.scene->points.size()) return error("选中对象缺少坐标。");
        const auto rect = s.layer==0 ? QRectF(s.scene->points.at(s.index),QSizeF(0,0))
                                    : s.scene->features.at(s.index).bounds;
        osm::Bounds bounds;
        bounds.valid = true;
        bounds.minLon = rect.left();
        bounds.maxLon = rect.right();
        bounds.minLat = rect.top();
        bounds.maxLat = rect.bottom();
        canvas->focusOnBounds(bounds,MapCanvasWidget::featureName(s));
        output = {{"zoom",canvas->zoom()}};
        message = "已定位选中地物。";
    } else if (id=="view.center") {
        const double lon = arguments["lon"].toDouble();
        const double lat = arguments["lat"].toDouble();
        const double span = arguments["spanMeters"].toDouble();
        if (lon < -180.0 || lon > 180.0) return error("经度必须在 -180 到 180 度之间。");
        if (lat < -90.0 || lat > 90.0) return error("纬度必须在 -90 到 90 度之间。");
        if (span < 10.0 || span > 200000.0)
            return error("显示范围 spanMeters 必须在 10 到 200000 米之间。");
        saveDefaultEditBounds(MapCanvasWidget::extentAround(lon, lat, span));
        canvas->setViewExtent(lon, lat, span);
        output = {{"lon",lon},{"lat",lat},{"spanMeters",span}};
        message = QString("已定位到经度 %1、纬度 %2（显示范围 %3 米）")
                      .arg(lon,0,'f',6).arg(lat,0,'f',6).arg(span,0,'f',0);
    } else if (tool->effect==Effect::View) {
        dispatch(id);
        output = {{"zoom",canvas->zoom()}};
        message = QString("%1 · 当前缩放 %2").arg(tool->title).arg(canvas->zoom(),0,'g',4);
    } else return error("工具尚未实现。");
    return {{"ok",true},{"tool",id},{"output",output},{"message",message}};
}

} // namespace app
