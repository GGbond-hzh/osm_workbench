# 工作台 MCP 服务

工作台对外能力通过 MCP 提供，配置入口在菜单栏「设置 → MCP 服务…」。原「工作台助手」停靠面板与 AI 规划弹窗已移除；`WorkbenchAgent` 保留为 MCP 的工具注册表后端。

## 启用与配置

1. 打开「设置 → MCP 服务…」，勾选「启用 MCP 服务（仅本机）」。勾选后立即在本机命名管道（Windows）/ 域套接字（Unix）上启动控制端点，并把服务名与随机 token 写入运行时文件 `mcp-runtime.json`；取消勾选立即停止监听并删除该文件。开关状态持久化到 `QSettings`（`agent/mcpEnabled`），下次启动自动恢复；若启动失败会复位为关闭并写入事件日志。
2. 客户端以 `osm_workbench.exe --mcp` 作为 stdio MCP 服务器接入（无界面模式，按行 JSON-RPC 2.0，只做转发，不创建第二个工作区）。支持 `initialize`、`tools/list`、`tools/call`、`ping`。WorkBuddy 的 `mcp.json` 写法见 `docs/workbench-mcp-plan.md` 第 8 节。
3. 工具清单由 `WorkbenchAgent::tools()` 统一声明，MCP 客户端通过 `tools/list` 获取；界面上不再有「可用工具」面板按钮。

## 工具与权限

| 工具 | 说明 |
| --- | --- |
| `workspace.summary` | 工作区概要：文件图层数、矢量图层数、是否编辑中 |
| `layer.list` | 图层列表：id、名称、类型、要素数、可见性、激活、是否修改 |
| `selection.read` / `selection.tags` | 当前选区身份与全部标签 |
| `feature.search` | 按名称、数字 ID 或 `key=value` 检索地物（最多 20 条） |
| `qa.summary` | 只读汇总已有拓扑 / 属性 / 质量报告与清洗报告是否可用 |
| `view.snapshot` | 画布截图保存为临时 PNG，返回本机路径 |
| `selection.focus` / `selection.select` | 定位当前选区 / 按身份选中并定位地物 |
| `view.zoomin` / `view.zoomout` / `view.zoomfit` | 视图缩放 |
| `view.center` | 把视野定位到指定 WGS84 经纬度（`lon`、`lat`、`spanMeters`，范围 10～200000 米），并记住该中心；空白图层可用它确定编辑区域 |
| `edit.state` / `element.read` | 查看编辑会话状态 / 按类型与 ID 读取要素（标签与几何摘要） |
| `edit.begin` / `edit.end` | 开始 / 结束当前文件的编辑会话 |
| `edit.create_node` / `edit.create_way` | 新建节点 / 用已有节点新建路径（均带标签对象） |
| `edit.create_line` / `edit.create_area` | 按坐标序列一步新建路径（线状）/ 闭合区域（面状，自动闭合补 `area=yes`） |
| `edit.move_node` / `edit.set_tags` | 移动节点（保留标签）/ 整体替换要素标签 |
| `edit.delete` | 删除节点、路径或关系（被引用或破坏几何时拒绝） |
| `edit.undo` / `edit.redo` | 撤销 / 重做编辑会话中的修改 |
| `layer.new` / `layer.export` | 新建空白 OSM 文件图层 / 把图层导出为 `.osm`（OSM XML）、`.osmx`、`.json`、`.geojson`、`.sqlite`、`.osmnav`（含已应用编辑） |

- MCP 名称把工具 ID 的 `.` 换成 `_`（如 `selection.read` → `selection_read`）。
- 只读工具自动执行；视图类工具在应用内弹出模态确认框（客户端名、工具标题、参数），点「允许」才执行；可勾选「本次运行内允许所有视图操作（不再逐次询问）」，仅本次运行有效；60 秒未响应视为拒绝并自动关闭确认框。
- 编辑类工具（`effect=edit`）每一次调用都会单独弹窗确认，确认框标题为「有外部 MCP 客户端请求修改工作区数据」，且不受「允许所有视图操作」影响；可在某次编辑确认时勾选「本次运行内允许所有编辑操作（不再逐次询问）」，仅本次运行有效且与视图许可分开。只修改当前文件的编辑数据（可在编辑会话中撤销），不会覆盖源文件。响应在应用完成后台编辑任务后才返回，超时 120 秒。
- 会打开窗口的插件工具（如示例插件的问候框、空间分析工具箱）不出现在 MCP 工具列表中，调用会被拒绝。导出、关闭文件、删除文件、执行外部程序与打开插件窗口不通过 MCP 开放。
- 每次外部 `callTool`（自动、批准、拒绝、超时、越权）写入与运行时文件同目录的 `mcp-audit.log`，并同步写入事件日志面板。
- 文件类工具（`effect=file`：`layer.new`、`layer.export`）每一次调用都会单独弹窗确认（标题「有外部 MCP 客户端请求写入本机文件」，不提供「记住」选项）；只创建新文件或导出到不存在的目标，**不会覆盖已有文件**，输出路径必须在已存在的目录下。

协议细节、运行时文件/环境变量、完整测试用例（TC-01～TC-49）见 `docs/workbench-mcp-plan.md`。

## 界面上的新建与导出

- **文件 → 新建 OSM 文件（图层）…**（Ctrl+Shift+N）：弹出「新建 OSM 文件（图层）」对话框，可设置 ① 保存路径（「浏览…」）② 坐标参考系（WGS84 / CGCS2000 / GCJ02 / BD09、EPSG:3857、EPSG:3395、UTM、CGCS2000 高斯-克吕格等内建目录全部条目）③ 初始编辑范围（西/东/南/北四至；随坐标系切换为经纬度度值或投影米值，可用「使用当前地图视野」「恢复默认范围」）。对话框实时显示换算后的 WGS84 范围与约多少米 × 多少米；确认后按所选坐标系换算为 WGS84，写出最小 OSM XML 0.6 空白文件并加载激活，画布直接获得该范围。目标文件已存在时会先确认是否覆盖；最近使用的坐标系与范围会记住，下次打开沿用。编辑会话进行中不可新建图层。
- **空白图层的默认编辑范围**：OSM 按规范恒为 WGS84 经纬度（EPSG:4326），文件本身不携带投影，空白文件也没有要素范围。为了让画布有经纬度↔像素换算（否则网格、缩放、定位与绘制工具全部不可用），新建的空白图层会自动获得一个初始编辑范围：中心默认取最近一次有数据的地图中心（首次使用为 116.3974°E、39.9093°N），显示范围约 400 米。
- **视图 → 定位到经纬度…**（`view.gotolocation`）：输入经度、纬度与显示范围（米），把视野定位到该处并记住中心，之后新建的空白图层也会从那里开始；空白图层上直接绘制即可，不需要先重投影。
- **文件 → 导出勾选图层为 OSM XML…** 与导出对话框中的 `OSM XML (*.osm)`：把勾选的文件图层按工作区数据（包含已应用编辑）写出为标准 OSM XML 0.6，可用于把编辑结果保存成 `.osm` 文件；源文件不会被覆盖。

## 扩展和权限

- `src/app/agent/workbenchagent.cpp` 中的显式目录统一声明原生和插件工具。`tools()` 返回可用项的 ID、来源、中文标题、说明、输入输出 JSON Schema 和 effect。当前只支持字符串入参，缺少字段、多余字段或类型错误都会拒绝。
- `WorkbenchAgent::call` 每次重新检查权限。视图命令和插件动作经主窗口的 `triggerFeature` 分发，不模拟界面点击。
- 插件需已通过原有管理器加载且初始化成功；动作注册时记录 DLL 所属文件，调用时同时检查插件 ID、文件、处理器、启用状态和待卸载清单。新增插件必须在审阅具体行为后显式增加适配项及回归用例。插件来自独立项目，未随此分支提交。
- 原生插件在同一进程执行，工具白名单不能隔离不可信 DLL。仅安装可信插件。

## 复测

在已配置 MSVC、Qt 和项目依赖的构建环境中，`tst_projectworkflow` 覆盖：工具注册表调用与越权拒绝（`workbenchAgentTools`）、MCP 设置/确认框/审计（`agentMcpControlAndTools`）、MCP 编辑全流程（`agentMcpEditing`：编辑会话、新建/移动/改标签/删除、按坐标建线与建面、撤销重做、拒绝路径、记住编辑许可、源文件不被修改）、MCP 文件操作（`agentMcpFiles`：新建空白 OSM 图层、导出 `.osm`/`.osmx`、OSM XML 往返校验、拒绝覆盖已有文件）、空白图层默认编辑范围与 `view.center` / `view.gotolocation`（`blankLayerDefaultExtent`）、新建 OSM 对话框的参考系/范围换算与端到端流程（`newOsmFileDialogRangeAndCrs`、`newOsmLayerDialogFlow`）、`osm_workbench.exe --mcp` 端到端桥接（`agentMcpStdioBridge`），以及外部插件门控（`agentPluginSession` / `agentExternalPlugins`）。下列命令复用已配置的调试构建树（先进入 `scripts\env.bat` 环境）：

```powershell
$plugins = (Resolve-Path out/fixtures).Path
$env:OSM_WB_TEST_PLUGIN_DIR = $plugins
cmake -S . -B out "-DOSM_AGENT_TEST_PLUGIN_DIR=$plugins"
cmake --build out --target osm_workbench tst_projectworkflow tst_pluginhost tst_pluginabi tst_featurecatalog tst_mapcanvas
ctest --test-dir out -R 'tst_(agent_external|projectworkflow|pluginhost|pluginabi|featurecatalog|mapcanvas)$' --output-on-failure
```

`tst_agent_external` 启动独立的测试宿主，只复制这两个 DLL 到临时目录，对比手动 QAction 与 `WorkbenchAgent::call` 打开的真实窗口类型、标题及问候正文，并检查禁用、待卸载和处理器移除后的拒绝行为。未提供测试插件目录时不注册此外部测试。应用内不再发起任何模型请求，模型规划相关的账号、配额与理解质量不再适用。
