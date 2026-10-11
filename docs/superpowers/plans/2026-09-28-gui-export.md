# GUI 导出功能（JSON / OSMX）实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为 QML GUI 增加导出功能：文件解析后点击"导出…"，经保存对话框选择 .osmx/.json 格式，后台线程全量解析并写出数据。

**Architecture:** 新增 `ExportWorker`（QObject + moveToThread，与 ParseWorker 同模式）在后台线程全量解析源文件并写文件（复用核心库 `OsmBinaryWriter`/`OsmJsonExporter`，QSaveFile 原子写）；`AppController` 扩展 `exportTo`/`fileSizeBytes`/导出信号；QML 在「文件」功能区加按钮 + SaveFile 对话框 + 大文件确认。

**Tech Stack:** Qt 6.10 / C++17 / QML / CMake / Qt Test / Windows。

**Spec:** `docs/superpowers/specs/2026-09-28-gui-export-design.md`

## Global Constraints

- Qt 6.10 / C++17 / CMake ≥ 3.19；Windows 桌面
- 命名空间 `osm` 属于核心库；app 侧类（ExportWorker/AppController）不带命名空间，与 ParseWorker 一致
- 界面文案中文；错误信息风格与现有代码一致（"无法打开文件: %1" 等）
- 构建命令（仓库根目录）：`/c/Users/hzh/AppData/Local/Temp/osm_build.bat`（或 `D:\qt_application\osm_build.bat`，二选一，内容相同：vcvars64 + Qt PATH + cmake --build build）
- 测试命令：`PATH="/d/qt/6.10.1/msvc2022_64/bin:$PATH" ctest --test-dir build --output-on-failure`
- Qt Test 在本环境无控制台输出：单测结果用 `-o <file>,txt` 落盘查看
- TDD：先写失败测试再实现；每任务结束 ctest 全绿 + git 提交；提交信息英文 conventional 前缀
- 导出格式由输出文件扩展名决定：`.osmx` → OsmBinaryWriter，`.json` → OsmJsonExporter
- 大文件阈值：源文件 > 100MB（104857600 字节）弹确认
- 源文件支持 .osm / .pbf（解析器工厂）+ .osmx（OsmBinaryReader 直接读取）

---

### Task 1: ExportWorker + 单元测试（TDD）

**Files:**
- Create: `src/app/exportworker.h`, `src/app/exportworker.cpp`, `tests/tst_exportworker.cpp`
- Modify: `tests/CMakeLists.txt`（追加 tst_exportworker 块，不改动现有 foreach 与 cli_stats_smoke）

**Interfaces:**
- Consumes: `osm::OsmParser::createForPath` / `parse`（含 progress/cancel 契约）、`osm::io::OsmBinaryReader::read`、`osm::io::OsmBinaryWriter::write`、`osm::io::OsmJsonExporter::write`、`osm::OsmData`（summaryOnly=false 全量）
- Produces（Task 2/3 依赖，勿改名）:
  - `ExportWorker::setSourceFile(const QString&)` / `setOutputFile(const QString&)`
  - `ExportWorker::run()`（同步执行完整导出；在测试中直接调用，在 GUI 中经 moveToThread 在线程内调用）
  - `ExportWorker::cancel()`（原子标志）
  - 信号：`progressChanged(int percent)`、`exportFinished(const QString &outputPath, double elapsedMs)`、`exportFailed(const QString &message)`
  - 取消时 exportFailed 消息为 `"导出已取消"`

- [ ] **Step 1: 写失败测试 tests/tst_exportworker.cpp**

```cpp
#include "exportworker.h"

#include "io/osmbinaryreader.h"
#include "model/osmdata.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using QL1S = QLatin1String;

// 样例文件路径由 CMake 定义（tests/CMakeLists.txt）
#ifndef SAMPLE_OSM_PATH
#error "SAMPLE_OSM_PATH must be defined by CMake"
#endif

namespace {

struct ExportResult {
    bool ok = false;
    QString message;
    QString outputPath;
    double elapsedMs = 0;
};

// 同步执行导出（run() 直接调用，信号同步发出）
ExportResult runExport(const QString &source, const QString &output)
{
    ExportWorker worker;
    QSignalSpy okSpy(&worker, &ExportWorker::exportFinished);
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(source);
    worker.setOutputFile(output);
    worker.run();
    ExportResult result;
    if (okSpy.count() == 1) {
        result.ok = true;
        result.outputPath = okSpy.at(0).at(0).toString();
        result.elapsedMs = okSpy.at(0).at(1).toDouble();
    } else if (failSpy.count() == 1) {
        result.message = failSpy.at(0).at(0).toString();
    }
    return result;
}

osm::OsmData readOsmxOrFail(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return osm::OsmData{};
    osm::OsmData data;
    QString error;
    osm::io::OsmBinaryReader reader;
    if (!reader.read(file, data, &error))
        qWarning() << "read failed:" << error;
    return data;
}

} // namespace

class TstExportWorker : public QObject
{
    Q_OBJECT
private slots:
    void exportOsmToOsmx();
    void exportOsmToJson();
    void exportOsmxToOsmx();
    void missingSourceFails();
    void invalidOutputDirFails();
    void cancelFailsWithCancelMessage();
};

void TstExportWorker::exportOsmToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.osmx"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    const osm::OsmData data = readOsmxOrFail(outPath);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.sourceFile, QStringLiteral(SAMPLE_OSM_PATH));
}

void TstExportWorker::exportOsmToJson()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString outPath = dir.filePath(QStringLiteral("out.json"));
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH), outPath);
    QVERIFY2(r.ok, qPrintable(r.message));

    QFile file(outPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 4);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
}

void TstExportWorker::exportOsmxToOsmx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 先把样例转成 .osmx，再以 .osmx 为源导出，验证等价性
    const QString first = dir.filePath(QStringLiteral("first.osmx"));
    const ExportResult r1 = runExport(QStringLiteral(SAMPLE_OSM_PATH), first);
    QVERIFY2(r1.ok, qPrintable(r1.message));

    const QString second = dir.filePath(QStringLiteral("second.osmx"));
    const ExportResult r2 = runExport(first, second);
    QVERIFY2(r2.ok, qPrintable(r2.message));

    const osm::OsmData data = readOsmxOrFail(second);
    QCOMPARE(data.nodes.size(), 4);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);
    QCOMPARE(data.ways.value(2001).nodeIds, (QVector<qint64>{1001, 1002, 1003, 1004}));
}

void TstExportWorker::missingSourceFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(dir.filePath(QStringLiteral("不存在.osm")),
                                     dir.filePath(QStringLiteral("out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("out.osmx"))));
}

void TstExportWorker::invalidOutputDirFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ExportResult r = runExport(QStringLiteral(SAMPLE_OSM_PATH),
                                     dir.filePath(QStringLiteral("不存在目录/out.osmx")));
    QVERIFY(!r.ok);
    QVERIFY(!r.message.isEmpty());
}

void TstExportWorker::cancelFailsWithCancelMessage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    ExportWorker worker;
    QSignalSpy failSpy(&worker, &ExportWorker::exportFailed);
    worker.setSourceFile(QStringLiteral(SAMPLE_OSM_PATH));
    worker.setOutputFile(dir.filePath(QStringLiteral("out.osmx")));
    worker.cancel();
    worker.run();
    QCOMPARE(failSpy.count(), 1);
    QCOMPARE(failSpy.at(0).at(0).toString(), QStringLiteral("导出已取消"));
}

QTEST_APPLESS_MAIN(TstExportWorker)
#include "tst_exportworker.moc"
```

- [ ] **Step 2: 更新 tests/CMakeLists.txt，跑测试确认失败**

在现有内容之后追加（现有 foreach 与 cli_stats_smoke 保持不变）：

```cmake
# tst_exportworker 直接编译 app 侧的 ExportWorker 实现
qt_add_executable(tst_exportworker
    tst_exportworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/exportworker.cpp
)
target_include_directories(tst_exportworker PRIVATE ${CMAKE_SOURCE_DIR}/src/app)
target_link_libraries(tst_exportworker PRIVATE osm_core Qt6::Test)
target_compile_definitions(tst_exportworker PRIVATE
    SAMPLE_OSM_PATH="${CMAKE_SOURCE_DIR}/data/sample/sample.osm")
add_test(NAME tst_exportworker COMMAND tst_exportworker)
```

Run: `cmake -S . -B build && /c/Users/hzh/AppData/Local/Temp/osm_build.bat`
Expected: 编译失败（exportworker.h 不存在）——红色。

- [ ] **Step 3: 实现 src/app/exportworker.h**

```cpp
#pragma once

#include <QObject>
#include <QString>

#include <atomic>

// 导出工作对象：在后台线程全量解析源文件，并导出为 .osmx 或 .json。
// 与 ParseWorker 的区别：不做 summaryOnly——导出需要完整要素数据。
// 生命周期：由 AppController 经 moveToThread 使用；测试中可直接同步调用 run()。
class ExportWorker : public QObject
{
    Q_OBJECT
public:
    explicit ExportWorker(QObject *parent = nullptr);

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

- [ ] **Step 4: 实现 src/app/exportworker.cpp**

```cpp
#include "exportworker.h"

#include "io/osmbinaryreader.h"
#include "io/osmbinarywriter.h"
#include "io/osmjsonexporter.h"
#include "model/osmdata.h"
#include "parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

using QL1S = QLatin1String;

ExportWorker::ExportWorker(QObject *parent)
    : QObject(parent)
{
}

void ExportWorker::setSourceFile(const QString &path)
{
    m_sourcePath = path;
}

void ExportWorker::setOutputFile(const QString &path)
{
    m_outputPath = path;
}

void ExportWorker::run()
{
    // 取消标志已在启动前置位：直接以统一文案失败
    if (m_cancel.load(std::memory_order_relaxed)) {
        emit exportFailed(tr("导出已取消"));
        return;
    }

    // 1. 读取源数据：.osmx 走二进制读取器，其余走解析器工厂（.osm/.pbf）
    auto data = std::make_shared<osm::OsmData>();
    QString error;

    QFile file(m_sourcePath);
    if (!file.open(QIODevice::ReadOnly)) {
        emit exportFailed(tr("无法打开源文件: %1").arg(file.errorString()));
        return;
    }

    const QString srcSuffix = QFileInfo(m_sourcePath).suffix().toLower();
    QElapsedTimer timer;
    timer.start();

    if (srcSuffix == QL1S("osmx")) {
        // .osmx 无需重新解析，直接读取（无逐块进度，读完后补报 100）
        osm::io::OsmBinaryReader reader;
        if (!reader.read(file, *data, &error)) {
            emit exportFailed(tr("读取中间格式失败: %1").arg(error));
            return;
        }
        emit progressChanged(100);
    } else {
        auto parser = osm::OsmParser::createForPath(m_sourcePath);
        if (!parser) {
            emit exportFailed(tr("不支持的源文件格式（支持 .osm、.pbf 与 .osmx）"));
            return;
        }
        // 全量解析（summaryOnly 默认 false），进度与取消语义同 OsmParser 契约
        const bool ok = parser->parse(file, *data, &error,
                                      [this](double p) { emit progressChanged(int(p * 100.0)); },
                                      &m_cancel);
        if (!ok) {
            // 解析器取消时错误为"解析已取消"，统一归一化为导出文案
            if (m_cancel.load(std::memory_order_relaxed)) {
                emit exportFailed(tr("导出已取消"));
                return;
            }
            emit exportFailed(error.isEmpty() ? tr("导出失败") : error);
            return;
        }
    }
    // parse/read 内部会先 clear()，因此来源信息在读取成功后设置
    data->sourceFile = m_sourcePath;

    // 2. 按输出扩展名选择写入器，QSaveFile 原子写（失败不留半截文件）
    QSaveFile outFile(m_outputPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        emit exportFailed(tr("无法写入输出文件: %1").arg(outFile.errorString()));
        return;
    }
    const QString outSuffix = QFileInfo(m_outputPath).suffix().toLower();
    bool written = false;
    if (outSuffix == QL1S("osmx")) {
        osm::io::OsmBinaryWriter writer;
        written = writer.write(outFile, *data, &error);
    } else if (outSuffix == QL1S("json")) {
        osm::io::OsmJsonExporter exporter;
        written = exporter.write(outFile, *data, &error);
    } else {
        emit exportFailed(tr("不支持的导出格式: .%1（支持 .osmx 与 .json）").arg(outSuffix));
        return; // outFile 析构自动取消写入
    }
    if (!written) {
        emit exportFailed(tr("写入失败: %1").arg(error));
        return;
    }
    outFile.commit();

    // 3. 完成。data 在 run() 返回时随 shared_ptr 释放（GB 级内存归还系统）
    emit exportFinished(m_outputPath, timer.elapsed());
}

void ExportWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
```

- [ ] **Step 5: 跑测试确认通过**

Run: `/c/Users/hzh/AppData/Local/Temp/osm_build.bat && PATH="/d/qt/6.10.1/msvc2022_64/bin:$PATH" ctest --test-dir build --output-on-failure`
Expected: 全部 PASS（现有 5 个 + tst_exportworker 6 项）。若失败，用 `build/tst_exportworker.exe -o /tmp/exp.txt,txt` 落盘看输出。

- [ ] **Step 6: Commit**

```bash
git add src/app/exportworker.h src/app/exportworker.cpp tests/tst_exportworker.cpp tests/CMakeLists.txt
git commit -m "feat: add ExportWorker for full-data osmx/json export"
```

---

### Task 2: AppController 扩展（exportTo / fileSizeBytes / 导出信号）

**Files:**
- Modify: `src/app/appcontroller.h`, `src/app/appcontroller.cpp`

**Interfaces:**
- Consumes: Task 1 的 ExportWorker 全部接口
- Produces（Task 3 依赖，勿改名）:
  - `Q_INVOKABLE void exportTo(const QUrl &saveUrl);`——格式由目标文件扩展名决定
  - `Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY filePathChanged)`
  - 信号 `exportFinished(const QString &path, double elapsedMs)` / `exportFailed(const QString &message)`
  - busy 互斥：busy 期间 parse() 与 exportTo() 均直接返回

- [ ] **Step 1: 修改 appcontroller.h**

在现有 Q_PROPERTY 块（第 23-28 行）中追加一行属性，在 Q_INVOKABLE 区（第 42-44 行）追加 exportTo，在信号区（第 46-53 行）追加两个信号，在 private 成员区追加导出线程成员：

```cpp
    Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY filePathChanged)
```

```cpp
    Q_INVOKABLE void exportTo(const QUrl &saveUrl);
```

```cpp
    // 导出成功（QML 状态栏/事件日志）；失败携带错误信息（QML 弹窗）
    void exportFinished(const QString &path, double elapsedMs);
    void exportFailed(const QString &message);
```

头文件还需：`qint64 fileSizeBytes() const { return m_fileSizeBytes; }`；前置声明 `class ExportWorker;`；private slots 追加 `void onExportFinished(const QString &path, double elapsedMs);`、`void onExportFailed(const QString &message);`、`void onExportProgress(int percent);`；private 追加 `void finishExportThread();` 与成员 `qint64 m_fileSizeBytes = 0; QThread *m_exportThread = nullptr; ExportWorker *m_exportWorker = nullptr;`。

- [ ] **Step 2: 修改 appcontroller.cpp**

`setFilePath` 里计算文件大小（在 `m_filePath = path;` 之后）：

```cpp
    m_fileSizeBytes = QFileInfo(path).size();
```

新增四个函数（放在 cancel() 之后）：

```cpp
void AppController::exportTo(const QUrl &saveUrl)
{
    if (m_busy)
        return;
    const QString outputPath = saveUrl.isLocalFile() ? saveUrl.toLocalFile() : saveUrl.toString();
    if (outputPath.isEmpty()) {
        emit exportFailed(tr("未选择导出文件"));
        return;
    }

    m_busy = true;
    emit busyChanged();
    m_progress = 0;
    emit progressChanged();

    m_exportWorker = new ExportWorker;
    m_exportWorker->setSourceFile(m_filePath);
    m_exportWorker->setOutputFile(outputPath);
    m_exportThread = new QThread(this);
    m_exportWorker->moveToThread(m_exportThread);
    connect(m_exportThread, &QThread::started, m_exportWorker, &ExportWorker::run);
    connect(m_exportWorker, &ExportWorker::progressChanged, this, &AppController::onExportProgress);
    connect(m_exportWorker, &ExportWorker::exportFinished, this, &AppController::onExportFinished);
    connect(m_exportWorker, &ExportWorker::exportFailed, this, &AppController::onExportFailed);
    // 生命周期与 parse() 中 ParseWorker 相同：worker 在其所属线程释放
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportWorker, &QObject::deleteLater);
    connect(m_exportWorker, &ExportWorker::exportFinished, m_exportThread, &QThread::quit);
    connect(m_exportWorker, &ExportWorker::exportFailed, m_exportThread, &QThread::quit);
    m_exportThread->start();
}

void AppController::onExportProgress(int percent)
{
    m_progress = percent;
    emit progressChanged();
}

void AppController::onExportFinished(const QString &path, double elapsedMs)
{
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    m_progress = 100;
    emit progressChanged();
    emit exportFinished(path, elapsedMs);
}

void AppController::onExportFailed(const QString &message)
{
    finishExportThread();
    m_busy = false;
    emit busyChanged();
    emit exportFailed(message);
}

void AppController::finishExportThread()
{
    if (m_exportThread && m_exportThread->isRunning()) {
        m_exportThread->quit();
        m_exportThread->wait();
    }
    // worker 已通过 finished/failed -> deleteLater() 在工作线程中释放
    m_exportWorker = nullptr;
    if (m_exportThread) {
        m_exportThread->deleteLater();
        m_exportThread = nullptr;
    }
}
```

析构函数 `~AppController()` 中在 `finishThread();` 后追加 `finishExportThread();`。cpp 顶部追加 `#include "exportworker.h"`。

- [ ] **Step 3: 构建 + 全量测试（回归）**

Run: `cmake -S . -B build && /c/Users/hzh/AppData/Local/Temp/osm_build.bat && PATH="/d/qt/6.10.1/msvc2022_64/bin:$PATH" ctest --test-dir build --output-on-failure`
Expected: 编译零错误，全部测试 PASS（含 tst_exportworker）。

- [ ] **Step 4: Commit**

```bash
git add src/app/appcontroller.h src/app/appcontroller.cpp
git commit -m "feat: add exportTo and fileSizeBytes to AppController"
```

---

### Task 3: QML 界面（导出按钮 + 保存对话框 + 大文件确认 + 反馈）

**Files:**
- Modify: `src/app/qml/Main.qml`
- Modify: `src/app/CMakeLists.txt`（qt_add_executable 源文件列表加入 exportworker.cpp/exportworker.h——Task 1 建了文件但未登记到 GUI 目标）

**Interfaces:**
- Consumes: Task 2 的 `ctrl.exportTo`、`ctrl.fileSizeBytes`、`exportFinished/exportFailed` 信号、既有 `ctrl.busy`、`window.statsValid`
- Produces: 完整 GUI 导出流程

- [ ] **Step 1: src/app/CMakeLists.txt 登记 ExportWorker**

qt_add_executable 源文件列表（第 1-8 行）变为：

```cmake
qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    appcontroller.cpp
    appcontroller.h
    exportworker.cpp
    exportworker.h
    tagcountmodel.cpp
    tagcountmodel.h
    parseworker.cpp
    parseworker.h
)
```

- [ ] **Step 2: 新增导出状态标志**

在 `ApplicationWindow` 属性区（`property bool statsValid: false` 之后）追加：

```qml
    property bool exporting: false
```

- [ ] **Step 3: 「文件」功能区加"导出…"按钮**

在「取消解析」RibbonButton 之后、「清空本页状态」之前（Main.qml 第 330-337 行区域）插入：

```qml
                        RibbonButton {
                            text: qsTr("导出…")
                            enabled: !ctrl.busy && ctrl.filePath.length > 0 && window.statsValid
                            onClicked: {
                                // 大文件需全量解析，先确认再选保存路径
                                if (ctrl.fileSizeBytes > 100 * 1024 * 1024) {
                                    exportConfirmDialog.text = qsTr("源文件约 %1 MB，导出将重新全量解析数据，可能需要 GB 级内存与较长时间。确认导出？").arg(Math.round(ctrl.fileSizeBytes / 1048576))
                                    exportConfirmDialog.open()
                                } else {
                                    exportDialog.open()
                                }
                            }
                        }
```

- [ ] **Step 4: 新增导出保存对话框与大文件确认对话框**

在现有 `fileDialog` 定义（第 104-120 行）之后插入：

```qml
    FileDialog {
        id: exportDialog
        title: qsTr("导出数据")
        fileMode: FileDialog.SaveFile
        nameFilters: [
            qsTr("OSMX 中间格式 (*.osmx)"),
            qsTr("JSON 调试文件 (*.json)")
        ]
        onAccepted: {
            let path = selectedFile.toString()
            const lower = path.toLowerCase()
            // 按所选过滤器补默认扩展名（扩展名决定导出格式）。
            // Qt 6.10 中 selectedNameFilter 是 nameFilter 对象，用其 extensions 列表判断
            if (selectedNameFilter.extensions.indexOf("json") >= 0 && !lower.endsWith(".json"))
                path += ".json"
            else if (selectedNameFilter.extensions.indexOf("osmx") >= 0 && !lower.endsWith(".osmx"))
                path += ".osmx"
            window.exporting = true
            window.addEvent(qsTr("开始导出：%1").arg(window.sourceName(path)), "warning")
            window.statusText = qsTr("正在导出…")
            ctrl.exportTo(path)
        }
    }

    MessageDialog {
        id: exportConfirmDialog
        title: qsTr("导出确认")
        buttons: MessageDialog.Ok | MessageDialog.Cancel
        onAccepted: exportDialog.open()
    }
```

- [ ] **Step 5: Connections 追加导出反馈**

在 `Connections` 的 `onParseFailed` 函数（第 970-978 行）之后追加：

```qml
        function onExportFinished(path, elapsedMs) {
            window.exporting = false
            statusBusy = false
            statusError = false
            statusText = qsTr("导出完成")
            addEvent(qsTr("导出完成：%1（耗时 %2 s）").arg(window.sourceName(path)).arg((elapsedMs / 1000).toFixed(1)), "success")
        }

        function onExportFailed(message) {
            window.exporting = false
            statusBusy = false
            statusError = true
            statusText = qsTr("导出失败")
            addEvent(message, "error")
            messageDialog.text = message
            messageDialog.open()
        }
```

同时修改 `onBusyChanged`（第 953-959 行），让解析与导出的状态文案区分开：

```qml
        function onBusyChanged() {
            statusBusy = ctrl.busy
            if (ctrl.busy) {
                statusError = false
                statusText = window.exporting ? qsTr("正在导出…") : qsTr("正在解析…")
            }
        }
```

- [ ] **Step 6: 构建 + 全量测试（回归）**

Run: `cmake -S . -B build && /c/Users/hzh/AppData/Local/Temp/osm_build.bat && PATH="/d/qt/6.10.1/msvc2022_64/bin:$PATH" ctest --test-dir build --output-on-failure`
Expected: 编译零错误（QML 随资源编译进 exe，qmlcachegen 会校验语法），全部测试 PASS。

- [ ] **Step 7: GUI 手工验证清单**

1. 启动 `build/osm_workbench.exe`（PATH 含 Qt bin）
2. 选择 `data/sample/sample.osm` → 解析 → 概览正常
3. 点「导出…」→ 选 OSMX 过滤器 → 保存到桌面 → 事件日志出现绿色"导出完成"，状态栏"导出完成"
4. 用 `build/osm_cli.exe <导出的文件> --stats` 验证：节点 4/路径 1/关系 1
5. 再导出 JSON 格式 → 用文本编辑器打开验证结构
6. 选择 `C:\Users\hzh\Downloads\hubei-260920.pbf`（55MB+… 注意：此文件 55.7MB，未超 100MB 阈值不会弹确认；如需验证确认框，可用更大的文件或临时把阈值调小验证后还原——本步骤仅检查导出流程）→ 解析 → 导出 OSMX → 等待完成（全量解析 901 万节点，观察进度条、内存占用）
7. 导出过程中点「取消」→ 状态栏"导出失败"或提示取消
8. 解析/导出互斥：busy 期间"导出…"与"开始解析"均置灰

- [ ] **Step 8: Commit**

```bash
git add src/app/qml/Main.qml src/app/CMakeLists.txt
git commit -m "feat: add export ribbon button, save dialog and large-file confirm to QML GUI"
```

---

### Task 4: README 更新与收尾验证

**Files:**
- Modify: `README.md`（GUI 段落加导出说明）

**Interfaces:**
- Consumes: Task 1-3 全部
- Produces: 文档与最终验证

- [ ] **Step 1: README GUI 段落补充导出说明**

README 第 69-71 行 GUI 段落改为：

```markdown
## GUI

启动 `osm_workbench.exe`：浏览选择 .osm/.pbf 文件 → 解析（后台线程，可取消）→ 概览统计 + 标签分布表。解析完成后可在「文件」功能区点击"导出…"，经保存对话框选择格式（OSMX 中间格式 / JSON 调试文件），导出在后台线程重新全量解析数据并写出（大文件会先弹确认提示）。界面由 QML 实现（`src/app/qml/`），C++ 侧通过 `AppController` 暴露状态与操作。
```

- [ ] **Step 2: 最终全量验证**

Run: `cmake -S . -B build && /c/Users/hzh/AppData/Local/Temp/osm_build.bat && PATH="/d/qt/6.10.1/msvc2022_64/bin:$PATH" ctest --test-dir build --output-on-failure`
Expected: 全部测试 PASS（tst_model/tst_xmlparser/tst_io/tst_stats/tst_exportworker/cli_stats_smoke）；`git status` 无意外文件。

- [ ] **Step 3: Commit**

```bash
git add README.md
git commit -m "docs: document GUI export feature in readme"
```

---

## 修订执行记录（2026-09-28，根因修复）

GUI 实测发现：大文件 JSON 导出耗时约 5 分钟、峰值内存 8.4GB、无写入进度，疑似 OOM（详见规范第 8 节修订）。追加执行任务：

### Task 5（已执行）: 流式 JSON 写入器（核心库根因修复）

- tst_io 新增 `jsonReportsProgressToCompletion` / `jsonCancelStopsWriting`（先红后绿）
- `OsmJsonExporter::write` 重写为流式：JsonStream 分块缓冲 256KB 直写，不构建 JSON DOM；签名扩展 progress/cancel 参数（默认值，CLI 调用不变）；输出改紧凑格式
- 修复过程中发现并修复：writeTags 在 key("tags") 后错误输出逗号（tst_io jsonContainsAllElements 拦截）
- ExportWorker JSON 分支透传 progress/cancel，取消统一归一化为"导出已取消"
- tst_exportworker 新增 `jsonExportReportsWriteProgress`
- 实测（Debug 构建，湖北 901 万节点）：写入 4.9min→2min，峰值内存 8438MB→1387MB（≈解析本身开销），产物 1.93GB→767MB；"id" 字段计数与结尾闭合校验通过
- 提交：`2afe797 fix: stream JSON export to avoid DOM memory blowup and add write progress`

## 完成标准（Definition of Done）

- `ctest` 全绿：现有 5 个测试 + tst_exportworker（7 项）
- GUI 完成 选择→解析→导出（.osmx/.json 双格式）全流程，busy 互斥生效
- 导出产物可被 `osm_cli` 回读验证（.osmx）
- 大文件（>100MB）导出前弹确认；导出可取消
- JSON 导出内存常量级（流式），写入阶段有进度反馈
- 每任务独立提交
- 备注：GUI 发布包（`Desktop\publish\osm_workbench.exe`）如需要更新，需 Release 构建后 windeployqt 重新部署——本计划不包含发布步骤，完成后另行处理
