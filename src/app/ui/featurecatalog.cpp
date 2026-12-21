// ============================================================================
// featurecatalog.cpp —— 功能目录的全部条目
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：实现 FeatureCatalog::all()（一张 46 条目的静态表）、find()、byJob()
//       与若干显示名转换。
// 思路：用两个小助手——F() 填「界面相关字段」，D() 填「说明文档字段」——
//       让每条记录保持 2~4 行的可读性。已实现条目集中在文件/视图/帮助，
//       规划条目按三次作业分组，algorithm 字段写清打算用的算法，便于日后
//       对照实现。
// 调用：MainWindow 与各面板只读访问，不修改本表。
// ============================================================================

#include "featurecatalog.h"

#include <QtCore/qdebug.h>

#include <utility>

namespace {

using app::FeatureJob;
using app::FeatureSpec;
using app::FeatureStatus;

// F —— 界面相关字段（id/标题/菜单位置/快捷键/状态/归属/图标/工具栏分组/排序/工具栏短标签）
FeatureSpec F(const QString &id, const QString &title, const QString &menuPath,
              const FeatureStatus status, const FeatureJob job,
              const QString &iconKey = {}, const QString &toolbarGroup = {}, int order = 0,
              const QKeySequence &key = {}, const QString &toolbarText = {})
{
    FeatureSpec s;
    s.id = id;
    s.title = title;
    s.menuPath = menuPath;
    s.shortcut = key;
    s.status = status;
    s.job = job;
    s.iconKey = iconKey;
    s.toolbarGroup = toolbarGroup;
    s.order = order;
    s.toolbarText = toolbarText;
    return s;
}

// D —— 说明文档字段（一句话说明 / 计划算法 / 预期输出 / 依赖模块）
FeatureSpec D(FeatureSpec s, const QString &summary, const QString &algorithm = {},
              const QString &expectedOutput = {}, const QStringList &deps = {})
{
    s.summary = summary;
    s.algorithm = algorithm;
    s.expectedOutput = expectedOutput;
    s.dependencies = deps;
    return s;
}

} // namespace

namespace app {

QVector<FeatureSpec> FeatureCatalog::buildAll()
{
    const auto Impl = FeatureStatus::Implemented;
    const auto Plan = FeatureStatus::Planned;
    const auto NoJob = FeatureJob::None;
    const auto Editor = FeatureJob::Editor;
    const auto J2 = FeatureJob::Job2CleanQa;
    const auto J3 = FeatureJob::Job3GeoExport;
    const auto J4 = FeatureJob::Job4Toolkit;

    const QString kFile = tr("文件");
    const QString kEdit = tr("编辑");
    const QString kView = tr("视图");
    const QString kTools = tr("工具");
    const QString kHelp = tr("帮助");
    const QString kPlugins = tr("插件");

    const QString g2 = kTools + QLatin1Char('/') + tr("数据清洗与质检（作业2）");
    const QString g3a = kTools + QLatin1Char('/') + tr("坐标与投影（作业3）");
    const QString g3b = kTools + QLatin1Char('/') + tr("标准化与导出（作业3）");
    const QString g4 = kTools + QLatin1Char('/') + tr("工具与效率（作业4）");
    // 工程文件（.osmwp）相关的四条命令。menuPath 里带 '/' 的条目会被归入「工具」
    // 菜单的同名子菜单，因此这里给的是「工具/工程文件」；「文件」菜单里手工再放
    // 前三条（同一个 QAction，两处状态天然同步）。
    const QString gProject = kTools + QLatin1Char('/') + tr("工程文件");

    QVector<FeatureSpec> v;
    v.reserve(56);
    auto add = [&v](FeatureSpec s) { v.append(std::move(s)); };

    // ------------------------------------------------------------------
    // 文件
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("file.new"), tr("新建工作区"), kFile, Impl, NoJob,
             QStringLiteral("new"), QStringLiteral("file"), 10, QKeySequence::New, tr("新建")),
          tr("清空当前数据与统计，回到未加载任何文件的初始状态")));
    add(D(F(QStringLiteral("file.new.osm"), tr("新建 OSM 文件（图层）…"), kFile, Impl, NoJob,
             QStringLiteral("new"), {}, 11, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N), tr("新建 OSM…")),
          tr("在弹出窗口中选择保存路径、坐标参考系与初始编辑范围，新建空白 OSM XML 文件并加载为图层"),
          tr("对话框按所选坐标参考系输入范围（地理坐标按度、投影坐标按米），确认时换算为 WGS84 范围；"
             "写出最小 OSM XML 0.6 空文件后交给既有文件图层流程解析并激活，画布直接获得编辑范围"),
          tr("路径 + 坐标参考系 + 初始范围（中心/四至）+ WGS84 预览")));
    // ---- 工程文件（.osmwp）----
    // 工程文件只存配置：图层用了哪些数据源、顺序、显隐、当前选中项；不含任何
    // 要素数据，打开时按路径重新解析，因此几 KB 就能描述一个省级工作区。
    // 三个命令同时挂在「文件」菜单（手工装配）与「工具 → 工程文件」（目录驱动），
    // 用的是同一个 QAction，状态天然同步。
    add(D(F(QStringLiteral("file.project.open"), tr("打开工程…"), gProject, Impl, NoJob,
             QStringLiteral("open"), {}, 12, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_O)),
          tr("打开 .osmwp 工程文件，按其中记录的路径重新加载各数据源图层"),
          tr("读取工程文件里的图层清单与显示配置，逐个解析源文件；源文件缺失时跳过并在事件日志中列出"),
          tr("还原上次的工作区：图层顺序、显隐与要素开关"), {}));
    add(D(F(QStringLiteral("file.project.save"), tr("保存工程"), gProject, Impl, NoJob,
             QStringLiteral("save"), {}, 14, QKeySequence::Save),
          tr("把当前图层配置写回工程文件（只写路径与显示状态，不写数据）")));
    add(D(F(QStringLiteral("file.project.saveas"), tr("工程另存为…"), gProject, Impl, NoJob,
             {}, {}, 16, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S)),
          tr("把当前图层配置写到新的 .osmwp 文件；路径优先存成相对新工程文件的相对路径")));
    add(D(F(QStringLiteral("file.project.associate"), tr("注册 .osmwp 文件关联…"),
             gProject, Impl, NoJob, {}, {}, 18),
          tr("把工程文件类型关联到当前程序，之后在资源管理器双击 .osmwp 即可打开"),
          tr("写 HKEY_CURRENT_USER\\Software\\Classes：扩展名 → ProgID → 本程序 open 命令，"
             "并调用 SHChangeNotify 通知外壳刷新；不需要管理员权限"),
          tr("资源管理器里双击 .osmwp 直接启动本程序"), {}));
    add(D(F(QStringLiteral("file.open.navigation"), tr("打开导航文件 (.osmnav)…"), kFile, Impl, NoJob,
             QStringLiteral("open"), {}, 21),
          tr("读取 .osmnav 的道路、POI 和导航属性，在地图中显示只读图层")));
    add(D(F(QStringLiteral("file.open"), tr("打开 OSM 文件…"), kFile, Impl, NoJob,
             QStringLiteral("open"), QStringLiteral("file"), 20, QKeySequence::Open, tr("打开…")),
          tr("选择 .osm / .pbf / .osmx 文件作为当前工作文件，可拖放到窗口直接打开")));
    add(D(F(QStringLiteral("file.parse"), tr("开始解析"), kFile, Impl, NoJob,
             QStringLiteral("parse"), QStringLiteral("file"), 30, QKeySequence(Qt::Key_F5)),
          tr("在后台线程解析当前文件并统计要素与标签分布，解析期间可取消")));
    add(D(F(QStringLiteral("file.cancel"), tr("取消任务"), kFile, Impl, NoJob,
             QStringLiteral("cancel"), QStringLiteral("file"), 40, QKeySequence(Qt::SHIFT | Qt::Key_F5)),
          tr("请求中止当前解析、地图准备、导出或检查任务；未完成的结果不会作为成功报告显示")));
    add(D(F(QStringLiteral("file.close"), tr("关闭当前文件"), kFile, Impl, NoJob,
             QStringLiteral("close"), {}, 50, QKeySequence::Close),
          tr("关闭当前文件并清空统计与标签分布")));
    // 工具栏「导出…」同时列出 OSMX、JSON 与 .osmnav；菜单里另有固定格式条目。
    add(D(F(QStringLiteral("file.export.choose"), tr("导出…"), {}, Impl, NoJob,
             QStringLiteral("export"), QStringLiteral("file"), 60,
             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E), tr("导出…")),
          tr("导出当前解析结果，在保存对话框中选择 OSMX、JSON 或标准化导航数据 .osmnav")));
    add(D(F(QStringLiteral("file.export.osmx"), tr("导出为 OSMX（二进制中间格式）…"), kFile, Impl, NoJob,
             QStringLiteral("export"), {}, 61, QKeySequence()),
          tr("把当前数据写成本工程的二进制中间格式 .osmx，含幻数、版本与要素数据")));
    add(D(F(QStringLiteral("file.export.osm"), tr("导出为 OSM XML…"), kFile, Impl, NoJob,
             {}, {}, 62, QKeySequence()),
          tr("把左侧勾选的完整文件图层导出为标准 OSM XML 0.6 文件 .osm（包含已应用的编辑），可用于保存编辑结果")));
    add(D(F(QStringLiteral("file.export.json"), tr("导出为 JSON…"), kFile, Impl, NoJob,
             {}, {}, 70, QKeySequence(Qt::CTRL | Qt::Key_E)),
          tr("把当前数据导出为 JSON，采用流式写出以控制大文件的内存峰值")));
    add(D(F(QStringLiteral("file.export.normalized"), tr("导出为 .osmnav（自定义导航格式）…"), kFile, Impl, J3,
             QStringLiteral("export"), {}, 80),
          tr("按 .osmnav v1 导出路网 / POI / ID 偏移索引和名称倒排索引"),
          tr("后台合并左侧勾选的完整文件图层，先按 OSM way/node 规范化路网和 POI，"
             "再写入 256 字节定长头、变长记录与持久化索引。包含已应用的编辑和自动清洗结果。"),
          tr("标准化导航数据文件 .osmnav"),
          { QStringLiteral("src/core/io/format"), QStringLiteral("src/app/exportworker.cpp") }));
    add(D(F(QStringLiteral("file.quit"), tr("退出"), kFile, Impl, NoJob,
             {}, {}, 90, QKeySequence::Quit),
          tr("退出程序；若正在解析或导出，会先请求取消并等待线程回收")));

    // ------------------------------------------------------------------
    // 编辑：会话、撤销/重做、剪贴板与删除。
    // 这一组都有快捷键，也都会出现在地图右键菜单里（编辑会话期间），
    // 菜单与右键菜单共用同一批 QAction，启用状态由画布选择与历史深度决定。
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("edit.session"), tr("开始编辑"), kEdit, Impl, Editor,
             QStringLiteral("select"), QStringLiteral("file"), 48, {}, tr("开始编辑")),
          tr("编辑当前文件的节点、路径与区域；修改会用于地图、重新检测及勾选图层导出，源文件不会被覆盖。")));
    // 撤销栈存的是「被改动要素的前后状态」而不是整份数据快照：省级文件一份就是
    // 几百 MB，逐步留快照会把内存吃光；栈深上限 64 步（AppController）。
    add(D(F(QStringLiteral("edit.undo"), tr("撤销"), kEdit, Impl, Editor, {}, {}, 10,
             QKeySequence::Undo),
          tr("撤销上一步编辑（应用属性、粘贴、删除各算一步）；也可在地图上右键选择"),
          tr("applyEdit 在改数据的同时记录每个被改动要素的前后状态，撤销即把"
             "「改动前」写回、重做写回「改动后」，随后与普通编辑一样重建地图几何"
             "并让旧检测结果失效。历史以编辑会话为范围，停止编辑即清空。"),
          tr("工作区数据回到上一步，可继续重做"), { QStringLiteral("src/app/editmodel.cpp"),
                                                    QStringLiteral("src/app/editing.cpp") }));
    add(D(F(QStringLiteral("edit.redo"), tr("重做"), kEdit, Impl, Editor, {}, {}, 20,
             QKeySequence::Redo),
          tr("重做被撤销的编辑操作（Ctrl+Shift+Z 亦可）"),
          tr("与撤销共用同一份补丁栈，不需要额外算法。"),
          tr("工作区数据前进到被撤销的那一步"), { QStringLiteral("src/app/editing.cpp") }));
    add(D(F(QStringLiteral("edit.cut"), tr("剪切要素"), kEdit, Impl, Editor, {}, {}, 30,
             QKeySequence::Cut),
          tr("把选中要素复制到剪贴板并从工作区删除；删除前需要确认"),
          tr("复制只取标签与经纬度，删除复用节点/路径/关系的删除规则：仍在被关系"
             "引用、或会让引用路径失效的删除会被拒绝。"),
          tr("剪贴板中的要素 + 工作区中的删除结果"), { QStringLiteral("src/app/editmodel.cpp") }));
    add(D(F(QStringLiteral("edit.copy"), tr("复制要素"), kEdit, Impl, Editor, {}, {}, 40,
             QKeySequence::Copy),
          tr("复制选中的节点或路径（标签与几何）到程序内部剪贴板"),
          tr("路径复制为「坐标串」而不是节点 ID：粘贴时新建节点，避免两个要素共用"
             "同一批节点后，改动一个就把另一个也改了。关系暂不支持。"),
          tr("内部剪贴板中的要素快照"), { QStringLiteral("src/app/editing.cpp") }));
    add(D(F(QStringLiteral("edit.paste"), tr("粘贴要素"), kEdit, Impl, Editor, {}, {}, 50,
             QKeySequence::Paste),
          tr("把剪贴板中的要素粘贴为新建要素；右键粘贴落在鼠标位置"),
          tr("右键菜单粘贴把几何中心平移到点击处；Ctrl+V 按粘贴次数错开固定步长，"
             "连续粘贴不会叠在一起。面状要素保持 area=yes 与闭合环，新 ID 自动分配。"),
          tr("工作区中的新节点/路径"), { QStringLiteral("src/app/editmodel.cpp") }));
    add(D(F(QStringLiteral("edit.delete"), tr("删除选中要素…"), kEdit, Impl, Editor, {}, {}, 60,
             QKeySequence::Delete),
          tr("删除地图上选中的节点、路径或关系；没有选中时删除编辑面板中已读取的节点"),
          tr("确认后执行：节点会从引用路径中摘掉（闭合路径保持闭合、拒绝使路径失效）；"
             "路径会连带清掉只属于它且无标签的节点；仍被关系引用的要素拒绝删除。"),
          tr("工作区要素删除，导出左侧勾选文件保存"), { QStringLiteral("src/app/editmodel.cpp") }));
    add(D(F(QStringLiteral("edit.find"), tr("查找要素…"), kEdit, Impl, Editor, {}, {}, 80,
             QKeySequence::Find),
          tr("按名称 / ID / 标签键值查找要素，并缩放到命中的地物"),
          tr("画布右上角出现查找栏：名称按包含匹配（不区分大小写，覆盖 name/name:zh/"
             "name:en/ref），纯数字按 ID 精确查，`key=value` 按标签键值查。命中多条时"
             "用 ▲/▼ 循环跳转，每次跳转都把视野缩放到该要素并选中它。只搜当前活动图层。"),
          tr("查找栏 + 画布定位与高亮"), { QStringLiteral("src/app/featuresearch.cpp") }));

    // ------------------------------------------------------------------
    // 视图
    // ------------------------------------------------------------------
    // 主题三选一 + 快速切换。三选一由菜单里的单选动作呈现，工具栏保留快速切换。
    add(D(F(QStringLiteral("view.theme.system"), tr("跟随系统"), kView, Impl, NoJob,
             QStringLiteral("theme"), {}, 5),
          tr("跟随 Windows 的深色/浅色设置自动切换，系统主题变化时立即生效")));
    add(D(F(QStringLiteral("view.theme.light"), tr("浅色主题"), kView, Impl, NoJob,
             QStringLiteral("theme"), {}, 6),
          tr("白色/浅蓝灰底 + 钴蓝强调色（软件 logo 配色）")));
    add(D(F(QStringLiteral("view.theme.dark"), tr("深色主题"), kView, Impl, NoJob,
             QStringLiteral("theme"), {}, 7),
          tr("深海军蓝底，强调色保持钴蓝家族")));
    add(D(F(QStringLiteral("view.theme.toggle"), tr("切换深色 / 浅色主题"), kView, Impl, NoJob,
             QStringLiteral("theme"), QStringLiteral("view"), 10,
             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_T)),
          tr("在深色与浅色两套色板之间切换；跟随系统时按当前实际模式切换")));
    add(D(F(QStringLiteral("view.zoomin"), tr("放大"), kView, Impl, NoJob,
             QStringLiteral("zoom-in"), {}, 20,
             QKeySequence(Qt::CTRL | Qt::Key_Plus)),
          tr("放大中央地图画布")));
    add(D(F(QStringLiteral("view.zoomout"), tr("缩小"), kView, Impl, NoJob,
             QStringLiteral("zoom-out"), {}, 30,
             QKeySequence(Qt::CTRL | Qt::Key_Minus)),
          tr("缩小中央地图画布")));
    add(D(F(QStringLiteral("view.zoomfit"), tr("适应窗口"), kView, Impl, NoJob,
             QStringLiteral("zoom-fit"), QStringLiteral("view"), 40,
             QKeySequence(Qt::CTRL | Qt::Key_0)),
          tr("让地图范围重新铺满画布")));
    add(D(F(QStringLiteral("view.gotolocation"), tr("定位到经纬度…"), kView, Impl, NoJob,
             QStringLiteral("go-to"), {}, 45, {}),
          tr("把地图视野定位到指定 WGS84 经纬度与显示范围；新建的空白 OSM 图层可先用它确定编辑区域")));
    add(D(F(QStringLiteral("view.fullscreen"), tr("全屏"), kView, Impl, NoJob,
             QStringLiteral("fullscreen"), {}, 50, QKeySequence(Qt::Key_F11)),
          tr("切换主窗口全屏显示")));
    add(D(F(QStringLiteral("view.resetlayout"), tr("重置界面布局"), kView, Impl, NoJob,
             QStringLiteral("reset-layout"), QStringLiteral("view"), 60,
             QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L)),
          tr("把工具栏与停靠面板恢复到默认的位置与可见性")));

    // ------------------------------------------------------------------
    // 工具 / 数据清洗与质检（第2次作业）
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("job2.allchecks"), tr("一键运行六项检查"), g2, Impl, J2,
             QStringLiteral("check"), QStringLiteral("file"), 45, {}, tr("一键检查")),
          tr("一次完成悬挂边、孤立节点、重复节点、道路名称、道路等级及单行标识检查，右侧显示总览并查看明细；复用最近解析数据与已完成结果。")));
    add(D(F(QStringLiteral("job2.topology.dangling"), tr("悬挂边检测"), g2, Impl, J2,
             QStringLiteral("road"), {}, 10),
          tr("检测一端或两端未与其他道路连接的路径（断头路 / 误删残留）"),
          tr("已实现（osm::qa::checkTopology）。先建立「节点 → 被引用次数」反向"
             "索引，度为 1 的节点即悬挂端点，按路径报一条（两端都悬挂时不重复报）。"
             "判定分两级：先看端点附近给定半径（默认 15 m）内有没有别的路径线段，"
             "用网格索引做 3×3 邻格查询，避免端点 × 全量线段的 O(n²)；附近有路却"
             "没接上的是真断链，判为「确认」并把标记落在该端点上；附近没路的符合"
             "合法尽头路的特征，判为「待确认」，报出可查但不当作错误断言。闭合路径"
             "与不足两个节点的路径不参与。"),
          tr("问题清单（路径 ID、悬挂端点、坐标、判定）+ 面板表格 + 画布标注 + CSV"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa"),
            QStringLiteral("src/app/topologyworker") }));
    add(D(F(QStringLiteral("job2.topology.isolated"), tr("孤立节点检测"), g2, Impl, J2,
             QStringLiteral("node"), {}, 20),
          tr("检测不属于任何路径、且没有标签的游离节点"),
          tr("已实现（osm::qa::checkTopology）。遍历 ways 建立被引用节点集合，再"
             "遍历 nodes，凡不在集合中且标签为空的节点判为孤立节点。带标签的游离"
             "节点（如 amenity=bench）视为合法 POI 予以排除。比原规划严格一处："
             "关系（relation）成员里的节点引用同样计入被引用集合——只算 ways 会把"
             "「被关系引用但不属于任何路径」的节点误报成孤立节点。"),
          tr("孤立节点清单（ID + 坐标）与数量统计 + 面板表格 + 画布标注"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa"),
            QStringLiteral("src/app/topologyworker") }));
    add(D(F(QStringLiteral("job2.topology.duplicate"), tr("重复节点检测"), g2, Impl, J2,
             QStringLiteral("node"), {}, 30),
          tr("检测坐标高度重合但 ID 不同的重复节点"),
          tr("已实现（osm::qa::checkTopology）。直接两两比较是 O(n²)，改用空间"
             "分桶：坐标量化到 1e-6°（≈0.1 m）网格后放入 QHash，只在同一格及其 8 "
             "个邻格内做精确距离比较，复杂度降到近似 O(n)；量化用 floor 取整，负"
             "坐标下截断会算错格子。距离阈值可配置（默认 0.5 m），并用并查集把近似"
             "关系聚合成组——只做两两比较会把 A≈B、B≈C 这样的链式重复拆成两组。"
             "每组报一条，组代表取组内最小 id。"),
          tr("重复节点分组清单（组代表、成员数、成员 id、坐标）+ 面板表格 + 画布标注"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa"),
            QStringLiteral("src/app/topologyworker") }));
    add(D(F(QStringLiteral("job2.clean.auto"), tr("一键自动清洗"), g2, Impl, J2,
             QStringLiteral("gear"), {}, 35),
          tr("一次完成孤立节点删除、重复节点合并与悬挂端点吸附，结果写入工作区（源文件不变）"),
          tr("已实现（osm::cleaner::cleanTopology）。判定口径直接复用三项检查的问题"
             "清单，不另写一套判据，因此「检查报出多少」与「清洗改掉多少」永远对得上："
             "①孤立节点删除——无标签、无路径引用、不被关系引用；②重复节点合并——"
             "组内最小 id 为代表，其余节点的标签按键补齐到代表上，路径与关系的节点"
             "引用统一改指代表后删除多余节点；③悬挂端点吸附——只处理「确认断链」"
             "（邻域内确实还有别的道路却没接上），把端点搬到最近线段的投影点并插入"
             "目标路径；投影落在既有顶点 0.5 m 内（重复节点的判定阈值）时直接共用"
             "该顶点，避免吸附自己造出重复节点。"
             "「待确认」的合法尽头路、非道路路径、桥梁/隧道/分层道路一律不动——把"
             "真实的尽头路或立交强行连起来，是把错数据写进结果。清洗后再检查一次，"
             "面板显示的是清洗之后的剩余问题。"),
          tr("工作区清洗结果（可导出保存）+ 修复统计 + 清洗后的拓扑问题清单"),
          { QStringLiteral("src/core/algo/cleaner"), QStringLiteral("osm::cleaner"),
            QStringLiteral("src/app/cleanworker") }));
    add(D(F(QStringLiteral("job2.attr.roadname"), tr("道路名称缺失检测"), g2, Impl, J2,
             QStringLiteral("road"), {}, 40),
          tr("检测带 highway 标签但缺少名称的道路"),
          tr("遍历所有含 highway 标签的路径，检查 name / ref 是否存在，并按等级分级"
             "报告：主干道（motorway/trunk/primary）缺名为严重，次干道与支路为提"
             "示，步行道与自行车道豁免。同时识别 name:* 多语言名称，不强制中英文同时存在；检查主名称的完"
             "整性，供属性补全参考。"),
          tr("缺名道路清单（按等级分组，含路径 ID 与首末节点坐标）"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa") }));
    add(D(F(QStringLiteral("job2.attr.roadclass"), tr("道路等级推断"), g2, Impl, J2,
             QStringLiteral("road"), {}, 50),
          tr("为缺失 highway 标签的路径推断合理等级"),
          tr("依据三组特征加权投票：①连通性——与哪些等级的既有道路共享端点；"
             "②几何特征——长度、曲折度、是否成环；③名称模式——是否含「高速 / "
             "国道 / 省道」等关键词。输出候选等级与置信度，低置信度结果只作建议"
             "不自动写回，保证结论可解释。"),
          tr("推断结果表（路径 ID、候选等级、置信度、判定依据）"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa") }));
    add(D(F(QStringLiteral("job2.attr.oneway"), tr("单行道标识校验"), g2, Impl, J2,
             QStringLiteral("road"), {}, 60),
          tr("校验 oneway 标签与道路几何是否自相矛盾"),
          tr("主判据是单行方向连续性：把 oneway=yes 的路径按顺序拼成链，出现无法"
             "首尾相接、或与相邻单行路径方向冲突的情形即判为可疑。辅助判据包括"
             "非法标签值、环岛显式双向和 motorway 显式双向的待核实提示；闭合单行道路合法，环岛和 motorway 支持隐含单行，条件/可变方向不按固定单行链判错。"),
          tr("可疑单行道清单（路径 ID、冲突类型、涉及节点）"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa") }));
    add(D(F(QStringLiteral("job2.quality.score"), tr("数据质量评分"), g2, Impl, J2,
             {}, {}, 70),
          tr("从完整性、准确性、一致性、时效性四个维度给出 0~100 分"),
          tr("完整性 40%（引用与道路名称），准确性 25%（坐标与路径结构规则），"
             "一致性 20%（标签、确认断链与重复节点），时效性 15%（OSM 要素更新时间，"
             "默认 365 天半衰期）。无适用数据标为 N/A，总分按可用权重归一化并标示覆盖率。"
             "可查看检查数、未通过数与子指标得分；外部清单启用参照评分后，准确性采用道路参照符合率，"
             "并保留原规则诊断。准确性不等同于实测真值准确率。"),
          tr("质量评分卡（总分 + 四维分值 + 扣分项明细）"),
          { QStringLiteral("src/core/qa"), QStringLiteral("osm::qa") }));
    add(D(F(QStringLiteral("job2.quality.dashboard"), tr("数据质量可视化仪表盘"), g2, Impl, J2,
             {}, {}, 80),
          tr("集中展示问题点地图标注、原始问题分布和修复前后问题数量"),
          tr("已实现总分环、四维雷达、评分明细、问题分布与修复前后对比。"
             "评分和首次基线按文件图层保存；编辑后失效，自动清洗后复检评分。"
             "所有图表均用 QPainter 绘制。"),
          tr("仪表盘面板 + 画布问题点图层 + 修复前后对比图"),
          { QStringLiteral("src/app/ui/docks"), QStringLiteral("src/core/qa") }));

    // ------------------------------------------------------------------
    // 工具 / 坐标与投影（第3次作业）
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("job3.coord.convert"), tr("坐标转换工具（WGS84 / GCJ02 / BD09）"),
             g3a, Impl, J3, {}, {}, 10),
          tr("在 WGS84、CGCS2000、火星坐标 GCJ02、百度坐标 BD09 之间互转"),
          tr("WGS84→GCJ02 采用公开的偏移量解析式：先由纬度算出多项式系数，再叠加"
             "长周期正弦项得到 dLat / dLon，并对中国境外坐标直接返回原值。"
             "GCJ02→WGS84 没有闭式逆解，用不动点迭代（通常 2–3 次收敛）；"
             "GCJ02↔BD09 为固定极坐标变换。精度验证见 docs/reports/"
             "coord-transform-validation.md。"),
          tr("工具箱「坐标与投影 → 坐标转换」或右侧面板的「坐标转换（基准面）…」："
             "只列出地理坐标系（WGS84/CGCS2000/GCJ02/BD09），选输入图层与目标后"
             "生成一张完整的只读内存图层（不抽样），需要时在图层列表点「导出」"
             "写盘；目标列表按 WGS 84 / CGCS2000 分组折叠。"
             "CLI --coord（点表，或 --input 对整个文件批量转换）+ 与 "
             "coordTransform_py / pyproj 对比的精度验证报告"),
          { QStringLiteral("src/core/data/geometry"), QStringLiteral("core") }));
    add(D(F(QStringLiteral("job3.coord.projection"), tr("投影转换（Web 墨卡托 EPSG:3857）"),
             g3a, Impl, J3, {}, {}, 20),
          tr("在经纬度与 Web 墨卡托平面坐标之间转换"),
          tr("正投影 x = R·λ，y = R·ln(tan(π/4 + φ/2))，R 取 WGS84 赤道半径 "
             "6378137 m；反投影 λ = x/R，φ = atan(sinh(y/R))。对 |φ| > "
             "85.05112878° 做截断（该纬度以外投影发散）；CLI 在备注列写完整提示，"
             "重投影图层的数据里是截断后的米制值。结果与 pyproj EPSG:3857 "
             "抽样比对验证。"),
          tr("工具箱「坐标与投影 → 投影转换」或面板的「投影转换…」：只列出投影"
             "坐标系（EPSG:3857、EPSG:3395、WGS84 UTM 1–60 带、CGCS2000 3° 高斯-"
             "克吕格 CM 75E–135E），生成完整内存图层（画布按经纬度绘制，米制值在"
             "数据与导出文件里），再按需导出 CSV / OSMX / JSON + "
             "CLI --project（含 --input 图层批量，to4326 仅限点表）+ 与 pyproj / "
             "EPSG 定义的一致性验证数据"),
          { QStringLiteral("src/core/data/geometry"), QStringLiteral("core") }));

    // ------------------------------------------------------------------
    // 工具 / 标准化与导出（第3次作业）
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("job3.format.spec"), tr("标准化导航数据格式…"), g3b, Impl, J3,
             {}, {}, 10),
          tr("查看已实现的 .osmnav v1 统一路网 / POI / 索引格式及其导出入口"),
          tr("文件结构为「定长头 + 变长记录 + 偏移索引」：头部记录坐标系、投影参"
             "数、生成时间、数据来源与版本号；主体分三段——路网段（等级、名称、"
             "单双向、限速、拓扑连接）、POI 段（分类、名称、地址、坐标）、索引段"
             "（要素 ID → 记录偏移、名称倒排索引）。可流式顺序读，也可按 ID 随机"
             "读。"),
          tr("格式规范文档 + 读写实现 + 往返一致性测试"),
          { QStringLiteral("src/core/io/format"), QStringLiteral("docs/design/navigation-data-format.md") }));
    add(D(F(QStringLiteral("job3.export.geojson"), tr("导出为 GeoJSON…"), g3b, Impl, J3,
             {}, {}, 20),
          tr("按 RFC 7946 导出为通用 GeoJSON"),
          tr("输出 FeatureCollection：节点→Point，路径→LineString（闭合且带面状"
             "标签时→Polygon），关系中的 multipolygon 按外环/内环组装为 "
             "MultiPolygon；标签放入 properties，ID 保留为 id 字段；坐标按 "
             "[lon, lat] 顺序。采用流式写出以控制大文件的内存峰值（与现有 "
             "OsmJsonExporter 相同的增量策略）。"),
          tr("标准 GeoJSON 文件（可被 QGIS / geojson.io 直接打开）"),
          { QStringLiteral("src/core/exporter"), QStringLiteral("src/core/io") }));
    add(D(F(QStringLiteral("job3.export.sqlite"), tr("导出为 SQLite…"), g3b, Impl, J3,
             {}, {}, 30),
          tr("导出为带索引的 SQLite 数据库"),
          tr("点图层只显示带标签节点。底层保留全部有效节点的经纬度、完整标签、路径节点顺序、关系成员及角色。"),
          tr("带空间索引的 SpatiaLite 数据库"),
          { QStringLiteral("src/core/io/format/spatialstore.cpp") }));
    add(D(F(QStringLiteral("job3.export.custom"), tr("可配置文本导出…"), g3b, Plan, J3,
             {}, {}, 40),
          tr("按用户配置的字段与分隔符导出为文本表格"),
          tr("复用标准化格式的字段定义，在导出配置界面中勾选输出字段、选择分隔符"
             "与编码，导出 CSV 或制表符分隔文本；并支持用户自定义模板串（字段占"
             "位符替换）。"),
          tr("按用户配置生成的文本 / 表格文件"),
          { QStringLiteral("src/core/exporter") }));

    // ------------------------------------------------------------------
    // 工具 / 工具与效率（第4次作业）
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("job4.batch.process"), tr("批量处理…"), g4, Impl, J4,
             {}, {}, 10),
          tr("一次选择多个文件，按同一处理流程批量执行"),
          tr("多选左侧文件图层后，统一执行拓扑检查、道路属性检查、四维质量评分、"
             "自动清洗和坐标转换；单图层失败不中断整批。后台按图层顺序执行，复用"
             "单图层工具的核心算法。每个图层优先使用工作区中的编辑/清洗结果，否则"
             "读取源文件；处理后的坐标数据可按 OSMX 或 JSON 另存，源文件不改动。"),
          tr("批次 CSV 报告（每图层质量、检查数、清洗量、耗时与输出路径）+ 可选处理后图层"),
          { QStringLiteral("src/app/ui"), QStringLiteral("src/core") }));
    add(D(F(QStringLiteral("job4.compare.diff"), tr("数据对比…"), g4, Impl, J4,
             {}, {}, 20),
          tr("对比两个版本数据，列出新增 / 删除 / 修改的要素"),
          tr("按类型与 OSM ID 匹配节点、路径和关系，比较标签、坐标与有序引用。"
             "地图可叠加或切换蓝色旧版与橙色新版，支持查看属性、定位移动点和导出 CSV。"),
          tr("差异清单、蓝橙叠加地图、修改前后详情、CSV 报告"),
          { QStringLiteral("src/core/algo/diff"), QStringLiteral("src/app/datacomparison.cpp") }));
    add(D(F(QStringLiteral("job4.perf.config"), tr("性能优化配置…"), g4, Plan, J4,
             {}, {}, 30),
          tr("集中配置影响解析与导出性能的参数"),
          tr("管理以下参数：单次解析的内存上限、是否启用汇总模式（summaryOnly）、"
             "标签哈希预留桶数、导出分块大小、批处理并发度，持久化到 QSettings，"
             "并根据当前数据规模给出推荐值提示。同时保留性能基线（最近一次解析"
             "的耗时与峰值内存）以便回归对比。"),
          tr("性能配置面板 + 配置持久化 + 基线对比记录"),
          { QStringLiteral("src/app/ui"), QStringLiteral("src/core") }));
    add(D(F(QStringLiteral("job4.ux.guide"), tr("操作引导"), kHelp, Impl, J4,
             {}, {}, 40),
          tr("首次启动时的分步操作引导，可从帮助菜单随时重播"),
          tr("用浮层引导用户走完「打开文件 → 解析 → 查看统计 → 工具箱 → 导出 → "
             "获取帮助」主流程，说明卡片锚定到具体工具栏按钮或停靠面板；用户"
             "跳过后不再自动弹出，也可取消勾选「以后启动时自动显示」保留引导。"),
          tr("分步引导浮层（含上一步/下一步/跳过）"),
          { QStringLiteral("src/app/ui/widgets/guideoverlay") }));
    add(D(F(QStringLiteral("job4.docs.manual"), tr("生成用户手册…"), kHelp, Impl, J4,
             {}, {}, 50),
          tr("导出手册 Markdown、HTML 与 Word 可直接打开的 .doc"),
          tr("手写章节来自 docs/user-manual.md，功能参考实时遍历 FeatureCatalog，"
             "按作业分组输出名称、说明、快捷键与实现状态；导出为 Markdown、HTML、"
             "Word 兼容 .doc 与功能清单 CSV，保证手册与程序功能不脱节。"),
          tr("用户手册.md / .html / .doc + 功能清单.csv"),
          { QStringLiteral("src/app/ui/usermanual") }));

    // ------------------------------------------------------------------
    // 绘制工具栏（仿 merkaartor 的 Node / Road / Area；仅出现在工具栏）
    // ------------------------------------------------------------------
    add(D(F(QStringLiteral("tool.select"), tr("选择要素"), {}, Impl, NoJob,
             QStringLiteral("select"), QStringLiteral("view"), 11),
          tr("箭头工具：点击节点、路线或面，右侧查看属性；Esc 清除选择。中键可平移。")));
    add(D(F(QStringLiteral("tool.pan"), tr("平移地图"), {}, Impl, NoJob,
             QStringLiteral("pan"), QStringLiteral("view"), 12),
          tr("小手工具：按住左键拖动地图，不改变要素坐标。")));
    add(D(F(QStringLiteral("tool.zoomin"), tr("放大工具"), {}, Impl, NoJob,
             QStringLiteral("zoom-in"), QStringLiteral("view"), 20),
          tr("放大镜工具：在地图单击放大，或拖框放大指定区域。")));
    add(D(F(QStringLiteral("tool.zoomout"), tr("缩小工具"), {}, Impl, NoJob,
             QStringLiteral("zoom-out"), QStringLiteral("view"), 30),
          tr("缩小镜工具：单击缩小，或拖框按比例缩小并将框中心移到画布中央。")));
    add(D(F(QStringLiteral("tool.node"), tr("节点工具"), {}, Impl, Editor,
             QStringLiteral("node"), QStringLiteral("draw"), 20),
          tr("编辑模式下点击地图创建节点；在右侧编辑坐标与标签"),
          tr("开始编辑后，在画布点击或在右侧输入经纬度创建节点；修改已有节点请使用箭头选择后编辑右侧坐标与标签，再应用到工作区。"),
          tr("新增或修改的节点要素"), { QStringLiteral("src/app/editmodel.cpp"), QStringLiteral("src/app/ui/docks/editordock.cpp") }));
    add(D(F(QStringLiteral("tool.road"), tr("道路工具"), {}, Impl, Editor,
             QStringLiteral("road"), QStringLiteral("draw"), 30),
          tr("绘制折线路径并赋予 highway 等标签"),
          tr("编辑模式下连续点击生成节点链，Enter 或右键结束，Esc 取消。通过引用节点 ID 可复用现有节点，避免产生重"
             "复节点；在右侧编辑属性面板补充 highway 等标签，再应用到工作区。"),
          tr("新增的路径要素"), { QStringLiteral("src/app/editmodel.cpp"), QStringLiteral("src/app/ui/docks/editordock.cpp") }));
    add(D(F(QStringLiteral("tool.area"), tr("区域工具"), {}, Impl, Editor,
             QStringLiteral("area"), QStringLiteral("draw"), 40),
          tr("绘制面状要素（闭合多边形）"),
          tr("连续点击至少三个不同顶点，Enter 或右键完成后自动闭合；区域保存为 closed way，添加 area=yes。暂不创建 "
             "带内环的 multipolygon 关系。"),
          tr("新增的闭合路径或面状关系"), { QStringLiteral("src/app/editmodel.cpp"), QStringLiteral("src/app/ui/docks/editordock.cpp") }));

    // ------------------------------------------------------------------
    // 帮助
    // ------------------------------------------------------------------
    // 「插件」顶级菜单的固定入口：进菜单时不看 menuPath，由 MainWindow 按 id 放。
    // menu 字段标成 Plugins，路线图/快捷键一览里也能归到正确分组。
    {
        FeatureSpec spec = F(QStringLiteral("plugin.manager"), tr("管理并安装插件…"),
                             kPlugins, Impl, NoJob, QStringLiteral("plugin"), {}, 10);
        spec.menu = FeatureMenu::Plugins;
        add(D(spec, tr("查看已安装插件、启用或禁用、从 ZIP 安装；重启后生效")));
    }

    add(D(F(QStringLiteral("help.manual"), tr("使用说明"), kHelp, Impl, NoJob,
             QStringLiteral("help"), {}, 10, QKeySequence(Qt::Key_F1)),
          tr("打开使用说明，介绍主流程与界面构成")));
    add(D(F(QStringLiteral("help.roadmap"), tr("功能路线图"), kHelp, Impl, NoJob,
             QStringLiteral("roadmap"), {}, 20),
          tr("按作业分组展示全部功能的实现进度与依赖模块")));
    add(D(F(QStringLiteral("help.shortcuts"), tr("快捷键一览"), kHelp, Impl, NoJob,
             QStringLiteral("keyboard"), {}, 30, QKeySequence(Qt::CTRL | Qt::Key_F1)),
          tr("按类别搜索当前功能的全部快捷键与画布手势")));
    add(D(F(QStringLiteral("help.about"), tr("关于 OSM Workbench"), kHelp, Impl, NoJob,
             QStringLiteral("about"), {}, 40),
          tr("版本、构建信息与工程说明")));

    // 这些条目已迁移到图层右键菜单或帮助菜单，不再占用工具箱分组：
    // 导出项（OSMX/JSON/导航数据、格式说明、规划中的 GeoJSON/SQLite/自定义）
    // 与作业4的两项文档/引导工具。job 保持不变，路线图分组不受影响。
    const QStringList hiddenFromToolbox = {
        QStringLiteral("file.export.normalized"),
        QStringLiteral("job3.format.spec"),
        QStringLiteral("job3.export.geojson"),
        QStringLiteral("job3.export.sqlite"),
        QStringLiteral("job3.export.custom"),
        QStringLiteral("job4.ux.guide"),
        QStringLiteral("job4.docs.manual"),
    };
    for (auto &spec : v)
        if (hiddenFromToolbox.contains(spec.id))
            spec.toolboxVisible = false;

    return v;
}

const QVector<FeatureSpec> &FeatureCatalog::all()
{
    return mutableAll();
}

QVector<FeatureSpec> &FeatureCatalog::mutableAll()
{
    // 只在首次访问时构建内置表；插件追加直接写进这一份，因此 all() 与
    // registerFeature() 看到的是同一容器。
    static QVector<FeatureSpec> kAll = buildAll();
    return kAll;
}

namespace {
// 冻结标志。freeze() 之后拒绝任何追加：find() 返回的是容器元素指针，
// 容器再增长就会重分配，已发出的指针全部悬垂。
bool g_frozen = false;
} // namespace

bool FeatureCatalog::registerFeature(const FeatureSpec &spec)
{
    if (g_frozen) {
        qWarning("功能目录已冻结，拒绝追加 %s", qPrintable(spec.id));
        return false;
    }
    if (spec.id.isEmpty() || !spec.menuPath.contains(QLatin1Char('/'))) {
        // menuPath 不含 '/' 的条目只会被 buildMenus() 跳过（它只把多级路径
        // 归入「工具」菜单），等于注册了也看不见，属于插件方的 bug
        qWarning("功能 %s 的 menuPath 无效（必须形如 \"插件/分组\"），已忽略",
                 qPrintable(spec.id));
        return false;
    }

    QVector<FeatureSpec> &items = mutableAll();
    for (const FeatureSpec &existing : std::as_const(items)) {
        if (existing.id == spec.id) {
            qWarning("功能 id 重复，保留已有条目: %s", qPrintable(spec.id));
            return false;
        }
    }
    items.append(spec);
    return true;
}

void FeatureCatalog::freeze()
{
    g_frozen = true;
}

bool FeatureCatalog::frozen()
{
    return g_frozen;
}

const FeatureSpec *FeatureCatalog::find(const QString &id)
{
    const QVector<FeatureSpec> &items = all();
    for (const FeatureSpec &s : items) {
        if (s.id == id)
            return &s;
    }
    return nullptr;
}

QVector<const FeatureSpec *> FeatureCatalog::byJob(FeatureJob job)
{
    QVector<const FeatureSpec *> out;
    for (const FeatureSpec &s : all()) {
        if (s.job == job)
            out.append(&s);
    }
    return out;
}

QVector<FeatureJob> FeatureCatalog::jobs()
{
    return { FeatureJob::Job2CleanQa, FeatureJob::Job3GeoExport,
             FeatureJob::Job4Toolkit, FeatureJob::Editor, FeatureJob::None };
}

QString FeatureCatalog::jobTitle(FeatureJob job)
{
    switch (job) {
    case FeatureJob::Job2CleanQa:
        return tr("第2次作业 · 数据清洗与质检");
    case FeatureJob::Job3GeoExport:
        return tr("第3次作业 · 坐标转换与标准化导出");
    case FeatureJob::Job4Toolkit:
        return tr("第4次作业 · 完整工具与用户体验");
    case FeatureJob::Editor:
        return tr("地图编辑（课程外扩展）");
    case FeatureJob::None:
        return tr("基础功能（第1次作业）");
    }
    return {};
}

QString FeatureCatalog::jobShortTitle(FeatureJob job)
{
    switch (job) {
    case FeatureJob::Job2CleanQa:
        return tr("作业2");
    case FeatureJob::Job3GeoExport:
        return tr("作业3");
    case FeatureJob::Job4Toolkit:
        return tr("作业4");
    case FeatureJob::Editor:
        return tr("编辑");
    case FeatureJob::None:
        return tr("基础");
    }
    return {};
}

QString FeatureCatalog::statusText(FeatureStatus s)
{
    return s == FeatureStatus::Implemented ? tr("已实现") : tr("规划中");
}

QString FeatureCatalog::toolbarTitle(const QString &group)
{
    if (group == QLatin1String("file"))
        return tr("文件工具栏");
    if (group == QLatin1String("view"))
        return tr("视图工具栏");
    if (group == QLatin1String("draw"))
        return tr("绘制工具栏");
    return group;
}

} // namespace app
