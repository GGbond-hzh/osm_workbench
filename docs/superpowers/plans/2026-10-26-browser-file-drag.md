# Browser 文件浏览与拖放加载 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 Browser 目录显示 `.osm/.pbf/.osmx` 文件，并支持把 OSM 文件拖到地图或「图层」面板，经一次确认后异步解析、显示。

**Architecture:** 只在 Browser/UI 层增加文件枚举与自定义 MIME 拖放通道；地图画布和图层面板只转发路径，主窗口统一确认并复用现有 `AppController::addFiles()` 异步加载。渲染层、数据 Provider、图层模型不改。

**Tech Stack:** C++17、Qt 6.10.1 (MSVC2022_64)、QtWidgets、QtTest、CMake/Ninja。

## Global Constraints

- 全程只在分支 `feature/browser-file-drag` 上提交；禁止改动 `main`。
- 可加载格式仅 `.osm`、`.pbf`（含 `.osm.pbf`）、`.osmx`；`.xml` 不可加载。
- 只有 OSM 文件节点可拖拽；文件夹、SQLite、PostgreSQL、占位/错误节点不产生拖拽。
- 拖拽载荷 MIME 固定为 `application/x-osm-workbench-browser-file`，内容为 UTF-8 规范化绝对路径（正斜杠）。
- 地图与图层面板每次收到 Browser 拖放都走同一个确认框；两个目标行为一致。
- Browser 拖放的大文件阈值固定为 `200LL * 1024 * 1024`，严格大于才提示；现有 `kLargeFileConfirmBytes = 10 * 1024 * 1024` 保持不变，继续用于菜单、命令行和资源管理器拖入。
- 浏览器拖放确认后调用加载时不得再次弹 10 MB 确认框。
- OSM 文件节点没有子项，不显示点/线/面类别；不支持双击或右键加载。
- 不修改 `src/core`、数据 Provider、`MapScene`、`MapSceneLayer`、渲染器与拾取逻辑。
- 不修改 `scripts/*.bat`（保持 GBK + CRLF）。
- 不新增第三方依赖；测试必须能在 `-platform offscreen` 下运行。
- 测试只用临时目录，不在仓库写入机器相关绝对路径。
- UI 文案严格使用本计划给出的中文文本（含「」与全角标点）。
- 构建命令：`cmd //c scripts\\build.bat debug`；测试命令：`ctest --preset ninja-debug -R "<regex>" --output-on-failure`，均在仓库根目录执行。

---

### Task 1: 共享文件类型判定

**Files:**
- Create: `src/app/browser/browserfiletypes.h`
- Create: `src/app/browser/browserfiletypes.cpp`
- Modify: `src/app/CMakeLists.txt:45-49`
- Modify: `tests/CMakeLists.txt:105-113`
- Test: `tests/tst_browser.cpp`

**Interfaces:**
- Consumes: 无。
- Produces:
  - `bool app::isOsmMapFile(const QString &path)`
  - `bool app::isSqliteDatabaseFile(const QString &path)`
  - 两者均按 `QFileInfo::suffix().toLower()` 判定，大小写不敏感。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_browser.cpp` 顶部加入：

```cpp
#include "browser/browserfiletypes.h"
```

在 `private slots:` 里、`dialogValidationAndAutoName();` 之前加入：

```cpp
    void fileTypeDetection();
```

在 `init()` 之后加入测试函数：

```cpp
void TestBrowser::fileTypeDetection()
{
    QVERIFY(isOsmMapFile(QStringLiteral("map.osm")));
    QVERIFY(isOsmMapFile(QStringLiteral("MAP.OSM")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.pbf")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.osm.pbf")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.osmx")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.xml")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.txt")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.json")));
    QVERIFY(!isOsmMapFile(QStringLiteral("README")));
    QVERIFY(!isOsmMapFile(QString()));

    QVERIFY(isSqliteDatabaseFile(QStringLiteral("map.sqlite")));
    QVERIFY(isSqliteDatabaseFile(QStringLiteral("map.sqlite3")));
    QVERIFY(isSqliteDatabaseFile(QStringLiteral("MAP.DB")));
    QVERIFY(!isSqliteDatabaseFile(QStringLiteral("map.osm")));
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
```

预期：编译失败，错误包含 `browser/browserfiletypes.h: No such file or directory`（或 MSVC 的 `Cannot open include file`）。

- [ ] **Step 3: 实现文件类型判定并接入 CMake**

创建 `src/app/browser/browserfiletypes.h`：

```cpp
#pragma once

#include <QString>

namespace app {

// 可被 OSM 解析器加载的源文件扩展名（大小写不敏感）。
// .xml 不在此列：OsmParser::createForPath() 没有对应实现。
bool isOsmMapFile(const QString &path);

// Browser 视为 SQLite 数据库的扩展名（大小写不敏感）。
bool isSqliteDatabaseFile(const QString &path);

} // namespace app
```

创建 `src/app/browser/browserfiletypes.cpp`：

```cpp
#include "browser/browserfiletypes.h"

#include <QFileInfo>

namespace app {

namespace {

QString lowerSuffix(const QString &path)
{
    return QFileInfo(path).suffix().toLower();
}

} // namespace

bool isOsmMapFile(const QString &path)
{
    const QString suffix = lowerSuffix(path);
    return suffix == QLatin1String("osm")
        || suffix == QLatin1String("pbf")
        || suffix == QLatin1String("osmx");
}

bool isSqliteDatabaseFile(const QString &path)
{
    const QString suffix = lowerSuffix(path);
    return suffix == QLatin1String("sqlite")
        || suffix == QLatin1String("sqlite3")
        || suffix == QLatin1String("db");
}

} // namespace app
```

在 `src/app/CMakeLists.txt` 的 Browser 段落加入：

```cmake
    # ---- Browser ----
    browser/browserfiletypes.cpp
    browser/browserfiletypes.h
    browser/browsersettings.cpp
    browser/browsersettings.h
    browser/browserworker.cpp
    browser/browserworker.h
```

在 `tests/CMakeLists.txt` 的 `tst_browser` 目标里加入：

```cmake
qt_add_executable(tst_browser
    tst_browser.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserfiletypes.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browsersettings.cpp
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserworker.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/docks/browserdock.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/dialogs/postgresconnectiondialog.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/icons.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/theme.cpp
    ${CMAKE_SOURCE_DIR}/src/app/ui/thememanager.cpp)
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_browser$" --output-on-failure
```

预期：构建成功，`tst_browser` 全部通过（包含新增 `fileTypeDetection`）。

- [ ] **Step 5: 提交**

```bash
git add src/app/browser/browserfiletypes.h src/app/browser/browserfiletypes.cpp \
        src/app/CMakeLists.txt tests/CMakeLists.txt tests/tst_browser.cpp
git commit -m "feat(browser): 增加 OSM 与 SQLite 文件类型判定"
```

---

### Task 2: Browser 拖放 MIME 编解码

**Files:**
- Create: `src/app/browser/browserdrag.h`
- Create: `src/app/browser/browserdrag.cpp`
- Modify: `src/app/CMakeLists.txt`（Browser 段落）
- Modify: `tests/CMakeLists.txt`（`tst_browser` 目标）
- Test: `tests/tst_browser.cpp`

**Interfaces:**
- Consumes: 无。
- Produces:
  - `inline constexpr char app::kBrowserFileMimeType[] = "application/x-osm-workbench-browser-file";`
  - `QMimeData *app::createBrowserFileMimeData(const QString &path);` 调用方拥有返回值；空路径返回 `nullptr`。
  - `QString app::browserFileFromMimeData(const QMimeData *mime);` 无该格式、空载荷或非法 UTF-8 时返回空字符串。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_browser.cpp` 顶部加入：

```cpp
#include "browser/browserdrag.h"

#include <QByteArray>
#include <QMimeData>
#include <memory>
```

在 `private slots:` 里、`fileTypeDetection();` 之后加入：

```cpp
    void browserFileMimeRoundTrip();
```

在 `fileTypeDetection()` 之后加入测试函数：

```cpp
void TestBrowser::browserFileMimeRoundTrip()
{
    const QString path = QDir(mTempDir.path()).filePath(
        QStringLiteral("中文 目录/道路 网.osm"));
    const QString expected = QDir::cleanPath(
        QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());

    std::unique_ptr<QMimeData> mime(createBrowserFileMimeData(path));
    QVERIFY(mime);
    QVERIFY(mime->hasFormat(QLatin1String(kBrowserFileMimeType)));
    QCOMPARE(browserFileFromMimeData(mime.get()), expected);
    QCOMPARE(mime->data(QLatin1String(kBrowserFileMimeType)),
             expected.toUtf8());

    std::unique_ptr<QMimeData> empty(createBrowserFileMimeData(QStringLiteral("  ")));
    QVERIFY(!empty);

    QMimeData other;
    QVERIFY(browserFileFromMimeData(&other).isEmpty());
    QVERIFY(browserFileFromMimeData(nullptr).isEmpty());

    QMimeData garbage;
    garbage.setData(QLatin1String(kBrowserFileMimeType),
                    QByteArray::fromHex("fffe"));
    QVERIFY(browserFileFromMimeData(&garbage).isEmpty());
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
```

预期：编译失败，错误包含 `browser/browserdrag.h: No such file or directory`。

- [ ] **Step 3: 实现 MIME 编解码并接入 CMake**

创建 `src/app/browser/browserdrag.h`：

```cpp
#pragma once

#include <QString>

QT_BEGIN_NAMESPACE
class QMimeData;
QT_END_NAMESPACE

namespace app {

inline constexpr char kBrowserFileMimeType[] =
    "application/x-osm-workbench-browser-file";

// 规范化路径（绝对、cleanPath、正斜杠），UTF-8 编码；空路径返回 nullptr。
QMimeData *createBrowserFileMimeData(const QString &path);

// 没有该格式、载荷为空或不是合法 UTF-8 时返回空字符串。
QString browserFileFromMimeData(const QMimeData *mime);

} // namespace app
```

创建 `src/app/browser/browserdrag.cpp`：

```cpp
#include "browser/browserdrag.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>

namespace app {

namespace {

QString normalizedPath(const QString &path)
{
    return QDir::cleanPath(
        QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());
}

} // namespace

QMimeData *createBrowserFileMimeData(const QString &path)
{
    if (path.trimmed().isEmpty())
        return nullptr;

    auto *mime = new QMimeData;
    mime->setData(QString::fromLatin1(kBrowserFileMimeType),
                  normalizedPath(path).toUtf8());
    return mime;
}

QString browserFileFromMimeData(const QMimeData *mime)
{
    if (!mime)
        return {};

    const QString format = QString::fromLatin1(kBrowserFileMimeType);
    if (!mime->hasFormat(format))
        return {};

    const QByteArray raw = mime->data(format);
    if (raw.isEmpty())
        return {};

    const QString path = QString::fromUtf8(raw);
    // QString::fromUtf8() 会把非法字节替换成 U+FFFD；重新编码后与原载荷
    // 不一致即可判定载荷损坏，避免把替换字符当成路径继续传下去。
    if (path.trimmed().isEmpty() || path.toUtf8() != raw)
        return {};
    return path;
}

} // namespace app
```

在 `src/app/CMakeLists.txt` 的 Browser 段落加入（与 Task 1 的条目并列）：

```cmake
    browser/browserdrag.cpp
    browser/browserdrag.h
```

在 `tests/CMakeLists.txt` 的 `tst_browser` 目标里加入：

```cmake
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_browser$" --output-on-failure
```

预期：构建成功，`tst_browser` 全部通过（包含新增 `browserFileMimeRoundTrip`）。

- [ ] **Step 5: 提交**

```bash
git add src/app/browser/browserdrag.h src/app/browser/browserdrag.cpp \
        src/app/CMakeLists.txt tests/CMakeLists.txt tests/tst_browser.cpp
git commit -m "feat(browser): 增加文件拖放 MIME 载荷"
```

---

### Task 3: Browser 列出 OSM 文件并作为拖拽源

**Files:**
- Modify: `src/app/ui/docks/browserdock.h`
- Modify: `src/app/ui/docks/browserdock.cpp`
- Modify: `src/app/ui/icons.cpp:222-232`
- Test: `tests/tst_browser.cpp`

**Interfaces:**
- Consumes: `app::isOsmMapFile()`、`app::isSqliteDatabaseFile()`、`app::createBrowserFileMimeData()`。
- Produces:
  - `BrowserDock::NodeKind::OsmFile`
  - `BrowserTree`（`QTreeWidget` 子类，`BrowserDock` 的 friend）覆写 `mimeData()`，只为单个 `OsmFile` 节点返回 MIME。
  - 图标 key `browser-osm`。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_browser.cpp` 的匿名命名空间里，`findTopLevelItem()` 之后加入：

```cpp
QTreeWidgetItem *findChildItem(QTreeWidgetItem *parent, const QString &text)
{
    for (int i = 0; i < parent->childCount(); ++i) {
        if (parent->child(i)->text(0) == text)
            return parent->child(i);
    }
    return nullptr;
}

QString driveRootFor(const QString &path)
{
#ifdef Q_OS_WIN
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    return absolute.left(3); // "C:/"
#else
    Q_UNUSED(path);
    return QStringLiteral("/");
#endif
}

QTreeWidgetItem *expandToFolder(QTreeWidget *tree, const QString &path)
{
    const QString root = driveRootFor(path);
    const QString nativeRoot = QDir::toNativeSeparators(root);
    QTreeWidgetItem *item = nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        const QString label = tree->topLevelItem(i)->text(0);
        if (label.left(nativeRoot.size())
                .compare(nativeRoot, Qt::CaseInsensitive) == 0) {
            item = tree->topLevelItem(i);
            break;
        }
    }
    if (!item)
        return nullptr;

    tree->expandItem(item);
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QStringList parts = absolute.mid(root.size()).split(
        QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        QTreeWidgetItem *next = nullptr;
        for (int i = 0; i < item->childCount(); ++i) {
            if (item->child(i)->text(0)
                    .compare(part, Qt::CaseInsensitive) == 0) {
                next = item->child(i);
                break;
            }
        }
        if (!next)
            return nullptr;
        item = next;
        tree->expandItem(item);
    }
    return item;
}
```

在 `private slots:` 里、`browserFileMimeRoundTrip();` 之后加入：

```cpp
    void folderListsLoadableFiles();
    void osmFileHasNoChildren();
```

在 `browserFileMimeRoundTrip()` 之后加入两个测试函数：

```cpp
void TestBrowser::folderListsLoadableFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("sub")));
    for (const QString &name : {QStringLiteral("a.osm"), QStringLiteral("b.pbf"),
                                QStringLiteral("c.osmx"), QStringLiteral("d.sqlite"),
                                QStringLiteral("e.txt")}) {
        QFile file(dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *folder = expandToFolder(tree, dir.path());
    QVERIFY(folder);

    QStringList texts;
    for (int i = 0; i < folder->childCount(); ++i)
        texts.append(folder->child(i)->text(0));
    QCOMPARE(texts, QStringList({QStringLiteral("sub"), QStringLiteral("a.osm"),
                                 QStringLiteral("b.pbf"), QStringLiteral("c.osmx"),
                                 QStringLiteral("d.sqlite")}));
}

void TestBrowser::osmFileHasNoChildren()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("roads.osm"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("<osm version=\"0.6\"/>");
    file.close();

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *folder = expandToFolder(tree, dir.path());
    QVERIFY(folder);
    QTreeWidgetItem *osm = findChildItem(folder, QStringLiteral("roads.osm"));
    QVERIFY(osm);
    QCOMPARE(osm->childCount(), 0);
    QCOMPARE(osm->toolTip(0),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    tree->expandItem(osm);
    QCOMPARE(osm->childCount(), 0);
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_browser$" --output-on-failure
```

预期：构建成功；`folderListsLoadableFiles` 失败，实际子项只有 `sub` 与 `d.sqlite`（缺少 `.osm/.pbf/.osmx`）；`osmFileHasNoChildren` 因找不到 `roads.osm` 失败。

- [ ] **Step 3: 实现 Browser 文件枚举、节点与拖拽源**

修改 `src/app/ui/docks/browserdock.h`：

1. 在 `namespace app {` 之后、`class BrowserDock` 之前加入：

```cpp
class BrowserTree;
```

2. 在 `private:` 之后加入 friend 声明（`BrowserTree` 需要访问私有 `NodeKind`/`mNodes`）：

```cpp
    friend class BrowserTree;
```

3. 在 `NodeKind` 枚举里、`Folder` 之后加入 `OsmFile`：

```cpp
    enum class NodeKind {
        Drive,
        Folder,
        OsmFile,
        SqliteFile,
        PostgresRoot,
        PostgresConnection,
        Schema,
        Table,
        Field,
        Info,
        Placeholder,
        Error
    };
```

4. 把成员声明改成 `BrowserTree`：

```cpp
    BrowserTree *mTree = nullptr;
```

修改 `src/app/ui/docks/browserdock.cpp`：

1. 在 include 区加入：

```cpp
#include "browser/browserdrag.h"
#include "browser/browserfiletypes.h"
```

2. 删除匿名命名空间里的整个 `isSqliteFile()` 函数（原 32-37 行），改用共享判定。

3. 在匿名命名空间结束后、`BrowserDock::BrowserDock` 之前加入：

```cpp
class BrowserTree : public QTreeWidget
{
public:
    explicit BrowserTree(BrowserDock *dock, QWidget *parent = nullptr)
        : QTreeWidget(parent)
        , mDock(dock)
    {
    }

protected:
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        if (items.size() != 1)
            return nullptr;
        const BrowserDock::NodeData data = mDock->mNodes.value(items.first());
        if (data.kind != BrowserDock::NodeKind::OsmFile || data.path.isEmpty())
            return nullptr;
        return createBrowserFileMimeData(data.path);
    }

private:
    BrowserDock *mDock = nullptr;
};
```

4. 构造函数里把创建树的语句改成：

```cpp
    mTree = new BrowserTree(this, this);
```

并在 `mTree->setExpandsOnDoubleClick(true);` 之后加入：

```cpp
    mTree->setDragEnabled(true);
    mTree->setDragDropMode(QAbstractItemView::DragOnly);
    mTree->setDefaultDropAction(Qt::CopyAction);
```

5. 把 `loadFolder()` 的文件循环（原 412-421 行）替换为：

```cpp
    for (const QFileInfo &entry : entries) {
        if (!entry.isFile())
            continue;
        const QString absolute = normalizedPath(entry.absoluteFilePath());
        if (isOsmMapFile(absolute)) {
            NodeData childData;
            childData.kind = NodeKind::OsmFile;
            childData.path = absolute;
            QTreeWidgetItem *child = makeItem(
                item, entry.fileName(), QStringLiteral("browser-osm"),
                NodeKind::OsmFile, childData);
            child->setToolTip(0, absolute);
        } else if (isSqliteDatabaseFile(absolute)) {
            NodeData childData;
            childData.kind = NodeKind::SqliteFile;
            childData.providerKey = QStringLiteral("sqlite");
            childData.path = absolute;
            makeItem(item, entry.fileName(), QStringLiteral("browser-sqlite"),
                     NodeKind::SqliteFile, childData);
        }
    }
```

修改 `src/app/ui/icons.cpp`。把 `browser-folder` 分支结尾到 `browser-sqlite` 分支开头的这段：

```cpp
        p.drawPath(folder);
    } else if (key == QLatin1String("browser-sqlite")) {
```

替换为：

```cpp
        p.drawPath(folder);
    } else if (key == QLatin1String("browser-osm")) {
        QPainterPath page;
        page.moveTo(5, 3);
        page.lineTo(14, 3);
        page.lineTo(19, 8);
        page.lineTo(19, 21);
        page.lineTo(5, 21);
        page.closeSubpath();
        p.drawPath(page);
        p.drawLine(QPointF(14, 3), QPointF(14, 8));
        p.drawLine(QPointF(14, 8), QPointF(19, 8));
        p.setBrush(color);
        p.drawEllipse(QPointF(9, 14), 1.1, 1.1);
        p.drawEllipse(QPointF(15, 10.5), 1.1, 1.1);
        p.drawEllipse(QPointF(15, 17.5), 1.1, 1.1);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(9.8, 13.6), QPointF(14.2, 10.9));
        p.drawLine(QPointF(9.8, 14.4), QPointF(14.2, 17.1));
    } else if (key == QLatin1String("browser-sqlite")) {
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_browser$" --output-on-failure
```

预期：构建成功，`tst_browser` 全部通过，包括新增的目录枚举与 OSM 无子项测试。

拖拽源本身没有自动化测试（`QDrag::exec()` 会进入平台拖拽循环）；拖拽行为在 Task 8 手工验收第 3、12 项覆盖。

- [ ] **Step 5: 提交**

```bash
git add src/app/ui/docks/browserdock.h src/app/ui/docks/browserdock.cpp \
        src/app/ui/icons.cpp tests/tst_browser.cpp
git commit -m "feat(browser): 列出 OSM 文件并支持拖拽"
```

---

### Task 4: 地图画布接收 Browser 文件拖放

**Files:**
- Modify: `src/app/ui/widgets/mapcanvaswidget.h:107-115`
- Modify: `src/app/ui/widgets/mapcanvaswidget.cpp:1130-1145`
- Modify: `tests/CMakeLists.txt:47-58`
- Test: `tests/tst_mapcanvas.cpp`

**Interfaces:**
- Consumes: `app::browserFileFromMimeData()`。
- Produces: `void MapCanvasWidget::browserFileDropped(const QString &path);`

- [ ] **Step 1: 写失败测试**

在 `tests/tst_mapcanvas.cpp` 顶部加入：

```cpp
#include "browser/browserdrag.h"

#include <QCoreApplication>
#include <QDir>
#include <QDropEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>
#include <memory>
```

在 `private slots:` 末尾加入：

```cpp
    void browserFileDropSignalsPath();
```

在文件末尾 `QTEST_MAIN(TstMapCanvas)` 之前加入：

```cpp
void TstMapCanvas::browserFileDropSignalsPath()
{
    app::MapCanvasWidget canvas;
    canvas.resize(320, 240);
    QSignalSpy browserDropped(&canvas, &app::MapCanvasWidget::browserFileDropped);
    QSignalSpy filesDropped(&canvas, &app::MapCanvasWidget::filesDropped);

    const QString path = QDir(QDir::tempPath()).filePath(
        QStringLiteral("browser drop 道路.osm"));
    const QString expected = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    std::unique_ptr<QMimeData> mime(app::createBrowserFileMimeData(path));
    QVERIFY(mime);

    QDropEvent browserEvent(QPointF(20, 20), Qt::CopyAction, mime.get(),
                            Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&canvas, &browserEvent);
    QCOMPARE(browserDropped.count(), 1);
    QCOMPARE(browserDropped.first().at(0).toString(), expected);
    QCOMPARE(filesDropped.count(), 0);

    QMimeData urlMime;
    urlMime.setUrls({QUrl::fromLocalFile(path)});
    QDropEvent urlEvent(QPointF(20, 20), Qt::CopyAction, &urlMime,
                        Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&canvas, &urlEvent);
    QCOMPARE(browserDropped.count(), 1);
    QCOMPARE(filesDropped.count(), 1);
    const QStringList droppedPaths = filesDropped.first().at(0).toStringList();
    QCOMPARE(droppedPaths.size(), 1);
    QCOMPARE(QDir::cleanPath(droppedPaths.first()), expected);
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
```

预期：编译失败，错误包含 `no member named 'browserFileDropped' in 'app::MapCanvasWidget'`（或 MSVC 的 `is not a member`）。

- [ ] **Step 3: 实现 MIME 识别与信号，并接入测试 CMake**

在 `src/app/ui/widgets/mapcanvaswidget.h` 的 `signals:` 里、`filesDropped` 之后加入：

```cpp
    void browserFileDropped(const QString &path);
```

在 `src/app/ui/widgets/mapcanvaswidget.cpp` 的 include 区加入：

```cpp
#include "browser/browserdrag.h"
```

把 `dragEnterEvent()` 改为：

```cpp
void MapCanvasWidget::dragEnterEvent(QDragEnterEvent *event)
{
    if (!browserFileFromMimeData(event->mimeData()).isEmpty()
        || event->mimeData()->hasUrls())
        event->acceptProposedAction();
}
```

把 `dropEvent()` 改为：

```cpp
void MapCanvasWidget::dropEvent(QDropEvent *event)
{
    const QString browserPath = browserFileFromMimeData(event->mimeData());
    if (!browserPath.isEmpty()) {
        emit browserFileDropped(browserPath);
        event->acceptProposedAction();
        return;
    }

    QStringList paths;
    for (const auto &url : event->mimeData()->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    if (!paths.isEmpty())
        emit filesDropped(paths);
    event->acceptProposedAction();
}
```

在 `tests/CMakeLists.txt` 的 `tst_mapcanvas` 目标里、`mapcanvaswidget.cpp` 之后加入：

```cmake
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_mapcanvas$" --output-on-failure
```

预期：构建成功，`tst_mapcanvas` 全部通过（包含新增 `browserFileDropSignalsPath`）。

- [ ] **Step 5: 提交**

```bash
git add src/app/ui/widgets/mapcanvaswidget.h src/app/ui/widgets/mapcanvaswidget.cpp \
        tests/CMakeLists.txt tests/tst_mapcanvas.cpp
git commit -m "feat(map): 接收 Browser 文件拖放"
```

---

### Task 5: 图层面板接收 Browser 文件拖放

**Files:**
- Modify: `src/app/ui/docks/layersdock.h`
- Modify: `src/app/ui/docks/layersdock.cpp`
- Modify: `tests/CMakeLists.txt:67-88`
- Test: `tests/tst_layers.cpp`

**Interfaces:**
- Consumes: `app::browserFileFromMimeData()`。
- Produces: `void LayersDock::browserFileDropped(const QString &path);`
- 行为：只接受 `kBrowserFileMimeType`；其他格式 `ignore()`，让事件继续冒泡到 MainWindow。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_layers.cpp` 顶部加入：

```cpp
#include "browser/browserdrag.h"

#include <QCoreApplication>
#include <QDropEvent>
#include <QFileInfo>
#include <QMimeData>
#include <QUrl>
#include <memory>
```

在 `private slots:` 末尾加入：

```cpp
    void browserFileDropSignalsPath();
```

在文件末尾 `QTEST_MAIN(TstLayers)` 之前加入：

```cpp
void TstLayers::browserFileDropSignalsPath()
{
    AppController controller;
    app::LayersDock dock(&controller);
    QSignalSpy dropped(&dock, &app::LayersDock::browserFileDropped);

    const QString path = QDir(QDir::tempPath()).filePath(
        QStringLiteral("layers drop 道路.osm"));
    const QString expected = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    std::unique_ptr<QMimeData> mime(app::createBrowserFileMimeData(path));
    QVERIFY(mime);

    QDropEvent browserEvent(QPointF(20, 20), Qt::CopyAction, mime.get(),
                            Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&dock, &browserEvent);
    QCOMPARE(dropped.count(), 1);
    QCOMPARE(dropped.first().at(0).toString(), expected);
    QVERIFY(browserEvent.isAccepted());

    QMimeData urlMime;
    urlMime.setUrls({QUrl::fromLocalFile(path)});
    QDropEvent urlEvent(QPointF(20, 20), Qt::CopyAction, &urlMime,
                        Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&dock, &urlEvent);
    QCOMPARE(dropped.count(), 1);
    QVERIFY(!urlEvent.isAccepted());
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
```

预期：编译失败，错误包含 `no member named 'browserFileDropped' in 'app::LayersDock'`。

- [ ] **Step 3: 实现拖放识别与信号，并接入测试 CMake**

修改 `src/app/ui/docks/layersdock.h`：

1. 前置声明拖放事件类：

```cpp
QT_BEGIN_NAMESPACE
class QDragEnterEvent;
class QDropEvent;
class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;
QT_END_NAMESPACE
```

2. 在 `public:` 构造函数之后加入受保护重写：

```cpp
protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
```

3. 在 `signals:` 里加入：

```cpp
    void browserFileDropped(const QString &path);
```

修改 `src/app/ui/docks/layersdock.cpp`：

1. 在 include 区加入：

```cpp
#include "browser/browserdrag.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
```

2. 在构造函数开头、`setObjectName(...)` 之后加入：

```cpp
    setAcceptDrops(true);
```

3. 在 `setWidget(container);` 之后加入，确保树与容器不会吞掉拖放事件：

```cpp
    // 只让停靠面板本身接收拖放，事件从子控件冒泡到 LayersDock。
    container->setAcceptDrops(false);
    m_tree->setAcceptDrops(false);
    m_tree->viewport()->setAcceptDrops(false);
```

4. 在 `namespace app {` 结束前（`refreshTree()` 等定义之后）加入：

```cpp
void LayersDock::dragEnterEvent(QDragEnterEvent *event)
{
    if (!browserFileFromMimeData(event->mimeData()).isEmpty())
        event->acceptProposedAction();
    else
        event->ignore();
}

void LayersDock::dropEvent(QDropEvent *event)
{
    const QString path = browserFileFromMimeData(event->mimeData());
    if (path.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    emit browserFileDropped(path);
}
```

在 `tests/CMakeLists.txt` 的 `tst_layers` 目标里、`layersdock.cpp` 之后加入：

```cmake
    ${CMAKE_SOURCE_DIR}/src/app/browser/browserdrag.cpp
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_layers$" --output-on-failure
```

预期：构建成功，`tst_layers` 全部通过（包含新增 `browserFileDropSignalsPath`）。

- [ ] **Step 5: 提交**

```bash
git add src/app/ui/docks/layersdock.h src/app/ui/docks/layersdock.cpp \
        tests/CMakeLists.txt tests/tst_layers.cpp
git commit -m "feat(layers): 接收 Browser 文件拖放"
```

---

### Task 6: AppController 按路径查询文件图层 id

**Files:**
- Modify: `src/app/appcontroller.h:73-83`
- Modify: `src/app/filelayers.cpp:11-44`
- Test: `tests/tst_layers.cpp`

**Interfaces:**
- Consumes: 无。
- Produces: `QString AppController::fileLayerId(const QString &path) const;`
  - 使用与 `fileId()` 相同的规范化：`canonicalFilePath()`，失败时 `absoluteFilePath()`，`cleanPath()`，Windows 下 `toCaseFolded()`。
  - 对应图层不存在时返回空字符串。

- [ ] **Step 1: 写失败测试**

在 `tests/tst_layers.cpp` 的 `private slots:` 里、`browserFileDropSignalsPath();` 之后加入：

```cpp
    void fileLayerIdLookup();
```

在 `browserFileDropSignalsPath()` 之后、`QTEST_MAIN(TstLayers)` 之前加入：

```cpp
void TstLayers::fileLayerIdLookup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeSquare(dir.filePath(QStringLiteral("lookup.osm")), 110);

    AppController controller;
    QVERIFY(controller.addFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QCOMPARE(controller.fileLayers().size(), 1);

    const QString id = controller.fileLayerId(path);
    QVERIFY(!id.isEmpty());
    QCOMPARE(id, controller.fileLayers().first().id);
    QCOMPARE(controller.fileLayerId(QDir::toNativeSeparators(path)), id);
    QVERIFY(controller.fileLayerId(
        dir.filePath(QStringLiteral("missing.osm"))).isEmpty());
}
```

- [ ] **Step 2: 运行测试，确认失败**

```bash
cmd //c scripts\\build.bat debug
```

预期：编译失败，错误包含 `no member named 'fileLayerId' in 'AppController'`。

- [ ] **Step 3: 实现查询**

在 `src/app/appcontroller.h` 的 `bool addFiles(const QStringList &paths);` 之后加入：

```cpp
    // 返回该路径对应的文件图层 id；图层不存在时返回空字符串。
    // 路径规范与内部 fileId() 完全一致，供拖放确认后设置可见性。
    QString fileLayerId(const QString &path) const;
```

在 `src/app/filelayers.cpp` 的 `AppController::layerIndex()` 定义之后加入：

```cpp
QString AppController::fileLayerId(const QString &path) const
{
    if (path.isEmpty())
        return {};
    const QString id = fileId(path);
    return layerIndex(id) >= 0 ? id : QString();
}
```

- [ ] **Step 4: 构建并运行测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug -R "^tst_layers$" --output-on-failure
```

预期：构建成功，`tst_layers` 全部通过（包含新增 `fileLayerIdLookup`）。

- [ ] **Step 5: 提交**

```bash
git add src/app/appcontroller.h src/app/filelayers.cpp tests/tst_layers.cpp
git commit -m "feat(app): 增加文件图层路径查询"
```

---

### Task 7: 主窗口统一确认并加载 Browser 拖入文件

**Files:**
- Modify: `src/app/ui/mainwindow.h:132-142`
- Modify: `src/app/ui/mainwindow.cpp:74-79`、`620-664`、`1427-1466`
- Test: 无自动化测试（模态确认框按规格由 Task 8 手工验收覆盖）。

**Interfaces:**
- Consumes:
  - `MapCanvasWidget::browserFileDropped(const QString &)`
  - `LayersDock::browserFileDropped(const QString &)`
  - `AppController::fileLayerId(const QString &)`
  - `AppController::setFileLayerVisible(const QString &, bool)`
  - `app::isOsmMapFile(const QString &)`
  - `app::formatBytes(qint64)`
- Produces:
  - `bool MainWindow::addFilesInternal(const QStringList &paths, bool confirmLargeFile)`
  - `void MainWindow::confirmBrowserFileDrop(const QString &path)`

- [ ] **Step 1: 加入声明、常量、连接与实现**

修改 `src/app/ui/mainwindow.h`，在 `void loadFiles(const QStringList &paths);` 之后加入：

```cpp
    bool addFilesInternal(const QStringList &paths, bool confirmLargeFile);
    void confirmBrowserFileDrop(const QString &path);
```

修改 `src/app/ui/mainwindow.cpp` 的 include 区，在 `#include "appcontroller.h"` 之后加入：

```cpp
#include "browser/browserfiletypes.h"
```

在匿名命名空间里、`kLargeFileConfirmBytes` 之后加入：

```cpp
// Browser 拖放的「文件较大」提示阈值（200 MiB）。仅用于 confirmBrowserFileDrop，
// 不复用菜单/资源管理器入口的 10 MB 确认阈值。
constexpr qint64 kBrowserDropLargeFileBytes = 200LL * 1024 * 1024;
```

在 `connectController()` 里、`connect(m_canvas, &MapCanvasWidget::filesDropped, ...)` 之后加入：

```cpp
    connect(m_canvas, &MapCanvasWidget::browserFileDropped,
            this, &MainWindow::confirmBrowserFileDrop);
    connect(m_layersDock, &LayersDock::browserFileDropped,
            this, &MainWindow::confirmBrowserFileDrop);
```

把 `MainWindow::loadFiles()`（原 1437-1466 行）整体替换为：

```cpp
void MainWindow::loadFiles(const QStringList &paths)
{
    addFilesInternal(paths, true);
}

bool MainWindow::addFilesInternal(const QStringList &paths, bool confirmLargeFile)
{
    if (m_ctrl->busy())
        return false;
    QStringList valid;
    qint64 totalBytes = 0;
    for (const auto &path : paths) {
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            showNotice(this, QMessageBox::Warning, tr("无法打开文件"),
                       tr("文件不存在或不是普通文件：\n%1").arg(path));
            continue;
        }
        valid.append(info.absoluteFilePath());
        totalBytes += info.size();
    }
    if (valid.isEmpty())
        return false;
    if (confirmLargeFile && totalBytes > kLargeFileConfirmBytes && !askConfirm(
            this, tr("添加大文件图层"),
            tr("将添加 %1 个文件，共 %2。文件会逐个解析，地图几何会保留在内存中。\n是否继续？")
                .arg(valid.size()).arg(formatBytes(totalBytes)), tr("继续解析"), tr("取消")))
        return false;
    for (const auto &path : valid) {
        addRecentFile(path);
        addEvent(tr("添加文件图层：%1").arg(QFileInfo(path).fileName()), EventKind::Info);
    }
    const bool accepted = m_ctrl->addFiles(valid);
    if (accepted) {
        setStatusText(m_ctrl->busy() ? tr("正在逐个解析文件图层…")
                                     : tr("已选择文件图层"), QString());
    }
    return accepted;
}
```

紧接着在 `addFilesInternal()` 之后加入：

```cpp
void MainWindow::confirmBrowserFileDrop(const QString &path)
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再拖入文件"), QStringLiteral("accent"));
        return;
    }
    if (m_ctrl->editing()) {
        showNotice(this, QMessageBox::Information, tr("编辑提示"),
                   tr("请先停止编辑，再添加其他文件。"));
        return;
    }

    const QFileInfo info(path);
    if (path.isEmpty() || !info.exists() || !info.isFile()
        || !isOsmMapFile(path)) {
        showNotice(this, QMessageBox::Warning, tr("无法添加文件"),
                   tr("文件不存在、不是普通文件或格式不受支持：\n%1").arg(path));
        return;
    }

    QString text = tr("将「%1」添加到图层并在地图上显示？").arg(info.fileName());
    if (info.size() > kBrowserDropLargeFileBytes) {
        text += tr("\n\n文件大小 %1，文件较大，解析可能需要较长时间。")
                    .arg(formatBytes(info.size()));
    }
    if (!askConfirm(this, tr("添加图层"), text, tr("添加并显示"), tr("取消")))
        return;

    if (!addFilesInternal({path}, false))
        return;

    const QString id = m_ctrl->fileLayerId(path);
    if (!id.isEmpty())
        m_ctrl->setFileLayerVisible(id, true);
}
```

- [ ] **Step 2: 构建**

```bash
cmd //c scripts\\build.bat debug
```

预期：构建成功，无警告级错误。

- [ ] **Step 3: 运行现有回归测试**

```bash
ctest --preset ninja-debug --output-on-failure
```

预期：全部测试通过。此时确认框、阈值和拖拽交互尚无自动化覆盖，由 Task 8 手工验收。

- [ ] **Step 4: 提交**

```bash
git add src/app/ui/mainwindow.h src/app/ui/mainwindow.cpp
git commit -m "feat(app): 确认并加载 Browser 拖入文件"
```

---

### Task 8: 全量验证与手工验收

**Files:**
- 无新增文件；只在发现问题时修改相关实现并补测。

**Interfaces:**
- Consumes: Task 1-7 的全部产物。
- Produces: 可交付的验证结果。

- [ ] **Step 1: 全量构建与自动化测试**

```bash
cmd //c scripts\\build.bat debug
ctest --preset ninja-debug --output-on-failure
```

预期：构建成功；既有全部测试目标与本计划扩展的用例全部通过，且不新增测试目标。

- [ ] **Step 2: 手工验收**

启动程序：

```bash
cmd //c scripts\\run.bat
```

逐项确认：

1. Browser 目录显示 `.osm`/`.pbf`/`.osmx` 与 SQLite 文件，不显示 `.txt` 等无关文件。
2. OSM 文件节点没有子项，图标随主题切换刷新。
3. 拖 OSM 文件到地图 → 弹确认 → 点「添加并显示」→ 地图显示全部点/线/面。
4. 拖 OSM 文件到图层面板 → 同样确认与显示；两处文案一致。
5. 确认框点「取消」→ 不新增图层、不写最近文件与事件日志。
6. 大于 200 MiB 的文件：确认框显示格式化大小与「文件较大」提示，且不再弹 10 MB 确认框。
7. 小于 200 MiB 的文件：确认框不显示大小提示。
8. 已在图层中的文件再次拖入：不重复解析、不新增条目，被隐藏的图层重新显示。
9. 解析进行中拖入：状态栏提示「正在解析，请稍后再拖入文件」，不弹确认。
10. 编辑状态下拖入：提示「请先停止编辑，再添加其他文件。」，不弹确认。
11. 资源管理器直接拖入地图/主窗口：行为与原来一致（10 MB 阈值不变）。
12. 拖文件夹、SQLite 文件、PostgreSQL 节点：拖拽不启动。

- [ ] **Step 3: 检查工作区**

```bash
git status --short
git log --oneline -8
```

预期：工作区干净；提交都在 `feature/browser-file-drag` 上，`main` 未变动。

如果手工验收发现问题：修复后补对应测试，重新执行 Step 1，再提交（提交信息使用 `fix(browser): ...`）。不要为了通过验收而放宽测试或改动既有 10 MB 阈值。

---

## Self-Review Notes

- 规格 5.1 文件类型判定 → Task 1。
- 规格 5.2/5.3/5.4 目录枚举、OSM 节点无子项、图标 → Task 3。
- 规格 6.1 MIME 载荷 → Task 2；6.2 拖拽源 → Task 3；6.3 地图 → Task 4；6.4 图层面板 → Task 5。
- 规格 6.5 主窗口只处理 URL：现有 `dragEnterEvent()`/`dropEvent()` 未修改，自定义 MIME 不在主窗口接受，无需任务。
- 规格 7.1/7.2/7.3/7.4 确认、阈值、加载重构、重复拖入 → Task 6 + Task 7。
- 规格 8 错误边界 → Task 4/5 的格式校验、Task 7 的忙碌/编辑/文件校验。
- 规格 9.1/9.2 自动化测试 → Task 1/2/3/4/5/6；9.3 手工验收 → Task 8。
- 未新增 `MapSceneLayer` 字段，未修改 renderer/picking/provider/core。
