// ============================================================================
// featurecatalog.h —— 功能目录：全部功能按钮的唯一数据源
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：用一张静态表描述程序里每一个「功能项」——已实现的和尚未实现的。
//       菜单栏、工具栏、功能路线图面板、规划说明对话框全部由这张表渲染，
//       不存在第二份清单；新增功能 = 表里加一条 + 改 status + 注册处理器。
// 思路：FeatureSpec 是纯数据；FeatureStatus 区分已实现/规划中。规划中的项
//       也必须可点击（需求：先把按钮摆出来，后续接算法），点击后由
//       PlannedFeatureDialog 展示算法规划。菜单路径用 "/" 分隔的层级串，
//       由 MainWindow 组装成菜单树。
// 调用：MainWindow::buildMenus/buildToolBars、RoadmapDock、
//       PlannedFeatureDialog 均只读本目录。
// ============================================================================

#pragma once

#include <QCoreApplication>
#include <QKeySequence>
#include <QString>
#include <QStringList>
#include <QVector>

namespace app {

// 功能归属：用于「工具」菜单分组与功能路线图分组
enum class FeatureJob {
    None,           // 与课程作业无关的基础功能
    Editor,         // 地图编辑（规划）
    Job2CleanQa,    // 第2次作业：数据清洗与质检
    Job3GeoExport,  // 第3次作业：坐标转换与标准化导出
    Job4Toolkit,    // 第4次作业：完整工具与用户体验
};

// 菜单归属：内置功能进「工具」菜单，插件贡献的功能进顶级的「插件」菜单。
// 用字段而不是解析 menuPath 首段来判断——首段文字是翻译过的，比较字面量很脆。
enum class FeatureMenu {
    Tools,
    Plugins,
};

// 实现状态：Implemented 的项必须在 MainWindow::registerHandlers() 中注册
// 处理器，否则触发时只会打印 qWarning（运行时防御）。
enum class FeatureStatus {
    Implemented,
    Planned,
};

struct FeatureSpec {
    QString id;      // 稳定标识，如 "file.open" / "job2.topology.dangling"
    QString title;   // 菜单/按钮显示名
    QString menuPath;   // 菜单路径，"/" 分隔；空串表示只出现在工具栏
    QKeySequence shortcut;
    FeatureStatus status = FeatureStatus::Planned;
    FeatureJob job = FeatureJob::None;
    FeatureMenu menu = FeatureMenu::Tools;   // 进哪个顶级菜单
    QString summary;         // 一句话说明（菜单 statusTip / 工具提示）
    QString algorithm;       // 计划采用的算法与实现要点（规划对话框正文）
    QString expectedOutput;  // 预期的输出产物
    QStringList dependencies; // 依赖的源码目录 / 命名空间
    QString toolbarGroup;    // "file" | "view" | "draw"；空串表示不进工具栏
    QString iconKey;         // 传给 app::makeIcon() 的图标 key；空串表示无图标
    int order = 0;           // 同一父路径下的排序权重
    // 工具栏上的短标签。菜单名要写全（「导出为 OSMX（二进制中间格式）…」），
    // 工具栏却只要两个字；留空表示沿用 title。经 QAction::setIconText() 生效，
    // 同一个 QAction 在菜单与工具栏上呈现不同文案。
    QString toolbarText;
    // false = 只出现在菜单/路线图，不进入工具箱（已迁移到图层右键的导出项、
    // 已收进帮助菜单的效率工具）。
    bool toolboxVisible = true;

    bool inToolbar() const { return !toolbarGroup.isEmpty(); }

    // 工具栏按钮上显示的文案
    QString toolbarLabel() const { return toolbarText.isEmpty() ? title : toolbarText; }
};

class FeatureCatalog
{
    Q_DECLARE_TR_FUNCTIONS(FeatureCatalog)
public:
    static const QVector<FeatureSpec> &all();
    static const FeatureSpec *find(const QString &id);
    static QVector<const FeatureSpec *> byJob(FeatureJob job);
    // 目录中出现过的全部作业分组（含 None），按固定顺序
    static QVector<FeatureJob> jobs();

    // ---- 运行期追加（插件用）----
    // 生命周期约定：所有追加必须发生在构造 MainWindow 之前（buildActions()
    // 会一次性读 all() 建 QAction），随后调用 freeze()。freeze 之后
    // registerFeature 一律返回 false，因为 find() 返回的是指向容器元素的
    // 指针，容器再增长就会重分配、让所有已发出的指针失效。
    //
    // 追加项不做全局排序：FeatureSpec::order 只表示"同一父路径内的顺序"，
    // 跨分组全局排序会把内置条目按 order 拆散，打乱「工具」菜单的分组。
    // 插件项按注册顺序排在末尾，同一插件分组内顺序自然正确。

    /** 追加一条功能项。id 为空、menuPath 不含 '/'、id 已存在或已冻结时返回 false。 */
    static bool registerFeature(const FeatureSpec &spec);
    /** 冻结目录：之后 all() 不再变化。幂等。 */
    static void freeze();
    static bool frozen();

    static QString jobTitle(FeatureJob job);       // "第2次作业 · 数据清洗与质检"
    static QString jobShortTitle(FeatureJob job);  // "作业2" / "基础" / "编辑"
    static QString statusText(FeatureStatus s);    // "已实现" / "规划中"
    // 工具栏分组标题，用于「视图 → 工具栏」子菜单
    static QString toolbarTitle(const QString &group); // "file" -> "文件工具栏"

private:
    static QVector<FeatureSpec> buildAll();
    /** 可写的目录本体：all() 与 registerFeature() 共用同一份静态数据。 */
    static QVector<FeatureSpec> &mutableAll();
};

} // namespace app
