// ============================================================================
// app/plugin/apppluginhost.cpp —— 宿主能力的实现
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：把 core::plugin::FeatureContribution 翻译成 app::FeatureSpec，
//       写进功能目录，并把处理器放进 ActionRegistry。
// 思路：两层职责分开——FeatureCatalog 管"功能存在且可被发现"，ActionRegistry
//       管"点了之后干什么"。插件功能与内置功能的差别只在处理器存放位置：
//       内置 lambda 捕获 MainWindow*（随窗口销毁），插件 lambda 是进程级的。
// 注意：本文件会在 QKeySequence 上做一次字符串转换，这是整个插件链路里唯一
//       接触 QtGui 的环节——core 侧的接口因此保持 QtCore-only。
// ============================================================================

#include "plugin/apppluginhost.h"

#include "appcontroller.h"
#include "vectorlayers.h"

#include "io/provider/DataProvider.h"
#include "io/provider/DataProviderRegistry.h"
#include "ui/actionregistry.h"
#include "ui/featurecatalog.h"

#include <QtCore/qdebug.h>
#include <QtCore/qfileinfo.h>
#include <QtGui/qkeysequence.h>

#include <utility>

namespace app {

AppPluginHost::AppPluginHost(core::DataProviderRegistry *providers, ::AppController *controller)
    : m_providers(providers), m_controller(controller)
{
}

core::DataProviderRegistry &AppPluginHost::providers()
{
    // 调用方保证非空（main.cpp 传的是 AppController 的成员）；这里不兜底，
    // 因为回退到全局单例正好会毁掉"注册表唯一"这个前提。
    Q_ASSERT(m_providers);
    return *m_providers;
}

QVector<core::plugin::LayerSummary> AppPluginHost::layers() const
{
    QVector<core::plugin::LayerSummary> result;
    if (!m_controller)
        return result;

    for (const app::FileLayer &file : m_controller->fileLayers()) {
        core::plugin::LayerSummary summary;
        summary.id = file.id;
        summary.name = QFileInfo(file.path).fileName();
        summary.path = file.path;
        summary.source = file.path;
        summary.isFile = !file.path.isEmpty();
        summary.readable = !file.path.isEmpty();
        if (file.data)
            summary.featureCount = file.data->summaryNodeCount + file.data->summaryWayCount;
        result.append(summary);
    }
    for (const app::VectorLayer &vector : m_controller->vectorLayers()) {
        core::plugin::LayerSummary summary;
        summary.id = vector.id;
        summary.name = vector.name;
        summary.source = vector.source;
        summary.featureCount = vector.featureCount;
        summary.isFile = false;   // 数据库/派生图层没有本地文件
        // 有来源表才能被 Host::openLayer 重新打开；派生/导航图层没有，
        // 插件拿不到要素，明确标成"不可读"。
        summary.readable = !vector.sourceTable.providerKey.isEmpty();
        result.append(summary);
    }
    return result;
}

bool AppPluginHost::addLayerFromProvider(std::unique_ptr<core::DataProvider> provider,
                                         const QString &displayName, QString *error)
{
    if (!m_controller) {
        if (error)
            *error = QStringLiteral("宿主没有绑定工作区，无法加入图层");
        return false;
    }
    if (!provider) {
        if (error)
            *error = QStringLiteral("插件没有提供数据源");
        return false;
    }

    app::VectorLayerResult imported = app::buildVectorLayerFromProvider(
        std::move(provider), displayName,
        QStringLiteral("插件：%1").arg(displayName), QStringLiteral("plugin"), nullptr);
    if (!imported.ok()) {
        if (error)
            *error = imported.error;
        return false;
    }
    if (!imported.warning.isEmpty())
        m_warnings.append(imported.warning);
    if (!m_controller->addPluginLayer(imported, displayName)) {
        if (error)
            *error = QStringLiteral("图层加入工作区失败");
        return false;
    }
    return true;
}

std::unique_ptr<core::DataProvider> AppPluginHost::openLayer(const QString &layerId,
                                                             QString *error)
{
    if (error)
        error->clear();
    if (!m_controller) {
        if (error)
            *error = QStringLiteral("宿主没有绑定工作区，无法读取图层");
        return nullptr;
    }

    // 数据库/派生图层：用导入时记下的表引用重建一个只读 Provider。
    // 文件图层不在这里提供——插件按 path 自己读，避免重复解析整份 OSM。
    for (const app::VectorLayer &layer : m_controller->vectorLayers()) {
        if (layer.id != layerId)
            continue;
        if (layer.sourceTable.providerKey.isEmpty()) {
            if (error)
                *error = QStringLiteral("图层「%1」的来源不明，无法重新读取").arg(layer.name);
            return nullptr;
        }

        app::DatabaseTable table = layer.sourceTable;
        if (table.password.isEmpty())
            table.password = layer.sessionPassword;   // 仅内存，见 VectorLayer 注释

        const core::DataSourceURI uri = app::dataSourceUri(table);
        QString createError;
        std::unique_ptr<core::DataProvider> provider =
            m_providers->createProvider(uri, &createError);
        if (!provider) {
            if (error) {
                *error = createError.isEmpty()
                             ? QStringLiteral("无法打开图层「%1」的数据源").arg(layer.name)
                             : createError;
            }
            return nullptr;
        }
        return provider;
    }

    if (error)
        *error = QStringLiteral("找不到图层「%1」（可能已被移除）").arg(layerId);
    return nullptr;
}

bool AppPluginHost::registerFeature(const core::plugin::FeatureContribution &spec,
                                    std::function<void()> handler,
                                    QString *error)
{
    if (!handler) {
        if (error)
            *error = QStringLiteral("功能 %1 没有处理器").arg(spec.id);
        return false;
    }

    FeatureSpec feature;
    feature.id = spec.id;
    feature.title = spec.title;
    feature.menuPath = spec.menuPath;
    feature.status = FeatureStatus::Implemented;
    feature.job = FeatureJob::None;
    // 插件命令一律进顶级的「插件」菜单，不混进「工具」——否则内置功能与插件
    // 命令会挤在同一个列表里，用户没法一眼看出哪些是装上去的。
    feature.menu = FeatureMenu::Plugins;
    feature.summary = spec.summary;
    feature.iconKey = spec.iconKey;
    feature.toolbarText = spec.toolbarText;
    feature.toolbarGroup = spec.inToolbar ? QStringLiteral("plugin") : QString();
    feature.order = spec.order;

    if (!spec.shortcut.isEmpty()) {
        const QKeySequence sequence(spec.shortcut);
        if (sequence.isEmpty()) {
            // 快捷键写错不该让整条命令失效，但要让作者知道
            const QString note =
                QStringLiteral("插件功能 %1 的快捷键 \"%2\" 无法解析，已忽略")
                    .arg(spec.id, spec.shortcut);
            m_warnings.append(note);
            qWarning().noquote() << note;
        } else {
            feature.shortcut = sequence;
        }
    }

    if (!FeatureCatalog::registerFeature(feature)) {
        if (error) {
            *error = FeatureCatalog::frozen()
                         ? QStringLiteral("功能目录已冻结，无法再注册 %1").arg(spec.id)
                         : QStringLiteral("功能 %1 注册失败（id 重复或 menuPath 不含 '/'）")
                               .arg(spec.id);
        }
        return false;
    }

    ActionRegistry::instance().registerHandler(spec.id, std::move(handler));
    return true;
}

void AppPluginHost::log(const QString &message)
{
    qInfo().noquote() << "[plugin]" << message;
}

void AppPluginHost::warn(const QString &message)
{
    m_warnings.append(message);
    qWarning().noquote() << "[plugin]" << message;
}

core::plugin::BuildKey AppPluginHost::buildKey() const
{
    // BuildKey 的实现在 osm_core 里，因此返回的是"core 这一份二进制"的工具链
    // 与版本信息——它正是插件必须匹配的那个 ABI。
    return core::plugin::BuildKey::current();
}

} // namespace app
