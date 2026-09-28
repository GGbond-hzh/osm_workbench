# GUI 导出功能（JSON / OSMX）设计规范

- 日期：2026-09-28
- 状态：已评审通过
- 技术栈：Qt 6.10 / C++17 / QML（Qt Quick）/ CMake，Windows 桌面

## 1. 背景

GUI（QML，`src/app/`）当前支持选择文件 → 后台解析 → 统计展示，但缺少 CLI 已有的导出能力（`-o out.osmx` / `--json out.json`）。本任务为 GUI 增加导出功能：文件导入并解析后，可将数据导出为 .osmx 或 .json。

## 2. 已确认的决策

| 决策点 | 结论 |
|--------|------|
| 导出数据来源 | 点击导出时在后台线程**重新全量解析**源文件（summaryOnly=false），与 CLI 行为一致；GUI 显示解析继续使用 summaryOnly 轻量模式 |
| 交互方式 | 「文件」功能区单个"导出…"按钮 → 保存对话框（SaveFile），按所选过滤器/扩展名决定格式 |
| 大文件保护 | 源文件 > 100MB 时导出前弹确认框（提示 GB 级内存/耗时），确认后执行 |
| 架构方案 | 方案 A：新增 ExportWorker 后台线程 + AppController 扩展 exportTo |

## 3. C++ 侧设计

### 3.1 ExportWorker（新建 src/app/exportworker.h/.cpp）

与 ParseWorker 同模式（QObject + moveToThread + 原子取消标志）：

```cpp
class ExportWorker : public QObject {
    Q_OBJECT
public:
    void setSourceFile(const QString &path);
    void setOutputFile(const QString &path);
public slots:
    void run();
    void cancel();
signals:
    void progressChanged(int percent);
    void exportFinished(const QString &outputPath, double elapsedMs);
    void exportFailed(const QString &message);
private:
    QString m_sourcePath;
    QString m_outputPath;
    std::atomic_bool m_cancel{false};
};
```

run() 流程（后台线程执行）：
1. 打开源文件；`OsmParser::createForPath` 按扩展名选 XML/PBF 解析器；不支持 → exportFailed
2. **全量解析**（OsmData 的 summaryOnly=false），progress 回调 0→100，cancel 每轮检查
3. 按输出扩展名写文件：`.osmx` → `osm::io::OsmBinaryWriter`；`.json` → `osm::io::OsmJsonExporter`；用 QSaveFile 原子写（失败不留半截文件）
4. 完整数据在 run() 返回时随 shared_ptr 释放（GB 级内存归还系统）
5. 发 exportFinished(outputPath, elapsedMs)；失败/取消发 exportFailed（取消时错误文案为"导出已取消"）

### 3.2 AppController 扩展（src/app/appcontroller.h/.cpp）

- 新增 `Q_INVOKABLE void exportTo(const QUrl &saveUrl);`——格式由目标文件扩展名决定
- 新增属性 `Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY filePathChanged)`——QML 大文件确认需要源文件大小；在 setFilePath 时用 QFileInfo 计算
- 新增信号：`void exportFinished(const QString &path, double elapsedMs);`、`void exportFailed(const QString &message);`
- 线程管理：独立 `m_exportThread` / `m_exportWorker`，与解析线程共享 busy 互斥（busy 期间解析/导出按钮均禁用）；生命周期沿用现有 deleteLater + quit 模式（参考 appcontroller.cpp 中 ParseWorker 的处理，worker 必须在其所属线程销毁）

### 3.3 错误处理

| 场景 | 行为 |
|------|------|
| 源文件被删/损坏/格式不支持 | exportFailed → QML MessageDialog + 事件日志 error |
| 写入失败（磁盘满/路径非法） | exportFailed（QSaveFile 保证不留半截文件） |
| 用户取消 | "导出已取消"提示，进度归位 |
| 解析与导出并发 | busy 互斥，按钮禁用 |

## 4. QML 侧设计（src/app/qml/Main.qml）

1. 「文件」功能区新增 RibbonButton "导出…"，`enabled: !ctrl.busy && ctrl.filePath.length > 0 && window.statsValid`（只有解析成功过才可导出）
2. 新增 FileDialog（`fileMode: FileDialog.SaveFile`），nameFilters：`OSMX 中间格式 (*.osmx)` / `JSON 调试文件 (*.json)`；onAccepted 时按当前过滤器补默认扩展名，然后走大文件确认
3. 大文件确认：`ctrl.fileSizeBytes > 100MB` → MessageDialog 确认框（提示全量解析的内存/耗时风险），确认后才调用 `ctrl.exportTo(selectedFile)`
4. Connections 新增 `onExportFinished(path, elapsedMs)` / `onExportFailed(message)`：状态栏文案 + 事件日志（成功绿色"导出完成：xxx（耗时 8.2 s）"、失败红色）+ 失败弹 MessageDialog

## 5. 测试策略

- **新增 tests/tst_exportworker.cpp**（Qt Test，加入 CTest）：
  - sample.osm → .osmx：同步调用 run()，验证文件存在且 OsmBinaryReader 回读元素数正确
  - sample.osm → .json：JSON 可解析、计数正确
  - .osmx 源文件 → .osmx：等价性验证（回读计数一致）
  - 失败路径：源文件不存在 → exportFailed；目标路径非法（不存在的目录）→ exportFailed
  - 取消：cancel 置位 → exportFailed("导出已取消")
- **GUI 手工清单**：sample 双格式导出；>100MB 文件确认框；导出中取消；busy 互斥
- **回归**：ctest 全绿（现有 5 个测试 + tst_exportworker）

## 6. 文件清单

| 文件 | 动作 |
|------|------|
| `src/app/exportworker.h/.cpp` | 新建（~110 行） |
| `src/app/appcontroller.h/.cpp` | 修改（+exportTo/fileSizeBytes/信号，~50 行） |
| `src/app/CMakeLists.txt` | 修改（+exportworker 源文件） |
| `src/app/qml/Main.qml` | 修改（按钮/保存对话框/确认/反馈，~60 行） |
| `tests/tst_exportworker.cpp` | 新建（~150 行） |
| `tests/CMakeLists.txt` | 修改（+tst_exportworker） |

## 7. 范围边界（非目标）

- 不改动解析流程与 summaryOnly 显示逻辑
- 不做导出进度百分比之外的细节（如剩余时间估算）
- 不做其他格式（GeoJSON/Shapefile 等——属于后续"标准化导出"子系统）
- 不做 CLI 改动

## 8. 修订（2026-09-28：流式 JSON 写入器）

**问题（实测，湖北 PBF 901 万节点）**：原 OsmJsonExporter 全量构建 QJsonDocument DOM——峰值内存 8.4 GB、写入耗时约 5 分钟且无进度反馈，GUI 大文件 JSON 导出疑似 OOM。

**修订内容**：
1. `OsmJsonExporter::write` 重写为**流式写入**：边遍历三容器边写 JSON 文本（分块缓冲 256KB 刷盘），不再构建 JSON DOM；内存占用降至常量级。签名扩展为：
   `bool write(QIODevice &out, const OsmData &data, QString *error = nullptr, std::function<void(double)> progress = {}, std::atomic_bool *cancel = nullptr);`
   ——progress 覆盖写入阶段（0→1，按已写元素/总元素节流上报），cancel 每元素检查。输出 JSON 结构与原格式**完全一致**（tst_io 现有断言不变）。
2. `ExportWorker::run()`：JSON 分支把 progress/cancel 透传给写入器（进度条在写入阶段继续走动）；.osmx 写入 <2 秒，保持现状。
3. 字符串转义：按 JSON 规范处理 `"` `\` 与控制字符；数字用 `QByteArray::number(d,'g',15)` 保证双精度往返。

