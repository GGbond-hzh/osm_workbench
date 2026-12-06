// ============================================================================
// core/plugin/host.h —— 宿主暴露给插件的能力面
//
// 职责：插件能做的全部事情都从这个接口走——注册数据源、注册功能项、写日志。
// 为什么不直接给插件 AppController / QWidget：插件一旦能拿到宿主的具体类型，
//       就会开始依赖 app 的内部结构，接口也就无法再演进。这里只暴露"能力"，
//       具体实现（app::AppPluginHost）留在 app 层。
// 约束：本文件只允许依赖 QtCore。快捷键用 QString 表达（"Ctrl+Shift+K"），
//       因为 QKeySequence 属于 QtGui；一旦这里出现 QtGui，将来 CLI 想加载插件
//       就得连带链上整个 GUI 栈。
// ============================================================================

#pragma once

#include "plugin/buildkey.h"

#include "io/provider/DataProvider.h"

#include <QtCore/qstring.h>
#include <QtCore/qvector.h>

#include <functional>
#include <memory>

namespace core {

class DataProviderRegistry;

namespace plugin {

/** 插件贡献给主程序的一条命令（进「工具」菜单）。 */
struct FeatureContribution
{
    QString id;        ///< 全局唯一，建议 "vendor.plugin.command"
    QString title;     ///< 菜单显示名（写完整名，工具栏另有短名机制）
    QString menuPath;  ///< 必须含 '/'，如 "插件/示例"；第一段固定归「工具」菜单
    QString shortcut;  ///< "Ctrl+Shift+K"；空表示无快捷键
    QString summary;   ///< 状态栏提示与工具提示
    QString iconKey;   ///< 传给 app::makeIcon() 的 key；空表示无图标
    /// 工具栏上的短标签。菜单里用 title（「示例：统计标签数」），工具栏只要两三个字；
    /// 空表示沿用 title。
    QString toolbarText;
    /// 是否在工具栏上占一个按钮。v1 插件命令统一进「插件」工具栏；
    /// 设 false 则只出现在「插件」菜单与工具箱里。
    bool inToolbar = true;
    int order = 100;   ///< 同一分组内排序，内置功能用 0-99
};

/**
 * 宿主里当前打开的一个图层。只做"描述"，不暴露图层对象本身——
 * 插件拿到的是 id / 名称 / 文件路径，够它选输入、够它在日志里说明来源，
 * 但改不到图层内容。
 */
struct LayerSummary
{
    QString id;            ///< 宿主内的图层标识
    QString name;          ///< 显示名（文件名或"schema.table"）
    QString path;          ///< 本地文件路径；非文件图层为空
    QString source;        ///< 来源说明（数据源 URI / SQL 表）
    qint64 featureCount = 0;
    bool isFile = false;   ///< 有本地文件、插件可自行读取
    /**
     * 插件能否取到这一层的要素：文件图层靠 path，数据库图层靠来源表
     * （Host::openLayer）。派生图层（重投影结果等）没有来源表，为 false，
     * 插件不该把它列进「以图层为输入」的下拉里。
     * v3 追加字段；插件与宿主需同时重建。
     */
    bool readable = false;
};

/**
 * 宿主。生命周期覆盖整个进程，插件只持有指针、不拥有它。
 *
 * 线程约定：所有方法只在主线程被调用（插件加载发生在启动阶段）。
 * 插件若要跑后台任务，自己起 QThread，但注册类调用必须回到主线程。
 */
class Host
{
public:
    virtual ~Host() = default;

    /**
     * 全局唯一的 Provider 注册表。注册新 scheme 的唯一入口。
     *
     * 这里给引用而不是接口，是因为 DataProviderRegistry 已经是稳定的值语义
     * 容器（registerProvider / createProvider）。插件注册的自定义 Provider
     * 必须由插件自己保证线程安全：主程序可能在 worker 线程里调用工厂。
     */
    virtual DataProviderRegistry &providers() = 0;

    /**
     * 注册一条命令。handler 在 GUI 主线程被调用。
     * @return false 表示 id 重复、menuPath 非法或目录已冻结，原因写入 error。
     */
    virtual bool registerFeature(const FeatureContribution &spec,
                                 std::function<void()> handler,
                                 QString *error) = 0;

    virtual void log(const QString &message) = 0;
    virtual void warn(const QString &message) = 0;

    /** 主程序的构建标识；插件应拿自己的 metadata().buildKey 与它比对。 */
    virtual BuildKey buildKey() const = 0;

    // ---- v2 追加（放在末尾：老插件的既有槽位偏移不变）----

    /** 当前打开的图层清单。没有图层时返回空。 */
    virtual QVector<LayerSummary> layers() const { return {}; }

    /**
     * 把插件产出的一层数据加进宿主并显示在画布上。
     * @param provider 由插件创建、所有权移交宿主；只读数据源即可。
     * @param displayName 图层面板里显示的名字。
     * @return false 时写 *error（坐标系不支持、几何无效、没有要素等）。
     * 宿主会同步读完 provider 再返回；provider 不得在其它线程使用。
     */
    virtual bool addLayerFromProvider(std::unique_ptr<DataProvider> provider,
                                      const QString &displayName, QString *error) = 0;

    // ---- v3 追加（同样只看槽位偏移）----

    /**
     * 打开某个已打开图层的只读数据源，供插件取要素（属性 + 几何）。
     *
     * 为什么需要：`LayerSummary.path` 只对文件图层有值，数据库图层
     * （sqlite:/postgresql:）没有本地文件，插件拿不到要素也就无法参与运算。
     * 本方法把「图层的来源表 + 连接参数」翻成 DataProvider 交给插件，
     * 插件用 `fields()` / `getFeatures()` 正常读取即可。
     *
     * 线程：Provider 绑定创建它的线程。在 GUI 线程调用适合只读字段（快），
     *       需要遍历全部要素时请让插件的工作线程调用一次，用完 close()/析构。
     * 范围：文件图层不提供（插件自己按 path 读，避免重复解析 OSM）；
     *       密码只在本次进程内存中保留，工程文件里没有，重开工程需重新输入。
     * @return Provider 所有权归插件；失败返回 nullptr 并写 *error。
     */
    virtual std::unique_ptr<DataProvider> openLayer(const QString &layerId, QString *error)
    {
        Q_UNUSED(layerId);
        if (error)
            *error = QStringLiteral("宿主不支持读取图层数据（需要 v3 插件能力）");
        return nullptr;
    }
};

} // namespace plugin
} // namespace core
