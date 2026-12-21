# 工作台 MCP 接入方案（feat/workbench-mcp）

本文是「方案 A」的实施计划与测试用例。目标：让本机 MCP 客户端（WorkBuddy 等）通过 `osm_workbench.exe --mcp` 调用工作台内置工具，读取工作区/选区/质检状态、调整地图视图并截取画布，用于辅助操作与诊断。

## 1. 范围

包含：

- MCP v1 工具层扩容：`layer.list`、`selection.tags`、`feature.search`、`qa.summary`、`view.snapshot`、`selection.select`，并保留原有 6 个只读/视图工具。
- GUI 进程内本地控制端点（`QLocalServer`）+ 同 exe 的 `--mcp` stdio 桥（方案 A）。
- 安全：默认关闭、仅本机命名管道/域套接字、随机 token 鉴权、写操作不开放、只读自动 / 视图类内联确认 / 插件弹窗类不开放、审计日志。
- 界面：菜单栏增加「设置」顶层菜单，内含「MCP 服务…」对话框（启用开关与运行状态）；视图类外部调用弹窗确认；审计记录写入事件日志。原「工作台助手」面板与 AI 规划弹窗已移除。

不包含（后续工作包）：

- AgentRunner 多轮 function-calling 循环与对话式界面重写（`PlannerDialog` 保持现状）。
- 会修改数据、写文件、导出、执行 shell、打开插件窗口的工具。
- Streamable HTTP 端点（方案 B）、远程连接。

## 2. 架构

```
MCP 客户端 ──stdio JSON-RPC──▶ osm_workbench.exe --mcp（McpBridge）
                                     │ QLocalSocket（本机）
                                     ▼
                         GUI 进程：McpControlServer（由 MainWindow 持有，开关在 设置 → MCP 服务…）
                                     │ 主线程直接调用（QLocalServer 在 GUI 线程）
                                     ▼
                         WorkbenchAgent 工具注册表 → AppController / MapCanvasWidget / MainWindow
```

- **为什么不用 stdio 服务器直接操作**：MCP 客户端拉起的 `--mcp` 进程是独立的新进程，没有 GUI 工作区，必须转发给正在运行的 GUI 实例。
- **为什么控制端点在 GUI 主线程**：`QLocalServer` 与 `QLocalSocket` 都创建在主线程，信号回到 GUI 线程处理，无需跨线程封送；工具调用都是同步快速操作（不触发后台任务）。
- **单实例**：`QLocalServer` 名称固定按用户区分，先 `removeServer` 再 `listen`，后启动的实例如果监听失败则 MCP 开关保持关闭并提示。

### 2.1 运行时文件与发现

- 运行时文件：`%APPDATA%/OSMWorkbench/OSM Workbench/mcp-runtime.json`（即 `QStandardPaths::AppDataLocation`），内容 `{"server":"<名>","token":"<随机>","pid":<pid>}`，仅启用 MCP 时存在。
- 服务名：`osm_workbench-agent-<home 路径 SHA1 前 12 位>`，避免与其他用户/实例冲突。
- 环境变量（测试与调试用，优先级高于默认值）：
  - `OSM_WORKBENCH_MCP_RUNTIME_FILE`：运行时文件路径
  - `OSM_WORKBENCH_MCP_AUDIT_FILE`：审计日志路径
  - `OSM_WORKBENCH_MCP_SERVER_NAME`：`QLocalServer` 名称
- 审计日志：默认与运行时文件同目录的 `mcp-audit.log`，每行一条 JSON：`time/tool/arguments/decision/ok/message/client`。

### 2.2 控制协议（桥 ↔ GUI，本机 socket，按行 JSON）

请求：`{"id":<数字>,"method":"<方法>","params":{...}}\n`

| 方法 | 参数 | 结果 |
| --- | --- | --- |
| `hello` | `token`、可选 `client`（客户端名/版本） | 校验 token，成功 `{protocol:1,app:"osm_workbench"}`；失败返回 `ok:false` 并断开 |
| `listTools` | 无 | `{tools:[...]}`，仅含 `effect` 为 `read`/`view` 且当前可用的工具 |
| `callTool` | `name`（工具 ID）、`arguments`（对象） | 原始工具结果 `{ok,tool,output,message}`；控制层失败为 `ok:false,message` |
| `ping` | 无 | `{}` |

- 未 `hello` 前发送任何其他方法直接返回失败并断开。
- 单行上限 256KB，超出断开；非法 JSON 返回错误。
- `arguments` 缺失按 `{}` 处理。

### 2.3 MCP stdio 协议（`osm_workbench.exe --mcp`）

按行分隔的 JSON-RPC 2.0（无 Content-Length 头），`stdout` 只写协议响应，日志/错误走 `stderr` 或不输出。

| 方法 | 行为 |
| --- | --- |
| `initialize` | 返回 `protocolVersion`（回显客户端请求的日期版本，非法则 `2025-06-18`）、`capabilities: {tools:{listChanged:false}}`、`serverInfo: {name:"osm-workbench", version:"0.1"}`、`instructions` |
| `notifications/initialized` 等通知 | 无响应 |
| `ping` | 返回 `{}` |
| `tools/list` | 向 GUI 取工具并转换为 `{name, description, inputSchema}`；工具 ID 中的 `.` 换成 `_`（MCP 名称只允许字母数字下划线连字符），如 `selection.read` → `selection_read` |
| `tools/call` | 映射回工具 ID 后转发；成功返回 `{content:[{type:"text",text:"<message>\n<output JSON>"}], isError:false}`，工具级失败 `isError:true`，控制层不可达返回 JSON-RPC 错误 `-32000` |
| 未知方法 | JSON-RPC 错误 `-32601` |
| 非法 JSON | JSON-RPC 错误 `-32700`，`id:null` |

- 每个控制请求使用独立短连接（连接 → hello → 请求 → 响应 → 关闭），桥无长连接状态；`tools/call` 等待上限 180 秒（覆盖人工审批），其余 8 秒。
- `--mcp` 模式不创建 `QApplication`、不加载插件、不显示窗口；`stdin` 关闭后等待在途请求完成再退出（退出码 0）。

## 3. 工具清单（MCP 可见）

| 工具 ID | MCP 名称 | 效果 | 入参 | 输出 | 说明 |
| --- | --- | --- | --- | --- | --- |
| `workspace.summary` | `workspace_summary` | read | 无 | `files,vectors,editing` | 工作区概要（原有） |
| `layer.list` | `layer_list` | read | 无 | `count,activeLayerId,layers[]` | 文件图层与数据库图层：id/name/kind/featureCount/visible/active/modified |
| `selection.read` | `selection_read` | read | 无 | `id,type,layerId,name` | 当前选区（原有） |
| `selection.tags` | `selection_tags` | read | 无 | `id,type,layerId,name,tagCount,tags[{key,value}]` | 当前选中地物全部标签 |
| `feature.search` | `feature_search` | read | `query` | `query,count,truncated,matches[{id,type,layerId,name}]` | 在已加载文件图层中按名称/数字 ID/`key=value` 检索，最多 20 条 |
| `qa.summary` | `qa_summary` | read | 无 | `topologyChecked,topologyIssues,confirmedBroken,isolatedNodes,duplicateGroups,attributesChecked,attributeIssues,qualityAvailable,qualityTotal,cleanAvailable,editing,busy` | 只读汇总当前已有质检结果，不触发检查 |
| `view.snapshot` | `view_snapshot` | read | 无 | `path,width,height` | 画布截图保存为临时 PNG，返回本机路径 |
| `selection.focus` | `selection_focus` | view | `id,type,layerId` | `zoom` | 定位当前选区（原有，需确认） |
| `selection.select` | `selection_select` | view | `id,type,layerId` | `id,type,layerId,name,zoom` | 按身份选中地物并定位（需确认） |
| `view.zoomin` / `view.zoomout` / `view.zoomfit` | 同名下划线版 | view | 无 | `zoom` | 视图缩放（原有，需确认） |
| `view.center` | `view_center` | view | `lon,lat,spanMeters` | `lon,lat,spanMeters` | 定位到指定 WGS84 经纬度与显示范围（10～200000 米），并持久化该中心供空白图层默认编辑范围使用 |
| `edit.state` | `edit_state` | read | 无 | `editing,busy,canUndo,canRedo,undoDepth,redoDepth,activeLayerId` | 编辑会话状态 |
| `element.read` | `element_read` | read | `type,id` | `type,id,exists,editing,tagCount,tags,lon,lat,nodeIds,members` | 按类型与 ID 读取要素（标签与几何摘要） |
| `edit.begin` / `edit.end` | 同名下划线版 | edit | 无 | `editing` | 开始 / 结束编辑会话（每次需确认） |
| `edit.create_node` | `edit_create_node` | edit | `lon,lat,tags` | `type,id,editing,canUndo,canRedo,undoDepth,redoDepth` | 新建节点，返回负数 ID |
| `edit.create_way` | `edit_create_way` | edit | `nodeIds[],tags` | 同上（type=way） | 用已有节点新建路径 |
| `edit.create_line` | `edit_create_line` | edit | `coordinates[{lon,lat}],tags` | 同上（type=way） | 按坐标序列一步新建路径并自动建节点 |
| `edit.create_area` | `edit_create_area` | edit | `coordinates[{lon,lat}],tags` | 同上（type=way） | 按坐标序列新建闭合区域（自动闭合、补 `area=yes`） |
| `edit.move_node` | `edit_move_node` | edit | `id,lon,lat` | 同上 | 移动节点并保留标签 |
| `edit.set_tags` | `edit_set_tags` | edit | `type,id,tags` | 同上 | 整体替换要素标签（`{}` 清空） |
| `edit.delete` | `edit_delete` | edit | `type,id` | 同上 | 删除要素（被引用/破坏几何时拒绝） |
| `edit.undo` / `edit.redo` | 同名下划线版 | edit | 无 | `label,undone,editing,canUndo,canRedo,undoDepth,redoDepth` | 撤销 / 重做 |
| `layer.new` | `layer_new` | file | `path` | `layerId,path,name,featureCount` | 创建空白 `.osm` 文件并加载为新的文件图层（目标必须不存在） |
| `layer.export` | `layer_export` | file | `layerId,path` | `path,format,nodes,ways,relations,workspaceLayers,bytes,elapsedMs` | 导出文件图层：`.osm`（OSM XML）/`.osmx`/`.json`/`.geojson`/`.sqlite`/`.osmnav`，含已应用编辑，目标必须不存在 |

不在 MCP 名单内：`org.example.demo.hello`、`org.osmworkbench.spatial.tools` 等 `open_dialog` 工具（调用会被明确拒绝）。

## 4. 安全与权限

- **默认关闭**：`QSettings` 键 `agent/mcpEnabled`，默认 `false`；仅在「设置 → MCP 服务…」勾选「启用 MCP 服务（仅本机）」后启动监听并写运行时文件，取消勾选即停止监听并删除文件；设置持久化，下次启动自动恢复。
- **仅本机**：`QLocalServer`（Windows 命名管道 / Unix 域套接字），不监听 TCP 端口、不对外暴露。
- **token 鉴权**：启动时生成随机 token 写入运行时文件（Unix 0600）；控制请求必须 `hello` 成功，否则断开。token 不写入设置、不写审计日志。
- **权限分级**：
  - `read`：自动执行。
  - `view`：应用内弹出模态确认框（`McpApprovalDialog`，显示客户端、工具标题、参数），用户点「允许」才执行；可勾选「本次运行内允许所有视图操作（不再逐次询问）」放行后续视图调用（不持久化，重启/重开 MCP 后重置）；60 秒未响应视为拒绝并自动关闭确认框。
  - `edit`：每次调用都弹出确认框（标题「有外部 MCP 客户端请求修改工作区数据」，不受「允许所有视图操作」影响；可在确认框勾选「本次运行内允许所有编辑操作（不再逐次询问）」，仅本次运行有效、与视图许可分开），允许后才提交；只修改当前文件的编辑数据（工作区），可撤销，不覆盖源文件；后台编辑完成（`editApplied`/`editFailed`/`editReverted`/`editingChanged`）后才回传结果，超时 120 秒。
  - `file`：新建/导出文件每次单独弹窗确认（标题「有外部 MCP 客户端请求写入本机文件」，不提供「记住」选项）；只创建新文件或导出到不存在的目标，不覆盖已有文件，父目录必须已存在；导出完成后等待 `exportFinished`/`exportFailed`，新图层等待 `filesLoadFinished`，超时 120 秒。
  - `open_dialog` 及删除文件、执行外部程序：不通过 MCP 开放。
- **入参校验**：沿用 `WorkbenchAgent::call` 的精确字段匹配与字符串类型校验；工具每次调用重新做可用性校验（插件禁用/待卸载立即失效）。
- **审计**：每次 `callTool`（自动执行、确认后执行、拒绝、超时、越权尝试）写一行审计日志，并同步写入事件日志面板。
- **隐私**：`view.snapshot` 只写本机临时目录并把路径返回给 MCP 客户端（客户端可读取该文件）；`layer.list` 只返回图层文件名而非完整路径。

## 5. 代码改动清单

| 文件 | 改动 |
| --- | --- |
| `src/app/agent/workbenchagent.h/.cpp` | 工具说明字段；`schema()` 支持嵌套 JSON Schema；新增 6 个工具实现 |
| `src/app/agent/mcpcommon.h/.cpp` | 运行时文件/审计文件/服务名/tool 名称映射 |
| `src/app/agent/mcpcontrolserver.h/.cpp` | 本地控制服务：鉴权、工具过滤、审批状态机、超时、审计 |
| `src/app/agent/mcpbridge.h/.cpp` | `McpBridge`：JSON-RPC 2.0 解析、tools/list、tools/call 转换、控制客户端；`runMcpStdio` |
| `src/app/agent/agentdock.h/.cpp`、`plannerdialog.h/.cpp` | 删除：原「工作台助手」面板与 AI 规划弹窗；`WorkbenchAgent` 保留为 MCP 后端（移除仅规划器使用的 `preview/executePlan`） |
| `src/app/ui/mainwindow.h/.cpp` | 菜单栏新增「设置 → MCP 服务…」；持有 `WorkbenchAgent` 与 `McpControlServer`；确认队列与确认框弹出；启动时按设置自动恢复；移除 AgentDock 挂载 |
| `src/app/ui/dialogs/mcpsettingsdialog.h/.cpp` | MCP 设置对话框：`McpSettingsEnabled` 开关、`McpSettingsStatus` 状态、接入命令与审计日志路径 |
| `src/app/ui/dialogs/mcpapprovaldialog.h/.cpp` | 外部视图调用确认框：`McpApprovalLabel`/`McpApprovalAllow`/`McpApprovalDeny`/`McpApprovalRemember` |
| `src/app/main.cpp` | 识别 `--mcp`，在创建 `QApplication` 前进入无界面桥模式 |
| `src/app/CMakeLists.txt` | 加入新源文件 |
| `tests/CMakeLists.txt` | `tst_projectworkflow` 依赖 `osm_workbench` 目标（端到端测试需要 exe） |
| `tests/tst_projectworkflow.cpp` | 新增 `agentMcpControlAndTools`、`agentMcpStdioBridge` 用例 |
| `docs/workbench-agent.md` | 增加 MCP 一节，指向本文 |

## 6. 测试用例

自动化用例位于 `tests/tst_projectworkflow.cpp`（离屏运行，不联网，无外部依赖）。

### 6.1 工具层（`agentMcpControlAndTools` 前半）

| 编号 | 场景 | 步骤 | 预期 |
| --- | --- | --- | --- |
| TC-01 | 工具清单 | 空工作区读取 `agent.tools()` | 包含新增 6 个工具与原有 6 个只读/视图工具；每项都有非空 `id/title/summary/effect/inputSchema/outputSchema/source`，`inputSchema.type=object` |
| TC-02 | `layer.list` 空工作区 | 调用 `layer.list` | `ok:true`，`count=0`，`layers=[]`，`activeLayerId` 为空串 |
| TC-03 | `feature.search` 空工作区/空查询 | 分别调用 `query="a"`、`query=""` | 前者 `count=0`；后者 `ok:false` 提示查询不能为空 |
| TC-04 | 无选区读标签 | 调用 `selection.tags` | `ok:false`，提示先选择地物 |
| TC-05 | `qa.summary` 未检查 | 调用 `qa.summary` | `ok:true`，所有 `*Checked/*Available` 为 false，计数为 0 |
| TC-06 | 加载样例后图层/选区/搜索/标签 | 加载 `topology_sample.osm` 并选中第一个节点后依次调用 `layer.list`、`selection.read`、`selection.tags`、`feature.search`（用节点 ID 查询） | `layer.list` 含该图层且 `featureCount>0`、`active=true`；`selection.read` 返回节点 ID/类型/图层/名称；`selection.tags` 返回数组且 `tagCount` 与数组长度一致；`feature.search` 首个匹配的 `layerId/type/id` 与选中一致 |
| TC-07 | `selection.select` 非法参数 | 分别传不存在类型、非数字 ID、不存在的图层/ID | 全部 `ok:false`，画布选区不变 |
| TC-08 | `selection.select` 正常 | 清空选区后调用 `selection.select` 选中样例节点 | `ok:true`，返回的名称与 `selection.read` 一致，画布选区变为该地物，选区变化生效 |
| TC-09 | `view.snapshot` | 调用 `view.snapshot` | `ok:true`，返回的 `path` 文件存在、非空、PNG 魔数正确，`width/height>0` |

### 6.2 本地控制服务（`agentMcpControlAndTools` 后半）

| 编号 | 场景 | 步骤 | 预期 |
| --- | --- | --- | --- |
| TC-10 | 默认关闭 | 新建窗口后检查开关与运行时文件 | 复选框未勾选；运行时文件不存在；连接 socket 失败 |
| TC-11 | 开启服务 | 设置 → MCP 服务…，勾选 `McpSettingsEnabled` | 运行时文件出现且含非空 `server/token/pid`；设置项 `agent/mcpEnabled=true` |
| TC-12 | 未鉴权拒绝 | 新连接直接发 `listTools` | 收到 `ok:false`，连接被断开 |
| TC-13 | 错误 token | `hello` 传错误 token | 收到 `ok:false`，连接被断开 |
| TC-14 | 正确 token + 工具过滤 | `hello` 正确 token 后 `listTools` | `hello` 返回 `ok:true`；工具仅含 `read`/`view`，不含任何 `open_dialog` 工具（如 `org.example.demo.hello`、`org.osmworkbench.spatial.tools`） |
| TC-15 | 弹窗类工具拒绝 | `callTool` 调用 `org.example.demo.hello`（即使不可用） | 返回失败（工具不存在或未开放） |
| TC-16 | 只读自动执行 | `callTool` 调用 `workspace.summary` | 无确认框出现，直接返回 `ok:true` 与输出 |
| TC-17 | 视图调用需审批-拒绝 | `callTool` 调用 `view.zoomin`，确认框 `McpApprovalDialog` 出现后点 `McpApprovalDeny` | 请求未返回前缩放未变化；拒绝后返回工具级失败（`message` 含拒绝），缩放不变，确认框隐藏 |
| TC-18 | 视图调用需审批-允许 | 再次调用 `view.zoomin`，点 `McpApprovalAllow` | 返回 `ok:true`，缩放变化，确认框隐藏 |
| TC-19 | 记住视图许可 | 勾选 `McpApprovalRemember` 后调用 `view.zoomout`，点允许；再连续调用 `view.zoomout` | 第一次需审批；后续不再弹确认框直接执行，缩放连续变化 |
| TC-20 | 审计日志 | 读取审计文件 | 每次调用各占一行，含 `tool/arguments/decision/ok/message/time/client`，决策区分 `auto/approved/denied` |
| TC-21 | 关闭服务 | 取消勾选 `McpSettingsEnabled` | 运行时文件被删除，设置项为 false，新连接失败 |
| TC-22 | 审批超时 | 将审批超时环境变量设为 500ms，调用视图工具后不响应 | 返回失败且 `message` 含超时，缩放不变，确认框自动关闭 |

### 6.3 端到端 stdio 桥（`agentMcpStdioBridge`）

| 编号 | 场景 | 步骤 | 预期 |
| --- | --- | --- | --- |
| TC-23 | 进程启动握手 | 以 `--mcp` 启动构建出的 `osm_workbench.exe`，发送 `initialize` | 返回 `protocolVersion`、`capabilities.tools`、`serverInfo.name=osm-workbench` |
| TC-24 | 工具列表转换 | 发送 `notifications/initialized` 与 `tools/list` | 收到 `tools` 数组；名称形如 `workspace_summary`（无点号），每项有非空 `description` 和 `inputSchema`；包含 `layer_list`、`view_snapshot` 等 |
| TC-25 | 只读工具调用 | `tools/call` 调用 `workspace_summary` | `isError:false`，`content[0].type=text`，文本含消息与 JSON 输出 |
| TC-26 | 快照工具调用 | `tools/call` 调用 `view_snapshot` | `isError:false`，文本中的路径指向真实存在的 PNG 文件 |
| TC-27 | 视图审批联动 | `tools/call` 调用 `view_zoomin`，GUI 端出现确认框 `McpApprovalDialog` 后点击允许 | 进程不提前返回；允许后收到 `isError:false`，缩放变化 |
| TC-28 | 协议错误处理 | 发送非法 JSON、未知方法 | 分别返回 `-32700`（id 为 null）与 `-32601` 错误 |
| TC-29 | 退出 | 关闭子进程 stdin | 子进程在超时内正常退出，退出码 0 |
| TC-30 | 无 GUI 时的错误 | 关闭 MCP 后运行桥并发送 `tools/list` | 返回 `-32000` JSON-RPC 错误（提示工作台未运行或未开启 MCP），进程不崩溃 |

### 6.4 MCP 编辑类工具（`agentMcpEditing`）

| 编号 | 场景 | 预期 |
| --- | --- | --- |
| TC-33 | 参数类型校验 | `edit.create_node` 传字符串经度被拒绝；`listTools` 含 11 个编辑/元素读取工具且无 `open_dialog` |
| TC-34 | 编辑确认不受视图许可影响 | 先勾选「允许本次运行内所有视图操作」放行一次视图调用，再调用 `edit.begin` 仍弹出「修改工作区数据」确认框 |
| TC-35 | 编辑会话与状态 | 允许 `edit.begin` 后异步返回 `editing:true`；`edit_state` 返回 `editing:true` |
| TC-36 | 拒绝路径 | 拒绝 `edit.create_node` 返回「用户拒绝了本次调用」，工作区无变化 |
| TC-37 | 新建/移动/改标签 | 允许后返回负数节点 ID；`element_read` 读到坐标与标签；`edit.move_node` 改坐标保留标签；`edit.set_tags` 整体替换标签 |
| TC-38 | 新建路径/撤销/重做 | `edit_create_way` 用新节点与已有节点建路径；`edit.undo` 后路径不存在且 `canRedo=true`；`edit.redo` 后恢复 |
| TC-39 | 删除校验 | 删除被路径引用的节点异步失败（「不能删除节点…」）；先删路径再删节点成功 |
| TC-40 | 结束会话与源文件保护 | `edit.end` 后 `editing=false`、图层 `modified=true`；源文件字节与编辑前完全一致；再调用编辑工具先确认后被拒绝（提示先进入编辑会话） |
| TC-41 | 审计 | 审计日志记录编辑调用的 `approved`（含成功与失败）与 `denied` 决策 |

### 6.5 MCP 文件操作与界面新建/导出（`agentMcpFiles`）

| 编号 | 场景 | 预期 |
| --- | --- | --- |
| TC-42 | 新建空白 OSM 图层 | `layer.new` 确认后创建 `.osm` 空白文件并异步加载：图层唯一且激活、`featureCount=0`、文件含 `<osm version="0.6">` 且无要素 |
| TC-43 | 不覆盖已有文件 | 对已存在路径调用 `layer.new` 返回失败（含「已存在」），原文件不变 |
| TC-44 | 非法参数 | 非 `.osm` 后缀、父目录不存在均失败 |
| TC-45 | 导出 OSM XML | 编辑新图层后 `layer.export` 导出 `.osm`：确认框标题为「写入本机文件」且无记住选项；返回 nodes=5/ways=2；XML 可解析、含建筑/道路标签与 `area=yes`、闭合节点引用 |
| TC-46 | 导出校验 | 已存在目标、不支持的 `.txt`、未知图层均失败且不写文件 |
| TC-47 | 既有格式兼容 | 同一工具导出 `.osmx` 成功并返回 format=osmx |
| TC-48 | 拒绝路径 | 拒绝导出后目标文件不存在 |
| TC-49 | 审计 | 审计日志记录 `layer.new` 与 `layer.export` 的 approved 成功项；界面功能目录/菜单包含 `file.new.osm`（新建 OSM 文件）与 `file.export.osm`（导出为 OSM XML） |

### 6.6 空白图层默认编辑范围（`blankLayerDefaultExtent`）

| 编号 | 场景 | 预期 |
| --- | --- | --- |
| TC-50 | 空白 OSM 图层获得默认范围 | 加载 0 要素的 `.osm` 后画布 `hasBounds()==true`，范围中心为默认 116.3974°E、39.9093°N，南北跨度约 400 米 |
| TC-51 | `view.center` 定位 | 传入 `lon=121.47,lat=31.23,spanMeters=800` 返回 `ok:true`，画布范围中心与跨度更新，`view/editCenter*` 设置持久化 |
| TC-52 | 参数校验 | 经度 200、纬度 -91、范围 5 米、缺少参数均返回失败，画布范围保持不变 |
| TC-53 | 功能入口 | 工具列表含 `view.center`（effect=view）；功能目录含已实现的 `view.gotolocation` 且主窗口有对应 `QAction` |
| TC-54 | 新建对话框校验 | 路径为空/后缀非 `.osm` 时「确定」禁用；西界 >= 东界时禁用；填写合法路径与范围后启用 |
| TC-55 | 新建对话框坐标系 | 默认 EPSG:4326；切到 EPSG:3857 后四至数值变为米且换算回 WGS84 与初始范围一致；EPSG:32650、GCJ02 同样可换算为有效 WGS84 范围 |
| TC-56 | 默认范围持久化 | `saveDefaultEditBounds` / `loadDefaultEditBounds` 往返一致 |
| TC-57 | 端到端新建流程 | 触发 `file.new.osm` → 对话框内选 EPSG:3857 与 121.40~121.42°E、31.22~31.24°N → 确认后写出空白 `.osm` 并加载为图层，画布范围等于所选范围，`view/editCrs=EPSG:3857` |

### 6.7 回归

| 编号 | 场景 | 预期 |
| --- | --- | --- |
| TC-31 | 既有工具调用与插件门控：`workbenchAgentTools`、`agentPluginSession`、`agentExternalPlugins`（原规划器 UI 用例随弹窗移除而改写） | 保持通过，无行为回退 |
| TC-32 | 插件外部会话用例（提供测试插件目录时） | 保持通过；MCP 不暴露插件弹窗工具 |

## 7. 验收标准

- `osm_workbench.exe --mcp` 可被 MCP 客户端（或测试脚本）启动，完成 `initialize → tools/list → tools/call` 全流程。
- 上述 TC-01～TC-32 全部通过（TC-32 按既有条件运行）。
- MCP 默认关闭；未开启时无监听、无运行时文件；开启后仅本机可连接且必须带 token。
- 任何写数据/删文件/导出/运行外部程序的能力都不出现在 MCP 工具列表中，也不能通过 `tools/call` 调起。

## 8. 实施状态（2026-12-21，分支 feat/workbench-mcp）

已完成：工具层扩容（第 3 节全部工具）、`McpControlServer`、`McpBridge` + `--mcp` 入口。随后按新需求移除「工作台助手」面板与 AI 规划弹窗，MCP 开关与状态移入菜单栏「设置 → MCP 服务…」设置对话框，视图类确认改为模态弹窗 `McpApprovalDialog`，审计记录写入事件日志；自动化用例 TC-01～TC-30 与回归 TC-31 已同步改写并通过。

运行方式（MSVC + Ninja 调试构建；先 `scripts\env.bat`，本机缺少 SDK 工具路径时把 Windows Kits 的 `bin\10.0.26100.0\x64` 加入 `PATH`）：

```powershell
cmake --build build\ninja-debug --target osm_workbench tst_projectworkflow
ctest --test-dir build\ninja-debug -R "^tst_projectworkflow$" --output-on-failure
# 或单独跑新增用例
build\ninja-debug\tst_projectworkflow.exe -platform offscreen agentMcpControlAndTools
build\ninja-debug\tst_projectworkflow.exe -platform offscreen agentMcpStdioBridge
```

客户端配置示例（~/.workbuddy/mcp.json 中的 stdio 服务器条目）：

```json
{
  "mcpServers": {
    "osm-workbench": {
      "command": "D:/qt_application/osm_workbench/build/ninja-debug/osm_workbench.exe",
      "args": ["--mcp"]
    }
  }
}
```

已完成编辑批：`WorkbenchAgent` 新增 `Effect::Edit` 与 13 个编辑/元素读取工具（含按坐标建线 `edit.create_line`、建面 `edit.create_area`）、入参升级为类型化 JSON Schema 校验；`McpControlServer` 对 edit 逐次确认（可选本次运行内记住编辑许可，与视图许可分开）并异步等待编辑完成（`agentMcpEditing` 覆盖）。控制服务同时接受工具 ID 与 MCP 名称（含下划线形式），MCP 桥在未先请求 tools/list 时也能正确调用。

新增文件批：核心库新增 `OsmXmlWriter`（`.osm` 导出，ExportWorker 按后缀分派）；`osmfileutil` 提供空白 OSM 文件创建；`WorkbenchAgent` 新增 `Effect::File` 与 `layer.new` / `layer.export`；`McpControlServer` 对 file 逐次确认并异步等待导出/加载完成；界面新增 `文件 → 新建 OSM 文件（图层）…` 与 `文件 → 导出勾选图层为 OSM XML…`。

新增新建对话框批：`NewOsmFileDialog`（路径 + 坐标参考系 + 初始编辑范围四至 + WGS84 预览 + 使用当前地图视野/恢复默认范围）；`osmfileutil` 新增 `saveDefaultEditBounds` / `loadDefaultEditBounds`；`file.new.osm` 改走该对话框并按所选 CRS 换算范围，MCP `layer.new` 仍使用已记住的默认范围。

注意：需先启动主程序并在菜单「设置 → MCP 服务…」勾选「启用 MCP 服务（仅本机）」，否则桥进程会对 `tools/list` 返回 `-32000`（提示 MCP 服务未开启）。该开关会持久化，开启过的主程序下次启动会自动恢复 MCP 服务。
