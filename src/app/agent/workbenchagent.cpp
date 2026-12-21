#include "agent/workbenchagent.h"
#include "appcontroller.h"
#include "plugin/pluginmanager.h"
#include "ui/actionregistry.h"
#include "ui/widgets/mapcanvaswidget.h"

#include <QAction>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>

namespace app {
namespace {
QJsonObject schema(const QJsonObject &fields)
{
    QJsonObject properties;
    for (auto it = fields.begin(); it != fields.end(); ++it)
        properties.insert(it.key(), QJsonObject{{"type", it.value()}});
    return {{"type","object"}, {"properties",properties},
            {"required",QJsonArray::fromStringList(fields.keys())}, {"additionalProperties",false}};
}

QJsonObject error(const QString &message)
{
    return {{"ok",false},{"message",message}};
}
}

WorkbenchAgent::WorkbenchAgent(AppController *ctrl, MapCanvasWidget *map,
                               const QHash<QString, QAction *> &commands, Dispatch route)
    : controller(ctrl), canvas(map), actions(commands), dispatch(std::move(route))
{
    const QJsonObject view{{"zoom","number"}};
    const QJsonObject identity{{"id","string"},{"type","string"},{"layerId","string"}};
    const QJsonObject dialog{{"command","string"},{"dispatched","boolean"}};
    // The explicit adapter list is deliberately smaller than the feature menu.
    // A plugin cannot opt itself in by choosing an inviting action title.
    catalog = {
        {"selection.read", {"查看选区","读取选区","查看选中地物","读取选中地物","我选中了什么","查看当前选区"},
         Effect::Read, {{"id","string"},{"type","string"},{"layerId","string"},{"name","string"}}, {}},
        {"selection.focus", {"定位选中地物","定位选区","缩放到选区","定位当前选区"},
         Effect::View, view, {}, identity},
        {"workspace.summary", {"查看工作区","查看图层","工作区概况"}, Effect::Read,
         {{"files","integer"},{"vectors","integer"},{"editing","boolean"}}, {}},
        {"view.zoomin", {"放大一级","放大地图","放大"}, Effect::View, view, {}},
        {"view.zoomout", {"缩小一级","缩小地图","缩小"}, Effect::View, view, {}},
        {"view.zoomfit", {"显示全图","缩放到全图","查看全图"}, Effect::View, view, {}},
        {"org.example.demo.hello", {"示例插件打招呼","打个招呼","运行示例插件"},
         Effect::Dialog, dialog, "org.example.demo"},
        {"org.osmworkbench.spatial.tools", {"打开空间分析","打开空间分析插件"},
         Effect::Dialog, dialog, "org.osmworkbench.spatial"}
    };
}

bool WorkbenchAgent::available(const Tool &tool) const
{
    if (tool.effect==Effect::Read) return true;
    if (tool.id=="selection.focus") return canvas->selectedElement().valid();
    auto *action = actions.value(tool.id);
    if (!action || !action->isEnabled()) return false;
    if (tool.plugin.isEmpty()) return tool.effect==Effect::View;

    const auto &registry = ActionRegistry::instance();
    const auto owner = registry.ownerFile(tool.id);
    if (!registry.hasHandler(tool.id) || owner.isEmpty() || !QFileInfo(owner).isFile()) return false;
    // The manager retains DLLs until exit. Revoke the Agent's capability as soon
    // as the normal settings dialog marks a file for removal or disables it.
    const QSettings settings;
    if (settings.value("plugins/disabled").toStringList().contains(tool.plugin)
        || settings.value("plugins/pendingRemove").toStringList().contains(owner)) return false;
    const auto &manager = PluginManager::instance();
    if (manager.disabledIds().contains(tool.plugin)) return false;
    for (const auto &entry : manager.entries()) {
        if (entry.file==owner && entry.id==tool.plugin && entry.status==PluginManager::Status::Loaded)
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
                             tool.effect==Effect::View ? "view" : "open_dialog";
        items.append(QJsonObject{{"id",tool.id}, {"phrases",QJsonArray::fromStringList(tool.phrases)},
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
    for (auto it = arguments.begin(); it!=arguments.end(); ++it)
        if (!it.value().isString()) return error("地物标识必须是字符串。");
    if (controller->busy()) return error("工作区正忙，请稍后重试。");
    QJsonObject output;
    QString message;
    if (id=="selection.read") {
        const auto s = canvas->selectedElement();
        if (!s.valid() || s.layer<0 || s.layer>2) return error("请先在地图上选择一个地物。");
        const QString type = QStringList{"node","way","relation"}.at(s.layer);
        const auto name = MapCanvasWidget::featureName(s);
        output = {{"id",QString::number(s.id())},{"type",type},{"layerId",s.fileId},{"name",name}};
        message = QString("选中 %1/%2  %3").arg(type,QString::number(s.id()),name);
    } else if (id=="workspace.summary") {
        const int files = controller->fileLayers().size(), vectors = controller->vectorLayers().size();
        output = {{"files",files},{"vectors",vectors},{"editing",controller->editing()}};
        message = QString("文件图层 %1，矢量图层 %2，%3").arg(files).arg(vectors)
                  .arg(controller->editing() ? "正在编辑" : "未编辑");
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
    } else if (tool->effect==Effect::View) {
        dispatch(id);
        output = {{"zoom",canvas->zoom()}};
        message = QString("%1 · 当前缩放 %2").arg(tool->phrases.first()).arg(canvas->zoom(),0,'g',4);
    } else if (tool->effect==Effect::Dialog) {
        dispatch(id);
        output = {{"command",id},{"dispatched",true}};
        message = "已调用插件入口 · "+tool->phrases.first();
    } else return error("工具尚未实现。");
    return {{"ok",true},{"tool",id},{"output",output},{"message",message}};
}

QJsonObject WorkbenchAgent::run(const QString &instruction) const
{
    QString text = instruction.trimmed();
    text.remove(QRegularExpression("^请(帮我)?"));
    text.remove(QRegularExpression("[。？！!?]$"));
    const auto clauses = text.split(QRegularExpression("\\s*(?:，?然后|，?并且|，?并|，?再|，|,)\\s*"));
    if (clauses.size()>2) return error("一次可执行一条指令，或先读选区再执行一条命令。");
    QStringList plan;
    for (auto clause : clauses) {
        clause = clause.trimmed();
        if (plan.isEmpty() && clause.startsWith("先")) clause.remove(0,1);
        QString id;
        for (const auto &tool : catalog)
            if (tool.phrases.contains(clause)) { id = tool.id; break; }
        if (!lookup(id)) return error("无法执行这条指令。请查看可用工具，未做任何更改。");
        plan.append(id);
    }
    if (plan.size()==1 && plan.first()=="selection.focus") plan.prepend("selection.read");
    if (plan.size()==2 && plan.first()!="selection.read")
        return error("组合指令需要先读取选区。");
    QJsonArray steps;
    QStringList messages;
    for (const QString &id : plan) {
        QJsonObject input;
        if (id=="selection.focus") {
            input = steps.first().toObject()["output"].toObject();
            input.remove("name");
        }
        const auto result = call(id,input);
        if (!result["ok"].toBool()) return result;
        steps.append(result);
        messages.append(result["message"].toString());
    }
    return {{"ok",true},{"steps",steps},{"message",messages.join("\n")}};
}
} // namespace app
