# 工程文件格式（.osmwp）设计

- 日期：2026-10-28
- 状态：v1 已实现（打开 / 保存 / 另存为 / 双击关联）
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

UTF-8（无 BOM）、缩进 2 空格的 JSON：

```json
{
    "application": "OSM Workbench",
    "applicationVersion": "0.1",
    "format": "osm-workbench-project",
    "formatVersion": 1,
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
            }
        ]
    }
}
```

| 字段 | 必填 | 说明 |
|------|------|------|
| `format` | 是 | 固定 `osm-workbench-project`，用于识别文件类型 |
| `formatVersion` | 是 | 当前为 `1`；缺失或 `< 1` 视为损坏 |
| `application` / `applicationVersion` | 否 | 写出者信息，仅用于排查 |
| `savedAt` | 否 | ISO 8601 时间戳，不参与校验 |
| `workspace.layers[]` | 否 | 图层清单，**数组顺序 = 叠放顺序**（与左侧图层面板一致，前面的在上层） |
| `workspace.activeLayer` | 否 | 当前选中的图层，值等于某个 `layers[].path` |
| `layers[].kind` | 否 | 图层类型判别位，缺省按 `osm-file` 处理 |
| `layers[].path` | 是 | 相对工程文件所在目录的路径（`/` 分隔）；跨盘符时退化为绝对路径 |
| `layers[].absolutePath` | 否 | 保存时的绝对路径，作为兜底 |
| `layers[].visible` | 否 | 图层总开关，缺省 `true` |
| `layers[].elements` | 否 | 节点 / 路径 / 关系的图层内显隐，缺省全 `true`；只影响显示，不影响解析、导出与质检 |

**刻意不存的东西**：要素数据、统计结果、拓扑/属性检查报告、地图视野、已应用的编辑。前几项可以随时重算，视野与编辑属于"会话状态"，写进工程文件会让文件语义变浑。已应用的编辑请用「导出」保存——保存工程后会明确提示这一点。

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
  ├─ 清空工作区 → 按顺序加图层 → 还原显隐/要素开关
  ├─ 批量解析结束 → 切回工程记录的选中图层
  └─ 标题显示工程名；缺项时标题带「工程未保存」
```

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

约定：

- **加字段不算新版本**：读取端忽略未知字段，旧程序读新文件最多丢新能力，不会报错；
- **删字段或改语义才升版本**：读端遇到更高版本只告警（"仅读取已识别的字段"）并继续尝试，遇到更低版本报错；
- 计划中的扩展：`kind: "database"`（数据库图层，连接串不含密码，打开时可能需要重新输入凭据）、`kind: "wms"`、`view.bbox`（恢复视野）。读取端目前对未知 `kind` 的做法是**跳过该条并记录一条警告**，不会把数据库 URI 当 OSM 文件去解析。

## 8. 已知限制

- 数据库图层（SQLite / PostgreSQL 表）**不写入**工程文件：连接信息含密码，按项目约定不落盘；保存时会在事件日志里说明"另有 N 个数据库图层未写入"。
- 编辑内容不写入工程文件：工程只记路径，要素修改必须导出为 `.osmx` / `.json` 才持久化。
- 没有单实例机制：双击第二个工程会再起一个进程（与现有行为一致）。
- 打开工程后源文件被解析一遍（与手动添加等价）；已解析缓存按「路径 + 大小 + 修改时间」复用，未改动时不会重复读盘。
