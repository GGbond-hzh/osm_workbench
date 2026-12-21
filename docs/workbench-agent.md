# 工作台助手

在「窗口 → 面板 → 工作台助手」打开面板。输入中文需求，按回车或点「AI 规划」。所有操作指令都交给模型规划，未配置服务、网络失败或模型输出无效时不会回退到短语匹配。

1. 选择服务商，填写 API Key 和模型名。预设 [OpenAI](https://developers.openai.com/api/docs/models/gpt-5-mini) 与 [DeepSeek](https://api-docs.deepseek.com/)，可修改模型名。自定义服务需支持 OpenAI Chat Completions 非流式接口，填写 HTTPS 基础地址（包含所需的版本路径）或完整的 /chat/completions 地址。仅回环地址允许 HTTP。
2. 核对请求正文，点「发送并规划」。接口会收到你填写的指令、模型名、规划规则和可用工具的编号、标题及操作类型。可用工具可反映是否有选区和启用哪些插件。地图内容、地物标识、路径、历史和工具结果不会被自动加入请求。不要把敏感信息写进指令。密钥只用于请求头，不写入工程或设置，切换服务商、修改地址时清空。请求不跟随重定向，停止请求无法撤回已发送的数据。
3. 核对计划后点「确认执行」。修改输入、切换选区或图层会使待确认计划失效。一次最多六步，插件窗口只能安排在最后一步。每一步都有独立可用性检查，中途失败会停止并显示已完成步骤。历史仅留在窗口内。
4. 「可用工具」展示当前可发现的功能。以下是可提的需求，实际步骤由模型返回。

| 中文指令 | 工具 | 结果 |
| --- | --- | --- |
| 查看工作区 | workspace.summary | 返回文件和矢量图层数、编辑状态 |
| 查看选区 | selection.read | 返回当前地物的图层 ID、类型、字符串 ID 与名称 |
| 定位选中地物 | selection.read → selection.focus | 使用上一步的身份信息复核当前选区，调用画布的 focusOnBounds |
| 先读取选区，然后放大一级 | selection.read → view.zoomin | 选区有效才按原生放大命令调整视图，放大中心与菜单相同 |
| 缩小一级、显示全图 | view.zoomout、view.zoomfit | 调用对应的原生视图命令 |
| 示例插件打招呼 | org.example.demo.hello | 打开已启用示例插件的问候框 |
| 打开空间分析 | org.osmworkbench.spatial.tools | 打开已有空间分析工具箱，分析参数和实际运行由用户决定 |

模型只能返回形如 `{"steps":["selection.read","selection.focus"]}` 的计划。工作台验证整份计划并从当前选区构造定位参数。工具只能读取状态、调整视图或打开对话框。没有写入地图、覆盖文件、删除、外发项目数据和运行 shell 的工具。

## 扩展和权限

- `src/app/agent/workbenchagent.cpp` 中的显式目录统一声明原生和插件工具。`tools()` 返回可用项的 ID、来源、中文标题、输入输出 JSON Schema 和 effect。输出 schema 对应 `call()` 成功结果内的 `output` 字段。当前只支持字符串入参，缺少字段、多余字段或类型错误都会拒绝。
- `WorkbenchAgent::call` 每次重新检查权限。视图命令和插件动作经主窗口的 `triggerFeature` 分发，不模拟界面点击。定位复用地图的要素查找定位能力。插件返回 dispatched 只代表入口已调用，不能据此认定空间分析已经完成。
- 助手不会主动查找或加载 DLL。插件需已通过原有管理器加载且初始化成功。动作注册时记录 DLL 所属文件，调用时同时检查插件 ID、文件、处理器、启用状态和待卸载清单。新增插件必须在审阅具体行为后显式增加适配项及回归用例。插件来自独立项目，未随此分支提交。
- 原生插件在同一进程执行，工具白名单不能隔离不可信 DLL。仅安装可信插件。禁用、标记卸载后助手立即拒绝，实际 DLL 释放和文件移除仍遵循宿主重启流程。

## 复测

在已配置 MSVC、Qt 和项目依赖的构建环境中，普通 `tst_projectworkflow` 使用回环 HTTP 模拟模型，覆盖请求范围、取消、异常 JSON、计划失效、无插件、真实加载样例地图、选区读写隔离、定位、视图缩放、未授权指令拒绝和面板输入。外部插件测试须显式指定只含可信测试插件的目录，内含 `osm_plugin_example.dll` 和 `osm_plugin_spatial.dll`。下列命令复用已配置的 out 构建树。

```powershell
$plugins = (Resolve-Path out/fixtures).Path
$env:OSM_WB_TEST_PLUGIN_DIR = $plugins
cmake -S . -B out "-DOSM_AGENT_TEST_PLUGIN_DIR=$plugins"
cmake --build out --target osm_workbench tst_projectworkflow tst_pluginhost tst_pluginabi tst_featurecatalog tst_mapcanvas
ctest --test-dir out -R 'tst_(agent_external|projectworkflow|pluginhost|pluginabi|featurecatalog|mapcanvas)$' --output-on-failure
```

`tst_agent_external` 启动独立的测试宿主，只复制这两个 DLL 到临时目录。对比手动 QAction 与模拟模型返回计划并经确认后打开的真实窗口类型、标题及问候正文，检查禁用、待卸载和处理器移除后的拒绝行为。子进程退出后，由宿主清理临时副本并验证新会话不可调用。模型模拟测试不验证真实服务商的账号、配额或模型理解质量。未提供测试插件目录时不注册此外部测试，不代表已验证实际插件。
