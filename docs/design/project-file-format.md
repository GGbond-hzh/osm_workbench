# 工程文件格式（.osmwp）设计

- 日期：2026-10-28
- 状态：v2 已实现（打开 / 保存 / 另存为 / 双击关联 / 数据库图层重连）
- 相关代码：`src/core/io/format/projectfile.{h,cpp}`（格式与读写）、`src/app/ui/mainwindow.cpp`（打开/保存流程）、`src/app/fileassociation.cpp`（Windows 文件关联）
- 单元测试：`tests/tst_projectfile.cpp`

## 1. 为什么要有一个工程文件

工作区里通常同时开着几个数据源（省界 OSM、某个城市的 PBF、上一次导出的 OSMX），每个都有自己的显隐、要素开关和叠放顺序。这些是**配置**，不是数据：

- 数据在源文件里，体积从几 MB 到几 GB，重复保存既慢又容易过期；
- 配置只有几百字节，值得单独存成一个可双击、可提交进 git、可发邮件的小文件。

因此 `.osmwp` 只做一件事：**记录"这个工作区由哪些数据源、以什么状态组成"**。打开工程 = 按路径重新解析各数据源；工程文件本身不含任何节点、路径、关系、标签。

## 2. 扩展名与类型识别

| 后缀 | 内容 | 由谁打开 |
|------|------|----------|
| `.osm` / `.xml` / `.pbf` | OSM 原始数据 | 「打开 OSM 文件…」（作为图层叠加） |
| `.osmx` | 本程序的二进制中间格式（**含数据**） | 同上 |
| `.osmwp` | 本程序的工程文件（**只含配置**） | 「打开工程…」/ 双击 |

`.osmwp` = OSM Workbench Project。选它的理由：与 `.osmx` 一眼可辨（后者是数据），又不至于像 `.owp` / `.proj` 那样与别的软件撞名；六个字符，资源管理器里不会被截断成难以分辨的样式。

识别不只看后缀：读文件时还校验 JSON 里的 `format` 字段，防止把随便一个 `.json` 改名成 `.osmwp` 后当成工程读出一个空工作区。

## 3. 文件结构

文件图层可选 `qualityScoring` 字段保存四维评分配置，工程格式仍为 v2：

```json
"qualityScoring": {
    "version": 1,
    "profile": "roads",
    "requiredTagGroups": ["name|ref", "maxspeed"],
    "weights": [0.4, 0.25, 0.2, 0.15],
    "freshnessHalfLifeDays": 730,
    "recentDays": 365,
    "staleDays": 1095,
    "evidenceFile": "references/manifest.json"
}
```

`profile` 使用稳定标识 `general` / `roads` / `buildings` / `poi`；属性组全部必需，组内 `|` 为任选。权重为四个有限正数，读取时归一化。缺少整个对象时沿用通用默认方案；对象内缺少可选字段时使用对应方案的默认值。非法类型、未知版本/方案、不合法规则、权重或时间参数会使整个评分配置回退到通用默认值，并记录带图层序号的警告，不影响其余图层。写出非法参数时返回错误，保留已有工程文件。

只存配置，不存评分结果、检查缓存、评价时点、首次基线或 OSM 数据；打开工程后需要重新评分。修改参数会触发工程未保存提示。数据库图层不写此字段；旧版本程序忽略未知字段，重新保存会丢失评分配置。

`evidenceFile` 可省略或为空；非空时优先保存相对工程目录的清单路径，跨盘时保存绝对路径，读取恢复为绝对路径。清单内路径相对清单目录。工程不复制外部文件；执行评分时明确报告文件缺失，不静默移除配置。字段类型非法时按整块无效回退。

UTF-8（无 BOM）、缩进 2 空格的 JSON：

```json
{
    "application": "OSM Workbench",
    "applicationVersion": "0.1",
    "format": "osm-workbench-project",
    "formatVersion": 2,
    "savedAt": "2026-10-28T18:52:07",
    "workspace": {
        "activeLayer": "../data/hubei-260926.osm.pbf",
        "layers": [
            {
                "kind": "osm-file",
                "path": "../data/hubei-260926.osm.pbf",
                "absolutePath": "D:/osm/data/hubei-260926.osm.pbf",
                "visible": true,
                "elements": { "nodes": true, "ways": true, "relations": false }
            },
            {
                "kind": "osm-file",
                "path": "sample.osm",
                "absolutePath": "D:/osm/work/sample.osm",
                "visible": false,
                "elements": { "nodes": true, "ways": true, "relations": true }
            },
            {
                "kind": "database",
                "id": "db:postgresql|postgresql://localhost:5432/osm_test|public.roads|geom",
                "visible": true,
                "database": {
                    "provider": "postgresql",
                    "host": "localhost",
                    "port": 5432,
                    "database": "osm_test",
                    "user": "postgres",
                    "schema": "public",
                    "table": "roads",
                    "geometryColumn": "geom",
                    "keyColumn": "id",
                    "crs": "EPSG:4326"
                }
            }
        ]
    }
}
```

| 字段 | 必填 | 说明 |
|------|------|------|
| `format` | 是 | 固定 `osm-workbench-project`，用于识别文件类型 |
| `formatVersion` | 是 | 当前为 `2`；缺失或 `< 1` 视为损坏，更高版本只告警 |
| `application` / `applicationVersion` | 否 | 写出者信息，仅用于排查 |
| `savedAt` | 否 | ISO 8601 时间戳，不参与校验 |
| `workspace.layers[]` | 否 | 图层清单，**数组顺序 = 叠放顺序**（与左侧图层面板一致，前面的在上层） |
| `workspace.activeLayer` | 否 | 当前选中的图层，值等于某个 `layers[].path` |
| `layers[].kind` | 否 | 图层类型：`osm-file`（缺省）或 `database`；其他值跳过并告警 |
| `layers[].id` | 数据库图层必填 | 稳定标识，取 `app::DatabaseTable::layerId()`，打开时用它认领图层 |
| `layers[].database` | 数据库图层必填 | 连接参数与表定位，见下表 |
| `layers[].database.provider` | 是 | `postgresql` 或 `sqlite` |
| `layers[].database.host` / `port` / `database` / `user` | PostgreSQL 需要 | 连接信息；**不含密码** |
| `layers[].database.schema` / `table` | 是 | PostgreSQL 的 schema 与表名；SQLite 只有表名 |
| `layers[].database.geometryColumn` / `keyColumn` | 否 | 几何列与主键列，缺省由 Provider 自行探测 |
| `layers[].database.crs` | 是 | 导入时记录的坐标系（如 `EPSG:4326`），打开前据此判断能否直接显示 |
| `layers[].path` | 是 | 相对工程文件所在目录的路径（`/` 分隔）；跨盘符时退化为绝对路径 |
| `layers[].absolutePath` | 否 | 保存时的绝对路径，作为兜底 |
| `layers[].visible` | 否 | 图层总开关，缺省 `true` |
| `layers[].elements` | 否 | 节点 / 路径 / 关系的图层内显隐，缺省全 `true`；只影响显示，不影响解析、导出与质检 |
| `layers[].style` | 否 | 图层样式（符号系统），`app::LayerStyle::toJson()` 的原样副本；缺省表示内置默认样式，类型非法时整块忽略并告警 |

SQLite 图层的库文件路径复用 `layers[].path` / `absolutePath`（与 OSM 文件图层同一套相对路径规则），因此整个数据目录连工程一起搬走仍然可用。

**密码绝不落盘**：工程文件是明文 JSON，写进密码等于把数据库交出去。数据库图层只存连接参数，打开工程时弹「连接数据库」对话框补密码（见第 6 节），密码只存在于进程内存，并在本次运行内缓存以预填下一次输入。

**刻意不存的东西**：要素数据、统计结果、拓扑/属性检查报告、地图视野、已应用的编辑。前几项可以随时重算，视野与编辑属于"会话状态"，写进工程文件会让文件语义变浑。已应用的编辑请用「导出」保存——保存工程后会明确提示这一点。

图层样式（符号系统）算配置，会写进 `layers[].style`：它是用户在图层面板右键「属性…」里调出来的东西，不存就等于每次打开工程都要重调一遍。字段内容由 `app::LayerStyle::toJson()` 决定，core 层只做原样搬运与类型校验（非法则整块忽略并告警）；从未改过样式的图层不写这个字段。格式与配色说明见 [图层样式设计](layer-styling.md)。

## 4. 路径策略

保存时先算相对路径，算不出才用绝对路径：

1. `path = QDir(工程目录).relativeFilePath(源文件绝对路径)`，统一成 `/` 分隔；
2. 源文件在别的盘符上时，`relativeFilePath()` 直接返回绝对路径，此时 `path` 就是绝对路径；
3. 无论哪种情况都再写一份 `absolutePath`。

打开时的定位顺序：

1. 工程目录 + `path`（`path` 为相对时）；
2. `path` 本身（`path` 为绝对时）；
3. `absolutePath`。

于是有三种可用姿势：整个数据目录连工程一起搬（相对路径生效）、只把工程文件拷到别处（绝对路径兜底）、把工程和数据的相对位置固定后提交进 git（只有相对路径有意义，`absolutePath` 无害）。

找不到的源文件不会中断打开：跳过、汇总成一个缺项列表弹一次、逐条写进事件日志，并把工程标记为「未保存」——因为此时内存里的工作区已经比磁盘上的少了几项，下次保存会真的移除这些条目。

## 5. 打开 / 保存流程

```
打开工程（菜单 / 双击 / 拖放 / 命令行）
  ├─ 读文件、校验 format 与 formatVersion
  ├─ 逐个解析源文件路径（先算完再动工作区）
  ├─ 全部缺失 → 报错返回，当前工作区不动
  ├─ 工程有改动未保存 → 保存 / 不保存 / 取消
  ├─ 有未导出的编辑 → 确认放弃
  ├─ 含数据库图层 → 弹「连接数据库」，输入密码并真连一次验证
  │    └─ 取消 / 连不上 → 放弃打开，当前工作区不动
  ├─ 清空工作区 → 按顺序加文件图层 → 还原显隐/要素开关
  ├─ 数据库图层排成队列，逐张重连读取（异步，一次一张）
  │    ├─ 按保存时的 visible 落位，不改变画布视野
  │    └─ 失败的条目汇总弹一次，并写入事件日志
  ├─ 文件解析与数据库读取都结束 → 切回工程记录的选中图层
  └─ 标题显示工程名；缺项时标题带「工程未保存」
```

数据库恢复期间再次打开工程或新建工作区会被拒绝/取消：`BrowserDock` 的读取是异步的，主窗口用「请求号」认领结果，取消后晚到的结果直接丢弃，不会把上一个工程的图层塞进新工作区。

保存走 `QSaveFile`（写临时文件 + rename），中途失败不会把原工程文件写坏。

「工程未保存」只在**已经有一个工程文件**时才提示：临时拖几个文件看看数据、然后直接退出的用户不会被反复追问；一旦存过工程，配置就有了归属，改动才需要提示。

## 6. 双击打开（文件关联）

程序侧不需要特殊处理——`main.cpp` 的位置参数已经会接收文件路径，`.osmwp` 走 `MainWindow::openProject()`。

系统侧的关联由「工具 → 工程文件 → 注册 .osmwp 文件关联…」显式触发（不会在启动或首次保存时偷偷改注册表）：

```
HKEY_CURRENT_USER\Software\Classes
├── .osmwp
│   ├── (Default)          = OSMWorkbench.Project
│   ├── Content Type       = application/x-osm-workbench-project
│   └── OpenWithProgids\OSMWorkbench.Project = (空)
├── OSMWorkbench.Project
│   ├── (Default)          = OSM Workbench 工程文件
│   ├── DefaultIcon        = "<exe 路径>,0"
│   └── shell\open\command = "<exe 路径>" "%1"
└── Applications\osm_workbench.exe
    ├── shell\open\command = "<exe 路径>" "%1"
    └── SupportedTypes\.osmwp = (空)
```

- 只写 `HKEY_CURRENT_USER`：不需要管理员权限，卸载后删同一处即可，不影响别的用户；
- 写完会回读比对命令行是否指向**当前这个 exe**：程序被移动过就会被判为「未关联」，提示重新注册，而不是让双击指向一个不存在的路径；
- 最后调用 `SHChangeNotify(SHCNE_ASSOCCHANGED)` 让资源管理器立即刷新图标与双击行为；
- 再点一次同一菜单项可取消关联；若 `.osmwp` 已被别家程序占用，则拒绝改动。

未安装器/未注册关联时，也可以「打开方式 → 选择其他应用 → 浏览到 osm_workbench.exe」，或在程序内用「文件 → 打开工程…」。

## 7. 版本演进

| 版本 | 变化 |
|------|------|
| 1 | 首版：文件图层（路径 / 顺序 / 显隐 / 要素开关 / 选中项） |
| 2 | 新增 `kind: "database"` 数据库图层（连接参数 + 表定位，**不含密码**）与 `layers[].id` |

约定：

- **加字段不算新版本**：读取端忽略未知字段，旧程序读新文件最多丢新能力，不会报错；
- **删字段或改语义才升版本**：读端遇到更高版本只告警（"仅读取已识别的字段"）并继续尝试，遇到更低版本报错；
- v1 程序读 v2 工程时，会跳过数据库图层并告警「本版本不支持」——工作区里只剩文件图层，不会崩溃；
- 计划中的扩展：`kind: "wms"`、`view.bbox`（恢复视野）。读取端对未知 `kind` 的做法是**跳过该条并记录一条警告**。

## 8. 已知限制

- 数据库图层只存**连接参数与表名**，不存密码；打开时若用户取消输入，工程整体不打开（不做"先开一半"）。
- 数据库图层是**只读快照**：工程里不保存要素，每次打开都会重新读源表；表结构或数据变化会直接反映出来。
- PostgreSQL 口令验证会同步连一次库（`connect_timeout=5`），网络不通时对话框可能停顿数秒。
- 连接参数按保存时的值写死：换了主机/库名需要手动改工程文件或在 Browser 面板重新导入。
- 编辑内容不写入工程文件：工程只记路径，要素修改必须导出为 `.osmx` / `.json` 才持久化。
- 没有单实例机制：双击第二个工程会再起一个进程（与现有行为一致）。
- 打开工程后源文件被解析一遍（与手动添加等价）；已解析缓存按「路径 + 大小 + 修改时间」复用，未改动时不会重复读盘。
