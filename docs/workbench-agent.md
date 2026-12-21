# 工作台助手

在「窗口 → 面板 → 工作台助手」打开停靠面板。点击「可用工具」查看当前窗口和已启用插件支持的指令。在输入框按回车执行。历史仅留在窗口内。

| 中文指令 | 工具 | 结果 |
| --- | --- | --- |
| 查看工作区 | workspace.summary | 返回文件和矢量图层数、编辑状态 |
| 查看选区 | selection.read | 返回当前地物的图层 ID、类型、字符串 ID 与名称 |
| 定位选中地物 | selection.read → selection.focus | 使用上一步的身份信息复核当前选区，调用画布的 focusOnBounds |
| 先读取选区，然后放大一级 | selection.read → view.zoomin | 选区有效才按原生放大命令调整视图，放大中心与菜单相同 |
| 缩小一级、显示全图 | view.zoomout、view.zoomfit | 调用对应的原生视图命令 |
| 示例插件打招呼 | org.example.demo.hello | 打开已启用示例插件的问候框 |
| 打开空间分析 | org.osmworkbench.spatial.tools | 打开已有空间分析工具箱，分析参数和实际运行由用户决定 |

首版在本机按短语和两步组合规则解析中文。未接入生成模型，不访问网络、密钥或命令行。输入会先完整解析，未知指令整条拒绝。工作区忙时拒绝执行。支持只读、视图变更、打开对话框三类操作。没有数据写入、撤销、覆盖、删除或外发工具。新增这些能力前需接入宿主授权和撤销机制，覆盖、删除、外发必须先向用户展示范围与后果并等待确认。

## 扩展和权限

- `src/app/agent/workbenchagent.cpp` 中的显式目录统一声明原生和插件工具。`tools()` 返回可用项的 ID、来源、中文短语、输入输出 JSON Schema 和 effect。输出 schema 对应 `call()` 成功结果内的 `output` 字段。当前只支持字符串入参，缺少字段、多余字段或类型错误都会拒绝。
- `WorkbenchAgent::call` 每次重新检查权限。视图命令和插件动作经主窗口的 `triggerFeature` 分发，不模拟界面点击。定位复用地图的要素查找定位能力。插件返回 dispatched 只代表入口已调用，不能据此认定空间分析已经完成。
- 助手不会主动查找或加载 DLL。插件需已通过原有管理器加载且初始化成功。动作注册时记录 DLL 所属文件，调用时同时检查插件 ID、文件、处理器、启用状态和待卸载清单。新增插件必须在审阅具体行为后显式增加适配项及回归用例。插件来自独立项目，未随此分支提交。
- 原生插件在同一进程执行，工具白名单不能隔离不可信 DLL。仅安装可信插件。禁用、标记卸载后助手立即拒绝，实际 DLL 释放和文件移除仍遵循宿主重启流程。

## 复测

在已配置 MSVC、Qt 和项目依赖的构建环境中，普通 `tst_projectworkflow` 覆盖无插件、真实加载样例地图、选区读写隔离、定位、视图缩放、未授权指令拒绝和面板输入。外部插件测试须显式指定只含可信测试插件的目录，内含 `osm_plugin_example.dll` 和 `osm_plugin_spatial.dll`。下列命令复用已配置的 out 构建树。

```powershell
$plugins = (Resolve-Path out/fixtures).Path
$env:OSM_WB_TEST_PLUGIN_DIR = $plugins
cmake -S . -B out "-DOSM_AGENT_TEST_PLUGIN_DIR=$plugins"
cmake --build out --target osm_workbench tst_projectworkflow tst_pluginhost tst_pluginabi tst_featurecatalog tst_mapcanvas
ctest --test-dir out -R 'tst_(agent_external|projectworkflow|pluginhost|pluginabi|featurecatalog|mapcanvas)$' --output-on-failure
```

`tst_agent_external` 启动独立的测试宿主，只复制这两个 DLL 到临时目录。对比手动 QAction 与中文指令打开的真实窗口类型、标题及问候正文，检查禁用、待卸载和处理器移除后的拒绝行为。子进程退出后，由宿主清理临时副本并验证新会话不可调用。未提供测试插件目录时不注册此外部测试，不代表已验证实际插件。
