// ============================================================================
// app/plugin/pluginmanager.cpp —— 插件加载的实现
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：按文件名字典序遍历目录、加载 DLL、校验 BuildKey、调用 initialize()。
// 思路：先 instance() 再 qobject_cast，最后才比 BuildKey——顺序有讲究：
//       instance() 会自动把 DLL 的依赖一起加载，如果依赖缺失，这里就会失败，
//       错误信息比后面任何一步都更具体。
// 调用：main.cpp 在构造 MainWindow 之前调用；测试直接构造 StubHost 调用。
// ============================================================================

#include "plugin/pluginmanager.h"
#include "ui/actionregistry.h"
#include <QScopedValueRollback>

#include "plugin/host.h"
#include "plugin/iplugin.h"

#include <QtCore/qcoreapplication.h>
#include <QtCore/qdebug.h>
#include <QtCore/qdir.h>
#include <QtCore/qfile.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qpluginloader.h>
#include <QtCore/qsettings.h>

namespace app {

PluginManager &PluginManager::instance()
{
    static PluginManager manager;
    return manager;
}

PluginManager::~PluginManager() = default;

QString PluginManager::pluginsDirectory()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins"));
}

void PluginManager::applyPendingRemovals()
{
    QSettings settings;
    const QStringList pending = settings.value(QStringLiteral("plugins/pendingRemove")).toStringList();
    if (pending.isEmpty())
        return;

    QStringList failed;
    for (const QString &path : pending) {
        // 文件不存在也算成功（可能已手工删除，或上一次已经删掉了）
        if (QFile::exists(path) && !QFile::remove(path))
            failed.append(path);
    }
    if (failed.isEmpty())
        settings.remove(QStringLiteral("plugins/pendingRemove"));
    else
        settings.setValue(QStringLiteral("plugins/pendingRemove"), failed);
}

QStringList PluginManager::searchPaths() const
{
    QStringList paths;

    const QString besideExe =
        QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("plugins"));
    paths.append(QDir::cleanPath(besideExe));

    // 环境变量优先内容放后面：开发/测试时希望覆盖，但"exe 旁边的 plugins"
    // 是发布形态的默认位置，先扫它更符合直觉（重复的路径在 loadAll 里去重）。
    const QString override = qEnvironmentVariable("OSM_WB_PLUGIN_PATH");
    if (!override.isEmpty()) {
        const QStringList extra = override.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString &dir : extra) {
            const QString cleaned = QDir::cleanPath(dir.trimmed());
            if (!cleaned.isEmpty() && !paths.contains(cleaned))
                paths.append(cleaned);
        }
    }
    return paths;
}

int PluginManager::loadAll(core::plugin::Host *host)
{
    int loaded = 0;
    for (const QString &dir : searchPaths())
        loaded += loadAll(dir, host);
    return loaded;
}

int PluginManager::loadAll(const QString &directory, core::plugin::Host *host)
{
    if (!host)
        return 0;

    QDir dir(directory);
    if (!dir.exists())
        return 0;   // 没有插件目录是正常形态，不打印警告

    const QFileInfoList files =
        dir.entryInfoList({QStringLiteral("*.dll")}, QDir::Files, QDir::Name);

    int loaded = 0;
    for (const QFileInfo &info : files) {
        const QString path = QDir::cleanPath(info.absoluteFilePath());
        const QString canonical = info.canonicalFilePath();
        const QString key = canonical.isEmpty() ? path : canonical;
        if (m_visited.contains(key))
            continue;
        m_visited.insert(key);

        Entry entry;
        entry.file = path;

        auto loader = std::make_unique<QPluginLoader>(path);
        QObject *instance = loader->instance();
        if (!instance) {
            entry.status = Status::LoadFailed;
            entry.message = loader->errorString();
            m_entries.append(entry);
            qWarning().noquote() << "插件加载失败:" << path << entry.message;
            continue;
        }

        auto *plugin = qobject_cast<core::plugin::IPlugin *>(instance);
        if (!plugin) {
            entry.status = Status::NotAPlugin;
            entry.message = QStringLiteral("未实现 core::plugin::IPlugin 接口");
            m_entries.append(entry);
            qWarning().noquote() << "跳过非插件 DLL:" << path;
            continue;   // 从未 initialize 过，卸载是安全的
        }

        const core::plugin::PluginMetadata meta = plugin->metadata();
        entry.id = meta.id;
        entry.name = meta.name;
        entry.version = meta.version;
        entry.vendor = meta.vendor;
        entry.buildKey = meta.buildKey;

        if (m_disabled.contains(meta.id)) {
            entry.status = Status::Disabled;
            entry.message = QStringLiteral("已在插件管理器中禁用，勾选后重启生效");
            m_entries.append(entry);
            continue;   // 未 initialize，卸载安全
        }

        const core::plugin::BuildKey hostKey = host->buildKey();
        if (meta.buildKey != hostKey) {
            entry.status = Status::AbiMismatch;
            entry.message = QStringLiteral("插件以 %1 构建，主程序为 %2")
                                .arg(meta.buildKey.toString(), hostKey.toString());
            m_entries.append(entry);
            qWarning().noquote() << "插件 ABI 不匹配，已跳过:" << path << entry.message;
            continue;   // 未 initialize，卸载安全
        }

        QString error;
        bool ok = false;
        try {
            QScopedValueRollback<QString> owner(ActionRegistry::instance().m_registeringFile, path);
            ok = plugin->initialize(host, &error);
        } catch (const std::exception &ex) {
            error = QString::fromUtf8(ex.what());
        } catch (...) {
            error = QStringLiteral("initialize() 抛出未知异常");
        }

        // initialize() 一旦调用过就必须保活：它可能已经把 std::function 或
        // QObject 注册进了宿主，卸载 DLL 会让这些指针立刻悬垂。
        m_loaders.push_back(std::move(loader));

        if (!ok) {
            entry.status = Status::InitFailed;
            entry.message = error.isEmpty() ? QStringLiteral("initialize() 返回 false")
                                            : error;
            m_entries.append(entry);
            qWarning().noquote() << "插件初始化失败:" << path << entry.message;
            continue;
        }

        entry.status = Status::Loaded;
        entry.instance = instance;
        entry.message = QStringLiteral("初始化成功");
        m_entries.append(entry);
        ++loaded;
        qInfo().noquote() << "插件已加载:" << (entry.name.isEmpty() ? path : entry.name)
                          << (entry.version.isEmpty() ? QString() : QStringLiteral("v") + entry.version);
    }

    return loaded;
}

int PluginManager::loadedCount() const
{
    int count = 0;
    for (const Entry &entry : m_entries) {
        if (entry.status == Status::Loaded)
            ++count;
    }
    return count;
}

QString PluginManager::statusText(Status status)
{
    switch (status) {
    case Status::Loaded:
        return QStringLiteral("已加载");
    case Status::NotAPlugin:
        return QStringLiteral("不是插件");
    case Status::AbiMismatch:
        return QStringLiteral("ABI 不匹配");
    case Status::InitFailed:
        return QStringLiteral("初始化失败");
    case Status::LoadFailed:
        return QStringLiteral("加载失败");
    case Status::Disabled:
        return QStringLiteral("已禁用");
    }
    return {};
}

} // namespace app
