# OSM 解析器第一阶段（目录重组 + 解析器）实现计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 重组项目目录为"核心库 + 双前端"结构，并实现 OSM XML 解析器、二进制中间格式、统计、CLI 与 GUI 统计界面。

**Architecture:** 静态库 `osm_core`（仅依赖 QtCore）承载模型/解析/IO/统计；`osm_workbench`（GUI）与 `osm_cli`（命令行）两个可执行程序作为薄前端。解析器走 `OsmParser` 抽象接口（PBF 预留位），QXmlStreamReader 流式解析。

**Tech Stack:** Qt 6.5+ / C++17 / CMake ≥ 3.19 / Qt Test / Windows。

**Spec:** `docs/superpowers/specs/2026-09-15-osm-project-structure-design.md`

## Global Constraints

- Qt 6.5 起；C++17；CMake ≥ 3.19；目标平台 Windows 桌面
- `osm_core` 只依赖 QtCore——禁止出现任何 QtWidgets 头文件
- 核心库统一命名空间 `osm`；IO 用子命名空间 `osm::io`；文件名小写（`xmlparser.h`），类名 PascalCase（`XmlOsmParser`）
- 界面文案与 CLI 输出用中文；CLI 统计输出格式固定（见 Task 6），集成测试依赖它
- TDD：每个功能先写失败测试再实现；每个任务结束必须 `ctest` 全绿 + git 提交
- 提交信息用英文 conventional 前缀（`docs:` / `test:` / `feat:` / `refactor:`）
- 构建命令统一（仓库根目录执行）：`cmake -S . -B build` → `cmake --build build` → `ctest --test-dir build --output-on-failure`
- 中间格式扩展名 `.osmx`；core 内头文件 include 一律 `#include "model/xxx.h"` 形式（core 目标 PUBLIC include 目录为 `src/core`）

---

### Task 1: 目录重组与 CMake 多目标骨架

**Files:**
- Create: `src/core/CMakeLists.txt`, `src/app/CMakeLists.txt`, `src/cli/CMakeLists.txt`, `src/cli/main.cpp`（占位 stub，Task 6 整体替换）, `tests/CMakeLists.txt`（空文件，Task 2 起逐步填充）
- Modify: `CMakeLists.txt`（整体重写）
- Move: `mainwindow.h/.cpp/.ui` → `src/app/`, `main.cpp` → `src/app/main.cpp`, `osm_workbench_zh_CN.ts` → `resources/`

**Interfaces:**
- Consumes: 无（现有文件）
- Produces: 目标 `osm_core`（空静态库）、`osm_workbench`、`osm_cli`；目录结构 src/core、src/app、src/cli、tests、resources

- [ ] **Step 1: 移动现有文件**

```bash
mkdir -p src/core src/app src/cli tests resources data/sample docs/design docs/reports
git mv mainwindow.h mainwindow.cpp mainwindow.ui src/app/
git mv main.cpp src/app/main.cpp
git mv osm_workbench_zh_CN.ts resources/
```

- [ ] **Step 2: 重写顶层 CMakeLists.txt**

```cmake
cmake_minimum_required(VERSION 3.19)
project(osm_workbench VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets LinguistTools Test)

qt_standard_project_setup()

add_subdirectory(src/core)
add_subdirectory(src/app)
add_subdirectory(src/cli)

enable_testing()
add_subdirectory(tests)

include(GNUInstallDirs)
install(TARGETS osm_workbench osm_cli
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)
qt_generate_deploy_app_script(
    TARGET osm_workbench
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})
```

- [ ] **Step 3: 创建 src/core/CMakeLists.txt**

```cmake
add_library(osm_core STATIC)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
```

说明：Task 1 中 osm_core 暂无可编译源文件（Task 2 起逐个加入）。若本机工具链报"空静态库"错误，临时在 src/core 下放一个只含 `namespace osm {}` 的 `osmcore.cpp` 加入源文件列表，Task 2 时删除。

- [ ] **Step 4: 创建 src/app/CMakeLists.txt**

```cmake
qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
)
target_link_libraries(osm_workbench PRIVATE osm_core Qt6::Widgets)
qt_add_translations(osm_workbench TS_FILES ${CMAKE_SOURCE_DIR}/resources/osm_workbench_zh_CN.ts)
```

- [ ] **Step 5: 创建 src/cli/CMakeLists.txt 与 stub main.cpp**

`src/cli/CMakeLists.txt`：

```cmake
qt_add_executable(osm_cli main.cpp)
target_link_libraries(osm_cli PRIVATE osm_core Qt6::Core)
if(WIN32)
    target_link_libraries(osm_cli PRIVATE psapi)
endif()
```

`src/cli/main.cpp`（占位，Task 6 整体替换）：

```cpp
#include <QCoreApplication>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QTextStream(stdout) << "osm_cli: not implemented yet\n";
    return 2;
}
```

- [ ] **Step 6: 创建空的 tests/CMakeLists.txt**

```bash
touch tests/CMakeLists.txt
```

- [ ] **Step 7: 配置并构建，验证骨架可用**

Run: `cmake -S . -B build && cmake --build build`
Expected: 配置与编译零错误（若找不到 Qt6，加 `-DCMAKE_PREFIX_PATH=<Qt安装路径>`，或用 Qt Creator 直接打开 CMakeLists.txt 构建）。启动 `build/osm_workbench.exe` 能显示原来的空主窗口；`build/osm_cli.exe` 打印占位提示并返回退出码 2。

- [ ] **Step 8: Commit**

```bash
git add -A
git commit -m "refactor: restructure into core lib + gui/cli targets"
```

---

### Task 2: 数据模型（model）

**Files:**
- Create: `src/core/model/element.h`, `src/core/model/osmdata.h`, `src/core/model/osmdata.cpp`, `tests/tst_model.cpp`
- Modify: `src/core/CMakeLists.txt`（加入 osmdata.cpp）, `tests/CMakeLists.txt`（重写为测试 foreach）

**Interfaces:**
- Consumes: `osm_core` 目标（Task 1）
- Produces（后续任务全部依赖，勿改名）:
  - `osm::Tag { QString key, value; }`、`osm::Node { qint64 id; double lat, lon; QVector<Tag> tags; }`、`osm::Way { qint64 id; QVector<qint64> nodeIds; QVector<Tag> tags; }`
  - `osm::RelationMember { enum class Type { Node, Way, Relation }; qint64 ref; QString role; Type type; }`、`osm::Relation { qint64 id; QVector<RelationMember> members; QVector<Tag> tags; }`
  - `osm::Bounds { bool valid = false; double minLat, minLon, maxLat, maxLon; }`
  - `osm::OsmData { QHash<qint64,Node> nodes; QHash<qint64,Way> ways; QHash<qint64,Relation> relations; Bounds bounds; QString sourceFile; void clear(); bool isEmpty() const; }`
  - 流操作符（Task 4 序列化使用）：`QDataStream &operator<<(QDataStream&, const Tag&)`、`>>`、`<<(QDataStream&, const RelationMember&)`、`>>`（在 element.h 中 inline 定义）

- [ ] **Step 1: 写失败测试 tests/tst_model.cpp**

```cpp
#include "model/element.h"
#include "model/osmdata.h"

#include <QtTest>

class TstModel : public QObject
{
    Q_OBJECT
private slots:
    void defaultEmpty();
    void insertAndLookup();
    void clearWorks();
    void boundsDefaultInvalid();
};

void TstModel::defaultEmpty()
{
    osm::OsmData data;
    QVERIFY(data.isEmpty());
    QCOMPARE(data.nodes.size(), 0);
    QCOMPARE(data.ways.size(), 0);
    QCOMPARE(data.relations.size(), 0);
}

void TstModel::insertAndLookup()
{
    osm::OsmData data;
    osm::Node node;
    node.id = 42;
    node.lat = 39.905;
    node.lon = 116.397;
    node.tags = {{QStringLiteral("name"), QStringLiteral("测试点")}};
    data.nodes.insert(node.id, node);
    QVERIFY(!data.isEmpty());
    QVERIFY(data.nodes.contains(42));
    QCOMPARE(data.nodes.value(42).tags.first().key, QStringLiteral("name"));

    osm::Way way;
    way.id = 7;
    way.nodeIds = {42, 43};
    data.ways.insert(way.id, way);
    QCOMPARE(data.ways.value(7).nodeIds, (QVector<qint64>{42, 43}));

    osm::Relation relation;
    relation.id = 5;
    relation.members = {{osm::RelationMember::Type::Way, 7, QStringLiteral("outer")}};
    data.relations.insert(relation.id, relation);
    QCOMPARE(data.relations.value(5).members.first().role, QStringLiteral("outer"));
    QCOMPARE(data.relations.value(5).members.first().ref, qint64(7));
}

void TstModel::clearWorks()
{
    osm::OsmData data;
    osm::Node node;
    node.id = 1;
    data.nodes.insert(1, node);
    data.sourceFile = QStringLiteral("a.osm");
    data.clear();
    QVERIFY(data.isEmpty());
    QVERIFY(data.sourceFile.isEmpty());
}

void TstModel::boundsDefaultInvalid()
{
    osm::OsmData data;
    QVERIFY(!data.bounds.valid);
}

QTEST_APPLESS_MAIN(TstModel)
#include "tst_model.moc"
```

- [ ] **Step 2: 配置 tests/CMakeLists.txt，跑测试确认失败**

`tests/CMakeLists.txt`：

```cmake
foreach(test_name tst_model)
    qt_add_executable(${test_name} ${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE osm_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
```

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure -R tst_model`
Expected: 编译失败（model/element.h 不存在）——红色。

- [ ] **Step 3: 实现 model**

`src/core/model/element.h`：

```cpp
#pragma once

#include <QDataStream>
#include <QString>
#include <QVector>

namespace osm {

struct Tag {
    QString key;
    QString value;
};

inline QDataStream &operator<<(QDataStream &s, const Tag &t)
{
    return s << t.key << t.value;
}

inline QDataStream &operator>>(QDataStream &s, Tag &t)
{
    return s >> t.key >> t.value;
}

struct Node {
    qint64 id = 0;
    double lat = 0.0;
    double lon = 0.0;
    QVector<Tag> tags;
};

struct Way {
    qint64 id = 0;
    QVector<qint64> nodeIds;
    QVector<Tag> tags;
};

struct RelationMember {
    enum class Type { Node, Way, Relation };

    Type type = Type::Node;
    qint64 ref = 0;
    QString role;
};

inline QDataStream &operator<<(QDataStream &s, const RelationMember &m)
{
    return s << static_cast<qint32>(m.type) << m.ref << m.role;
}

inline QDataStream &operator>>(QDataStream &s, RelationMember &m)
{
    qint32 type = 0;
    s >> type >> m.ref >> m.role;
    m.type = static_cast<RelationMember::Type>(type);
    return s;
}

struct Relation {
    qint64 id = 0;
    QVector<RelationMember> members;
    QVector<Tag> tags;
};

} // namespace osm
```

`src/core/model/osmdata.h`：

```cpp
#pragma once

#include "model/element.h"

#include <QHash>

namespace osm {

struct Bounds {
    bool valid = false;
    double minLat = 0.0;
    double minLon = 0.0;
    double maxLat = 0.0;
    double maxLon = 0.0;
};

class OsmData
{
public:
    void clear();
    bool isEmpty() const;

    QHash<qint64, Node> nodes;
    QHash<qint64, Way> ways;
    QHash<qint64, Relation> relations;
    Bounds bounds;
    QString sourceFile;
};

} // namespace osm
```

`src/core/model/osmdata.cpp`：

```cpp
#include "model/osmdata.h"

namespace osm {

void OsmData::clear()
{
    nodes.clear();
    ways.clear();
    relations.clear();
    bounds = Bounds{};
    sourceFile.clear();
}

bool OsmData::isEmpty() const
{
    return nodes.isEmpty() && ways.isEmpty() && relations.isEmpty();
}

} // namespace osm
```

修改 `src/core/CMakeLists.txt`，加入源文件：

```cmake
add_library(osm_core STATIC
    model/osmdata.cpp
)
target_include_directories(osm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(osm_core PUBLIC Qt6::Core)
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cmake --build build && ctest --test-dir build --output-on-failure -R tst_model`
Expected: PASS（4/4）。

- [ ] **Step 5: Commit**

```bash
git add src/core tests
git commit -m "feat: add OSM data model (node/way/relation/osmdata)"
```

---

### Task 3: XML 解析器（XmlOsmParser + OsmParser 接口）

**Files:**
- Create: `src/core/parser/osmparser.h`, `src/core/parser/osmparser.cpp`, `src/core/parser/xmlparser.h`, `src/core/parser/xmlparser.cpp`, `tests/tst_xmlparser.cpp`
- Modify: `src/core/CMakeLists.txt`（加 parser 源文件）, `tests/CMakeLists.txt`（foreach 列表加 tst_xmlparser）

**Interfaces:**
- Consumes: Task 2 的 `osm::OsmData` / `Node` / `Way` / `Relation` / `Bounds`
- Produces（Task 6/7 依赖，勿改名）:
  - `osm::OsmParser`：`virtual ~OsmParser() = default;`、`virtual bool parse(QIODevice &in, OsmData &out, QString *error, std::function<void(double)> progress = {}, std::atomic_bool *cancel = nullptr) = 0;`、`static std::unique_ptr<OsmParser> createForPath(const QString &path);`（.osm → XmlOsmParser；其余返回 nullptr 表示不支持）
  - `osm::XmlOsmParser : public OsmParser`——流式解析；cancel 时返回 false 且 error == "解析已取消"；progress 基于 `characterOffset()/in.size()`，仅在 total>0 时回调，单调递增，结束前必达 1.0

- [ ] **Step 1: 写失败测试 tests/tst_xmlparser.cpp**

```cpp
#include "model/osmdata.h"
#include "parser/xmlparser.h"

#include <QBuffer>
#include <QtTest>

using QL1S = QLatin1String;

namespace {
const QByteArray kValidDoc = R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6" generator="test">
  <bounds minlat="39.90" minlon="116.39" maxlat="39.92" maxlon="116.41"/>
  <node id="1001" lat="39.905" lon="116.397">
    <tag k="name" v="天安门广场"/>
    <tag k="highway" v="crossing"/>
  </node>
  <node id="1002" lat="39.906" lon="116.398"><tag k="highway" v="traffic_signals"/></node>
  <node id="1003" lat="39.907" lon="116.399"/>
  <way id="2001">
    <nd ref="1001"/><nd ref="1002"/><nd ref="1003"/>
    <tag k="highway" v="residential"/>
    <tag k="name" v="测试路"/>
  </way>
  <relation id="3001">
    <member type="way" ref="2001" role="outer"/>
    <member type="node" ref="1001" role="admin_centre"/>
    <tag k="type" v="multipolygon"/>
  </relation>
</osm>)";

osm::OsmData parseOrFail(const QByteArray &xml, bool *ok = nullptr)
{
    QBuffer buffer;
    buffer.setData(xml);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    const bool result = parser.parse(buffer, data, &error);
    if (ok)
        *ok = result;
    else
        QVERIFY2(result, qPrintable(error));
    return data;
}
} // namespace

class TstXmlParser : public QObject
{
    Q_OBJECT
private slots:
    void parsesValidDocument();
    void parsesEmptyDocument();
    void rejectsMalformedXml();
    void rejectsNodeWithoutLatLon();
    void reportsBounds();
    void cancelStopsParsing();
    void reportsProgressToCompletion();
};

void TstXmlParser::parsesValidDocument()
{
    const osm::OsmData data = parseOrFail(kValidDoc);
    QCOMPARE(data.nodes.size(), 3);
    QCOMPARE(data.ways.size(), 1);
    QCOMPARE(data.relations.size(), 1);

    const osm::Node &n = data.nodes.value(1001);
    QCOMPARE(n.lat, 39.905);
    QCOMPARE(n.lon, 116.397);
    QCOMPARE(n.tags.size(), 2);
    QCOMPARE(n.tags.first().key, QStringLiteral("name"));

    const osm::Way &w = data.ways.value(2001);
    QCOMPARE(w.nodeIds, (QVector<qint64>{1001, 1002, 1003}));
    QCOMPARE(w.tags.size(), 2);

    const osm::Relation &r = data.relations.value(3001);
    QCOMPARE(r.members.size(), 2);
    QCOMPARE(r.members.first().type, osm::RelationMember::Type::Way);
    QCOMPARE(r.members.first().ref, qint64(2001));
    QCOMPARE(r.members.first().role, QStringLiteral("outer"));
    QCOMPARE(r.members.last().type, osm::RelationMember::Type::Node);
    QCOMPARE(r.tags.first().key, QStringLiteral("type"));
}

void TstXmlParser::parsesEmptyDocument()
{
    const osm::OsmData data = parseOrFail("<osm version=\"0.6\"></osm>");
    QVERIFY(data.isEmpty());
}

void TstXmlParser::rejectsMalformedXml()
{
    bool ok = true;
    const QByteArray malformed = "<osm><node id=\"1\" lat=\"1\" lon=\"1\"></osm>";
    QBuffer buffer;
    buffer.setData(malformed);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    ok = parser.parse(buffer, data, &error);
    QVERIFY(!ok);
    QVERIFY(!error.isEmpty());
}

void TstXmlParser::rejectsNodeWithoutLatLon()
{
    bool ok = true;
    QBuffer buffer;
    buffer.setData("<osm><node id=\"1\"/></osm>");
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    ok = parser.parse(buffer, data, &error);
    QVERIFY(!ok);
    QVERIFY(error.contains(QL1S("lat")));
}

void TstXmlParser::reportsBounds()
{
    const osm::OsmData data = parseOrFail(kValidDoc);
    QVERIFY(data.bounds.valid);
    QCOMPARE(data.bounds.minLat, 39.90);
    QCOMPARE(data.bounds.maxLat, 39.92);
}

void TstXmlParser::cancelStopsParsing()
{
    QBuffer buffer;
    buffer.setData(kValidDoc);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    std::atomic_bool cancel{true};
    const bool ok = parser.parse(buffer, data, &error, {}, &cancel);
    QVERIFY(!ok);
    QCOMPARE(error, QStringLiteral("解析已取消"));
}

void TstXmlParser::reportsProgressToCompletion()
{
    QBuffer buffer;
    buffer.setData(kValidDoc);
    buffer.open(QIODevice::ReadOnly);
    osm::XmlOsmParser parser;
    osm::OsmData data;
    QString error;
    QVector<double> progress;
    const bool ok = parser.parse(buffer, data, &error,
                                 [&progress](double p) { progress.append(p); });
    QVERIFY(ok);
    QVERIFY(!progress.isEmpty());
    QCOMPARE(progress.last(), 1.0);
    for (int i = 1; i < progress.size(); ++i)
        QVERIFY(progress[i] >= progress[i - 1]);
}

QTEST_APPLESS_MAIN(TstXmlParser)
#include "tst_xmlparser.moc"
```

- [ ] **Step 2: 更新 tests/CMakeLists.txt，跑测试确认失败**

`tests/CMakeLists.txt` 的 foreach 列表改为：

```cmake
foreach(test_name tst_model tst_xmlparser)
```

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure -R tst_xmlparser`
Expected: 编译失败（parser/xmlparser.h 不存在）——红色。

- [ ] **Step 3: 实现解析器**

`src/core/parser/osmparser.h`：

```cpp
#pragma once

#include <QIODevice>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace osm {

class OsmData;

class OsmParser
{
public:
    virtual ~OsmParser() = default;

    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;

    static std::unique_ptr<OsmParser> createForPath(const QString &path);
};

} // namespace osm
```

`src/core/parser/osmparser.cpp`：

```cpp
#include "parser/osmparser.h"
#include "parser/xmlparser.h"

#include <QFileInfo>

namespace osm {

std::unique_ptr<OsmParser> OsmParser::createForPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("osm"))
        return std::make_unique<XmlOsmParser>();
    // .pbf 等格式暂不支持（PBF 解析器后置实现，走同一接口）
    return nullptr;
}

} // namespace osm
```

`src/core/parser/xmlparser.h`：

```cpp
#pragma once

#include "parser/osmparser.h"

namespace osm {

class XmlOsmParser : public OsmParser
{
public:
    bool parse(QIODevice &in, OsmData &out, QString *error,
               std::function<void(double)> progress = {},
               std::atomic_bool *cancel = nullptr) override;
};

} // namespace osm
```

`src/core/parser/xmlparser.cpp`：

```cpp
#include "parser/xmlparser.h"
#include "model/osmdata.h"

#include <QXmlStreamReader>

namespace osm {

static QString formatError(const QXmlStreamReader &xml)
{
    return QStringLiteral("第 %1 行第 %2 列: %3")
        .arg(xml.lineNumber())
        .arg(xml.columnNumber())
        .arg(xml.errorString());
}

bool XmlOsmParser::parse(QIODevice &in, OsmData &out, QString *error,
                         std::function<void(double)> progress, std::atomic_bool *cancel)
{
    out.clear();
    QXmlStreamReader xml(&in);
    const qint64 total = in.size();

    enum class Context { None, Node, Way, Relation };
    Context ctx = Context::None;
    Node node;
    Way way;
    Relation relation;
    double lastReported = -1.0;

    while (!xml.atEnd()) {
        if (cancel && cancel->load(std::memory_order_relaxed)) {
            if (error)
                *error = QStringLiteral("解析已取消");
            return false;
        }

        xml.readNext();
        if (xml.hasError()) {
            if (error)
                *error = formatError(xml);
            return false;
        }

        // 注意：characterOffset 按解码后字符计数，含多字节 UTF-8 时不会达到字节总数，
        // 因此结束前显式补报 1.0（见循环后）
        if (progress && total > 0) {
            const qint64 offset = xml.characterOffset();
            if (offset >= 0) {
                const double p = double(offset) / double(total);
                if (p - lastReported >= 0.001) {
                    lastReported = p;
                    progress(p);
                }
            }
        }

        if (xml.tokenType() == QXmlStreamReader::StartElement) {
            const auto name = xml.name();
            const auto attrs = xml.attributes();
            if (name == QLatin1String("bounds")) {
                out.bounds.valid = true;
                out.bounds.minLat = attrs.value(QLatin1String("minlat")).toDouble();
                out.bounds.minLon = attrs.value(QLatin1String("minlon")).toDouble();
                out.bounds.maxLat = attrs.value(QLatin1String("maxlat")).toDouble();
                out.bounds.maxLon = attrs.value(QLatin1String("maxlon")).toDouble();
            } else if (name == QLatin1String("node")) {
                ctx = Context::Node;
                node = Node{};
                bool okId = false, okLat = false, okLon = false;
                node.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                node.lat = attrs.value(QLatin1String("lat")).toDouble(&okLat);
                node.lon = attrs.value(QLatin1String("lon")).toDouble(&okLon);
                if (!okId || !okLat || !okLon) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": node 缺少有效的 id/lat/lon");
                    return false;
                }
            } else if (name == QLatin1String("way")) {
                ctx = Context::Way;
                way = Way{};
                bool okId = false;
                way.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": way 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("relation")) {
                ctx = Context::Relation;
                relation = Relation{};
                bool okId = false;
                relation.id = attrs.value(QLatin1String("id")).toLongLong(&okId);
                if (!okId) {
                    if (error)
                        *error = formatError(xml) + QStringLiteral(": relation 缺少有效的 id");
                    return false;
                }
            } else if (name == QLatin1String("tag")) {
                const Tag tag{attrs.value(QLatin1String("k")).toString(),
                              attrs.value(QLatin1String("v")).toString()};
                switch (ctx) {
                case Context::Node: node.tags.append(tag); break;
                case Context::Way: way.tags.append(tag); break;
                case Context::Relation: relation.tags.append(tag); break;
                case Context::None: break;
                }
            } else if (name == QLatin1String("nd")) {
                if (ctx == Context::Way) {
                    bool ok = false;
                    const qint64 ref = attrs.value(QLatin1String("ref")).toLongLong(&ok);
                    if (!ok) {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": nd 缺少有效的 ref");
                        return false;
                    }
                    way.nodeIds.append(ref);
                }
            } else if (name == QLatin1String("member")) {
                if (ctx == Context::Relation) {
                    RelationMember m;
                    const auto typeStr = attrs.value(QLatin1String("type"));
                    if (typeStr == QLatin1String("node"))
                        m.type = RelationMember::Type::Node;
                    else if (typeStr == QLatin1String("way"))
                        m.type = RelationMember::Type::Way;
                    else if (typeStr == QLatin1String("relation"))
                        m.type = RelationMember::Type::Relation;
                    else {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": member 类型无效");
                        return false;
                    }
                    bool ok = false;
                    m.ref = attrs.value(QLatin1String("ref")).toLongLong(&ok);
                    if (!ok) {
                        if (error)
                            *error = formatError(xml) + QStringLiteral(": member 缺少有效的 ref");
                        return false;
                    }
                    m.role = attrs.value(QLatin1String("role")).toString();
                    relation.members.append(m);
                }
            }
            // "osm"、"meta"、"note" 等其他元素直接忽略
        } else if (xml.tokenType() == QXmlStreamReader::EndElement) {
            const auto name = xml.name();
            if (name == QLatin1String("node") && ctx == Context::Node) {
                out.nodes.insert(node.id, node);
                ctx = Context::None;
            } else if (name == QLatin1String("way") && ctx == Context::Way) {
                out.ways.insert(way.id, way);
                ctx = Context::None;
            } else if (name == QLatin1String("relation") && ctx == Context::Relation) {
                out.relations.insert(relation.id, relation);
                ctx = Context::None;
            }
        }
    }
    // 解析成功结束时显式补报 1.0，保证进度条到达 100%
    if (progress && total > 0)
        progress(1.0);
    return true;
}

} // namespace osm
```

修改 `src/core/CMakeLists.txt`，源文件列表变为：

```cmake
add_library(osm_core STATIC
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
)
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 全部 PASS（tst_model 4 项 + tst_xmlparser 7 项）。

- [ ] **Step 5: Commit**

```bash
git add src/core tests
git commit -m "feat: add streaming OSM XML parser with progress and cancel"
```

---

### Task 4: 中间格式读写（二进制 + JSON）

**Files:**
- Create: `src/core/io/osmformat.h`, `src/core/io/osmbinarywriter.h/.cpp`, `src/core/io/osmbinaryreader.h/.cpp`, `src/core/io/osmjsonexporter.h/.cpp`, `tests/tst_io.cpp`
- Modify: `src/core/CMakeLists.txt`（加 io 源文件）, `tests/CMakeLists.txt`（加 tst_io）

**Interfaces:**
- Consumes: Task 2 的模型与流操作符
- Produces（Task 6 依赖，勿改名）:
  - `osm::io::kMagic`（quint32，值为 0x4F534D58，即字节 "OSMX"）与 `osm::io::kVersion`（quint32 = 1），定义于 osmformat.h
  - `osm::io::OsmBinaryWriter`：`bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);`
  - `osm::io::OsmBinaryReader`：`bool read(QIODevice &in, OsmData &out, QString *error = nullptr);`
  - `osm::io::OsmJsonExporter`：`bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);`
- 格式布局（设计文档引用）：magic 4 字节 + QDataStream(LittleEndian, Qt_6_5) 写入 version(quint32) → sourceFile → bounds.valid(quint8 兼容) → [bounds 4×double] → nodeCount(quint64) → 每节点 id/lat/lon/tags → wayCount → 每路 id/nodeIds/tags → relationCount → 每关系 id/members/tags

- [ ] **Step 1: 写失败测试 tests/tst_io.cpp**

```cpp
#include "io/osmbinaryreader.h"
#include "io/osmbinarywriter.h"
#include "io/osmjsonexporter.h"
#include "model/osmdata.h"

#include <QBuffer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

using QL1S = QLatin1String;

namespace {

osm::OsmData makeSampleData()
{
    osm::OsmData data;
    data.sourceFile = QStringLiteral("test.osm");
    data.bounds = osm::Bounds{true, 39.0, 116.0, 40.0, 117.0};

    osm::Node n1;
    n1.id = 1;
    n1.lat = 39.9;
    n1.lon = 116.4;
    n1.tags = {{QStringLiteral("name"), QStringLiteral("测试点")},
               {QStringLiteral("highway"), QStringLiteral("bus_stop")}};
    data.nodes.insert(1, n1);

    osm::Node n2;
    n2.id = 2;
    n2.lat = 39.91;
    n2.lon = 116.41;
    data.nodes.insert(2, n2);

    osm::Way w;
    w.id = 10;
    w.nodeIds = {1, 2};
    w.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}};
    data.ways.insert(10, w);

    osm::Relation r;
    r.id = 100;
    r.members = {{osm::RelationMember::Type::Way, 10, QStringLiteral("outer")},
                 {osm::RelationMember::Type::Node, 1, QStringLiteral("admin_centre")}};
    r.tags = {{QStringLiteral("type"), QStringLiteral("multipolygon")}};
    data.relations.insert(100, r);
    return data;
}

QByteArray writeBinary(const osm::OsmData &data)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QString error;
    QVERIFY2(osm::io::OsmBinaryWriter().write(buffer, data, &error), qPrintable(error));
    return bytes;
}

} // namespace

class TstIo : public QObject
{
    Q_OBJECT
private slots:
    void binaryRoundtrip();
    void binaryEmptyRoundtrip();
    void rejectsBadMagic();
    void rejectsBadVersion();
    void jsonContainsAllElements();
};

void TstIo::binaryRoundtrip()
{
    const osm::OsmData source = makeSampleData();
    const QByteArray bytes = writeBinary(source);

    QBuffer buffer;
    buffer.setData(bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));
    osm::OsmData out;
    QString error;
    QVERIFY2(osm::io::OsmBinaryReader().read(buffer, out, &error), qPrintable(error));

    QCOMPARE(out.sourceFile, source.sourceFile);
    QVERIFY(out.bounds.valid);
    QCOMPARE(out.bounds.minLat, source.bounds.minLat);
    QCOMPARE(out.bounds.maxLon, source.bounds.maxLon);
    QCOMPARE(out.nodes.size(), 2);
    QCOMPARE(out.ways.size(), 1);
    QCOMPARE(out.relations.size(), 1);

    const osm::Node &n = out.nodes.value(1);
    QCOMPARE(n.lat, 39.9);
    QCOMPARE(n.tags.size(), 2);
    QCOMPARE(n.tags.last().value, QStringLiteral("bus_stop"));

    QCOMPARE(out.ways.value(10).nodeIds, (QVector<qint64>{1, 2}));
    QCOMPARE(out.relations.value(100).members.first().ref, qint64(10));
    QCOMPARE(out.relations.value(100).members.first().type, osm::RelationMember::Type::Way);
}

void TstIo::binaryEmptyRoundtrip()
{
    osm::OsmData empty;
    const QByteArray bytes = writeBinary(empty);
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QString error;
    QVERIFY2(osm::io::OsmBinaryReader().read(buffer, out, &error), qPrintable(error));
    QVERIFY(out.isEmpty());
    QVERIFY(!out.bounds.valid);
}

void TstIo::rejectsBadMagic()
{
    QByteArray bytes = writeBinary(makeSampleData());
    bytes[0] = 'X'; // 破坏 magic
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QString error;
    QVERIFY(!osm::io::OsmBinaryReader().read(buffer, out, &error));
    QVERIFY(error.contains(QL1S("magic")));
}

void TstIo::rejectsBadVersion()
{
    QByteArray bytes = writeBinary(makeSampleData());
    bytes[4] = char(0xFF); // 破坏 version 低位（LittleEndian）
    QBuffer buffer;
    buffer.setData(bytes);
    buffer.open(QIODevice::ReadOnly);
    osm::OsmData out;
    QString error;
    QVERIFY(!osm::io::OsmBinaryReader().read(buffer, out, &error));
    // 注意：QLatin1String 不做 UTF-8 解码，非 ASCII 字面量必须用 QStringLiteral
    QVERIFY(error.contains(QStringLiteral("版本")));
}

void TstIo::jsonContainsAllElements()
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QString error;
    QVERIFY2(osm::io::OsmJsonExporter().write(buffer, makeSampleData(), &error), qPrintable(error));

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    QCOMPARE(parseError.error, QJsonParseError::NoError);
    const QJsonObject root = doc.object();
    QCOMPARE(root.value(QL1S("nodes")).toArray().size(), 2);
    QCOMPARE(root.value(QL1S("ways")).toArray().size(), 1);
    QCOMPARE(root.value(QL1S("relations")).toArray().size(), 1);
    // QHash 迭代顺序随机，不能假设数组顺序——按 id 查找
    QJsonObject node;
    const QJsonArray nodeArray = root.value(QL1S("nodes")).toArray();
    for (const QJsonValue &v : nodeArray) {
        if (v.toObject().value(QL1S("id")).toVariant().toLongLong() == 1)
            node = v.toObject();
    }
    QVERIFY(!node.isEmpty());
    QCOMPARE(node.value(QL1S("tags")).toArray().first().toObject().value(QL1S("k")).toString(),
             QStringLiteral("name"));
}

QTEST_APPLESS_MAIN(TstIo)
#include "tst_io.moc"
```

- [ ] **Step 2: 更新 tests/CMakeLists.txt，跑测试确认失败**

foreach 列表改为：

```cmake
foreach(test_name tst_model tst_xmlparser tst_io)
```

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure -R tst_io`
Expected: 编译失败（io/osmbinaryreader.h 不存在）——红色。

- [ ] **Step 3: 实现 io**

`src/core/io/osmformat.h`：

```cpp
#pragma once

#include <QtGlobal>

namespace osm::io {

// .osmx 文件头 magic，对应字节 "OSMX"
inline constexpr quint32 kMagic = 0x4F534D58u;
inline constexpr quint32 kVersion = 1;

} // namespace osm::io
```

`src/core/io/osmbinarywriter.h`：

```cpp
#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryWriter
{
public:
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
```

`src/core/io/osmbinarywriter.cpp`：

```cpp
#include "io/osmbinarywriter.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

#include <QDataStream>
#include <QIODevice>

namespace osm::io {

static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryWriter::write(QIODevice &out, const OsmData &data, QString *error)
{
    const char magic[4] = {'O', 'S', 'M', 'X'};
    if (out.write(magic, 4) != 4)
        return fail(error, QStringLiteral("无法写入文件头"));

    QDataStream ds(&out);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    ds << quint32(kVersion);
    ds << data.sourceFile << data.bounds.valid;
    if (data.bounds.valid)
        ds << data.bounds.minLat << data.bounds.minLon << data.bounds.maxLat << data.bounds.maxLon;

    ds << quint64(data.nodes.size());
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        ds << n.id << n.lat << n.lon << n.tags;
    }

    ds << quint64(data.ways.size());
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        ds << w.id << w.nodeIds << w.tags;
    }

    ds << quint64(data.relations.size());
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        ds << r.id << r.members << r.tags;
    }

    if (ds.status() != QDataStream::Ok)
        return fail(error, QStringLiteral("序列化失败"));
    return true;
}

} // namespace osm::io
```

`src/core/io/osmbinaryreader.h`：

```cpp
#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmBinaryReader
{
public:
    bool read(QIODevice &in, OsmData &out, QString *error = nullptr);
};

} // namespace io
} // namespace osm
```

`src/core/io/osmbinaryreader.cpp`：

```cpp
#include "io/osmbinaryreader.h"
#include "io/osmformat.h"
#include "model/osmdata.h"

#include <QDataStream>
#include <QIODevice>

#include <cstring>

namespace osm::io {

static bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

bool OsmBinaryReader::read(QIODevice &in, OsmData &out, QString *error)
{
    char magic[4] = {};
    if (in.read(magic, 4) != 4 || std::memcmp(magic, "OSMX", 4) != 0)
        return fail(error, QStringLiteral("不是有效的 .osmx 文件（magic 校验失败）"));

    QDataStream ds(&in);
    ds.setVersion(QDataStream::Qt_6_5);
    ds.setByteOrder(QDataStream::LittleEndian);

    quint32 version = 0;
    ds >> version;
    if (version != kVersion)
        return fail(error, QStringLiteral("不支持的格式版本: %1").arg(version));

    out.clear();
    ds >> out.sourceFile >> out.bounds.valid;
    if (out.bounds.valid)
        ds >> out.bounds.minLat >> out.bounds.minLon >> out.bounds.maxLat >> out.bounds.maxLon;

    quint64 count = 0;
    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Node n;
        ds >> n.id >> n.lat >> n.lon >> n.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("节点数据损坏（第 %1 个）").arg(i + 1));
        out.nodes.insert(n.id, n);
    }

    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Way w;
        ds >> w.id >> w.nodeIds >> w.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("路径数据损坏（第 %1 个）").arg(i + 1));
        out.ways.insert(w.id, w);
    }

    ds >> count;
    for (quint64 i = 0; i < count; ++i) {
        Relation r;
        ds >> r.id >> r.members >> r.tags;
        if (ds.status() != QDataStream::Ok)
            return fail(error, QStringLiteral("关系数据损坏（第 %1 个）").arg(i + 1));
        out.relations.insert(r.id, r);
    }

    return true;
}

} // namespace osm::io
```

`src/core/io/osmjsonexporter.h`：

```cpp
#pragma once

#include <QString>

class QIODevice;

namespace osm {

class OsmData;

namespace io {

class OsmJsonExporter
{
public:
    bool write(QIODevice &out, const OsmData &data, QString *error = nullptr);
};

} // namespace io
} // namespace osm
```

`src/core/io/osmjsonexporter.cpp`：

```cpp
#include "io/osmjsonexporter.h"
#include "model/osmdata.h"

#include <QIODevice>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace osm::io {

namespace {

QJsonArray tagsToJson(const QVector<Tag> &tags)
{
    QJsonArray array;
    for (const Tag &t : tags)
        array.append(QJsonObject{{QStringLiteral("k"), t.key}, {QStringLiteral("v"), t.value}});
    return array;
}

} // namespace

bool OsmJsonExporter::write(QIODevice &out, const OsmData &data, QString *error)
{
    QJsonArray nodes;
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        nodes.append(QJsonObject{{QStringLiteral("id"), n.id},
                                 {QStringLiteral("lat"), n.lat},
                                 {QStringLiteral("lon"), n.lon},
                                 {QStringLiteral("tags"), tagsToJson(n.tags)}});
    }

    QJsonArray ways;
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        QJsonArray refs;
        for (const qint64 ref : w.nodeIds)
            refs.append(ref);
        ways.append(QJsonObject{{QStringLiteral("id"), w.id},
                                {QStringLiteral("nds"), refs},
                                {QStringLiteral("tags"), tagsToJson(w.tags)}});
    }

    QJsonArray relations;
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        QJsonArray members;
        for (const RelationMember &m : r.members) {
            QString type;
            switch (m.type) {
            case RelationMember::Type::Node: type = QStringLiteral("node"); break;
            case RelationMember::Type::Way: type = QStringLiteral("way"); break;
            case RelationMember::Type::Relation: type = QStringLiteral("relation"); break;
            }
            members.append(QJsonObject{{QStringLiteral("type"), type},
                                       {QStringLiteral("ref"), m.ref},
                                       {QStringLiteral("role"), m.role}});
        }
        relations.append(QJsonObject{{QStringLiteral("id"), r.id},
                                     {QStringLiteral("members"), members},
                                     {QStringLiteral("tags"), tagsToJson(r.tags)}});
    }

    QJsonObject root;
    root.insert(QStringLiteral("source_file"), data.sourceFile);
    root.insert(QStringLiteral("nodes"), nodes);
    root.insert(QStringLiteral("ways"), ways);
    root.insert(QStringLiteral("relations"), relations);

    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (out.write(bytes) != bytes.size()) {
        if (error)
            *error = QStringLiteral("JSON 写入失败");
        return false;
    }
    return true;
}

} // namespace osm::io
```

修改 `src/core/CMakeLists.txt`，源文件列表变为：

```cmake
add_library(osm_core STATIC
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonexporter.cpp
)
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 全部 PASS（含 tst_io 5 项）。

- [ ] **Step 5: Commit**

```bash
git add src/core tests
git commit -m "feat: add osmx binary and JSON intermediate format io"
```

---

### Task 5: 统计（stats）

**Files:**
- Create: `src/core/stats/osmstats.h`, `src/core/stats/osmstats.cpp`, `tests/tst_stats.cpp`
- Modify: `src/core/CMakeLists.txt`（加 stats 源文件）, `tests/CMakeLists.txt`（加 tst_stats）

**Interfaces:**
- Consumes: Task 2 的 `osm::OsmData`
- Produces（Task 6/7 依赖，勿改名）:
  - `osm::TagCount { QString key; qint64 count; }`
  - `osm::OsmStats { qint64 nodeCount, wayCount, relationCount; QVector<TagCount> tagKeyCounts; }`（tagKeyCounts 按 count 降序；count 相同按 key 升序，保证输出确定）
  - `osm::OsmStats osm::computeStats(const OsmData &data);`

- [ ] **Step 1: 写失败测试 tests/tst_stats.cpp**

```cpp
#include "model/osmdata.h"
#include "stats/osmstats.h"

#include <QtTest>

using QL1S = QLatin1String;

namespace {

osm::OsmData makeTaggedData()
{
    osm::OsmData data;
    osm::Node n1;
    n1.id = 1;
    n1.tags = {{QStringLiteral("amenity"), QStringLiteral("cafe")}};
    data.nodes.insert(1, n1);

    osm::Node n2;
    n2.id = 2;
    n2.tags = {{QStringLiteral("amenity"), QStringLiteral("school")},
               {QStringLiteral("name"), QStringLiteral("测试学校")}};
    data.nodes.insert(2, n2);

    osm::Way w;
    w.id = 10;
    w.tags = {{QStringLiteral("highway"), QStringLiteral("residential")}};
    data.ways.insert(10, w);

    osm::Relation r;
    r.id = 100;
    r.tags = {{QStringLiteral("amenity"), QStringLiteral("park")}};
    data.relations.insert(100, r);
    return data;
}

} // namespace

class TstStats : public QObject
{
    Q_OBJECT
private slots:
    void countsElements();
    void emptyDataGivesZeroStats();
    void tagCountsSortedDescending();
    void tieBreaksByKey();
};

void TstStats::countsElements()
{
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QCOMPARE(stats.nodeCount, qint64(2));
    QCOMPARE(stats.wayCount, qint64(1));
    QCOMPARE(stats.relationCount, qint64(1));
}

void TstStats::emptyDataGivesZeroStats()
{
    const osm::OsmStats stats = osm::computeStats(osm::OsmData{});
    QCOMPARE(stats.nodeCount, qint64(0));
    QCOMPARE(stats.wayCount, qint64(0));
    QCOMPARE(stats.relationCount, qint64(0));
    QVERIFY(stats.tagKeyCounts.isEmpty());
}

void TstStats::tagCountsSortedDescending()
{
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QCOMPARE(stats.tagKeyCounts.size(), 3);
    QCOMPARE(stats.tagKeyCounts[0].key, QStringLiteral("amenity"));
    QCOMPARE(stats.tagKeyCounts[0].count, qint64(3));
    QCOMPARE(stats.tagKeyCounts[1].key, QStringLiteral("highway"));
    QCOMPARE(stats.tagKeyCounts[1].count, qint64(1));
    QCOMPARE(stats.tagKeyCounts[2].key, QStringLiteral("name"));
    QCOMPARE(stats.tagKeyCounts[2].count, qint64(1));
}

void TstStats::tieBreaksByKey()
{
    // highway 与 name 同为 1 次，按 key 升序：highway 在前
    const osm::OsmStats stats = osm::computeStats(makeTaggedData());
    QVERIFY(stats.tagKeyCounts[1].key < stats.tagKeyCounts[2].key);
}

QTEST_APPLESS_MAIN(TstStats)
#include "tst_stats.moc"
```

- [ ] **Step 2: 更新 tests/CMakeLists.txt，跑测试确认失败**

foreach 列表改为：

```cmake
foreach(test_name tst_model tst_xmlparser tst_io tst_stats)
```

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure -R tst_stats`
Expected: 编译失败（stats/osmstats.h 不存在）——红色。

- [ ] **Step 3: 实现 stats**

`src/core/stats/osmstats.h`：

```cpp
#pragma once

#include <QString>
#include <QVector>

namespace osm {

class OsmData;

struct TagCount {
    QString key;
    qint64 count = 0;
};

struct OsmStats {
    qint64 nodeCount = 0;
    qint64 wayCount = 0;
    qint64 relationCount = 0;
    // 按 count 降序；count 相同按 key 升序
    QVector<TagCount> tagKeyCounts;
};

OsmStats computeStats(const OsmData &data);

} // namespace osm
```

`src/core/stats/osmstats.cpp`：

```cpp
#include "stats/osmstats.h"
#include "model/osmdata.h"

#include <QHash>

#include <algorithm>

namespace osm {

OsmStats computeStats(const OsmData &data)
{
    OsmStats stats;
    stats.nodeCount = data.nodes.size();
    stats.wayCount = data.ways.size();
    stats.relationCount = data.relations.size();

    QHash<QString, qint64> keyCounts;
    const auto countTags = [&keyCounts](const QVector<Tag> &tags) {
        for (const Tag &t : tags)
            ++keyCounts[t.key];
    };
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it)
        countTags(it.value().tags);
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it)
        countTags(it.value().tags);
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it)
        countTags(it.value().tags);

    stats.tagKeyCounts.reserve(keyCounts.size());
    for (auto it = keyCounts.cbegin(); it != keyCounts.cend(); ++it)
        stats.tagKeyCounts.append(TagCount{it.key(), it.value()});
    std::sort(stats.tagKeyCounts.begin(), stats.tagKeyCounts.end(),
              [](const TagCount &a, const TagCount &b) {
                  if (a.count != b.count)
                      return a.count > b.count;
                  return a.key < b.key;
              });
    return stats;
}

} // namespace osm
```

修改 `src/core/CMakeLists.txt`，源文件列表变为：

```cmake
add_library(osm_core STATIC
    model/osmdata.cpp
    parser/osmparser.cpp
    parser/xmlparser.cpp
    io/osmbinaryreader.cpp
    io/osmbinarywriter.cpp
    io/osmjsonwriter.cpp
    stats/osmstats.cpp
)
```

- [ ] **Step 4: 跑测试确认通过**

Run: `cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 全部 PASS（含 tst_stats 4 项）。

- [ ] **Step 5: Commit**

```bash
git add src/core tests
git commit -m "feat: add osm statistics with sorted tag distribution"
```

---

### Task 6: CLI 程序与样例数据

**Files:**
- Create: `data/sample/sample.osm`, `tests/CMakeLists.txt` 追加集成测试块
- Modify: `src/cli/main.cpp`（整体替换 stub）

**Interfaces:**
- Consumes: Task 2-5 全部接口；输出格式固定如下（集成测试与测试报告依赖）：
  ```
  节点数: 4
  路径数: 1
  关系数: 1
  标签分布 (Top 20):
    highway: 3
    name: 3
    amenity: 1
    landuse: 1
    type: 1
  处理耗时: 12 ms
  峰值内存: 8.21 MB
  ```
- Produces: `osm_cli` 可执行程序——用法 `osm_cli <input> [-o out.osmx] [--json out.json] [--stats]`；退出码 0 成功 / 1 处理错误 / 2 参数错误；输入支持 .osm（XML 解析）与 .osmx（二进制读取）

- [ ] **Step 1: 创建样例数据 data/sample/sample.osm**

```xml
<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6" generator="osm_workbench_sample">
  <bounds minlat="39.90" minlon="116.39" maxlat="39.92" maxlon="116.41"/>
  <node id="1001" lat="39.905" lon="116.397">
    <tag k="name" v="天安门广场"/>
    <tag k="highway" v="crossing"/>
  </node>
  <node id="1002" lat="39.906" lon="116.398">
    <tag k="highway" v="traffic_signals"/>
  </node>
  <node id="1003" lat="39.907" lon="116.399"/>
  <node id="1004" lat="39.908" lon="116.400">
    <tag k="amenity" v="cafe"/>
    <tag k="name" v="测试咖啡"/>
  </node>
  <way id="2001">
    <nd ref="1001"/>
    <nd ref="1002"/>
    <nd ref="1003"/>
    <nd ref="1004"/>
    <tag k="highway" v="residential"/>
    <tag k="name" v="测试路"/>
  </way>
  <relation id="3001">
    <member type="way" ref="2001" role="outer"/>
    <member type="node" ref="1001" role="admin_centre"/>
    <tag k="type" v="multipolygon"/>
    <tag k="landuse" v="residential"/>
  </relation>
</osm>
```

（预期统计：节点 4 / 路径 1 / 关系 1；标签键 highway=3、name=3、amenity=1、landuse=1、type=1。）

- [ ] **Step 2: 实现 src/cli/main.cpp（整体替换）**

```cpp
#include "io/osmbinaryreader.h"
#include "io/osmbinarywriter.h"
#include "io/osmjsonexporter.h"
#include "model/osmdata.h"
#include "parser/osmparser.h"
#include "stats/osmstats.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <psapi.h>
#include <windows.h>
#endif

using QL1S = QLatin1String;

static qint64 peakMemoryBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

static void printStats(QTextStream &out, const osm::OsmStats &stats, qint64 elapsedMs)
{
    out << "节点数: " << stats.nodeCount << '\n'
        << "路径数: " << stats.wayCount << '\n'
        << "关系数: " << stats.relationCount << '\n'
        << "标签分布 (Top 20):\n";
    for (int i = 0; i < stats.tagKeyCounts.size() && i < 20; ++i)
        out << "  " << stats.tagKeyCounts[i].key << ": " << stats.tagKeyCounts[i].count << '\n';
    out << "处理耗时: " << elapsedMs << " ms\n";
    const qint64 peak = peakMemoryBytes();
    if (peak >= 0)
        out << "峰值内存: " << QString::number(peak / 1048576.0, 'f', 2) << " MB\n";
    else
        out << "峰值内存: 不可用\n";
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("osm_cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("OSM 数据解析命令行工具"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("input"),
                                 QStringLiteral("输入文件（.osm XML 或 .osmx 中间格式）"));
    const QCommandLineOption outputOpt({QStringLiteral("o"), QStringLiteral("output")},
                                       QStringLiteral("输出 .osmx 中间格式文件"), QStringLiteral("file"));
    const QCommandLineOption jsonOpt(QStringLiteral("json"),
                                     QStringLiteral("同时导出 JSON 调试文件"), QStringLiteral("file"));
    const QCommandLineOption statsOpt(QStringLiteral("stats"),
                                      QStringLiteral("打印统计信息（节点/路径/关系数、标签分布、耗时、峰值内存）"));
    parser.addOption(outputOpt);
    parser.addOption(jsonOpt);
    parser.addOption(statsOpt);
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    if (args.size() != 1) {
        QTextStream(stderr) << parser.helpText();
        return 2;
    }

    const QString inputPath = args.first();
    QFile in(inputPath);
    if (!in.open(QIODevice::ReadOnly)) {
        QTextStream(stderr) << "无法打开输入文件: " << inputPath << '\n';
        return 1;
    }

    osm::OsmData data;
    QString error;
    QElapsedTimer timer;
    timer.start();

    if (QFileInfo(inputPath).suffix().compare(QL1S("osmx"), Qt::CaseInsensitive) == 0) {
        osm::io::OsmBinaryReader reader;
        if (!reader.read(in, data, &error)) {
            QTextStream(stderr) << "读取中间格式失败: " << error << '\n';
            return 1;
        }
    } else {
        auto osmParser = osm::OsmParser::createForPath(inputPath);
        if (!osmParser) {
            QTextStream(stderr) << "不支持的文件格式: " << inputPath << "（支持 .osm 与 .osmx）\n";
            return 1;
        }
        if (!osmParser->parse(in, data, &error)) {
            QTextStream(stderr) << "解析失败: " << error << '\n';
            return 1;
        }
    }
    const qint64 elapsed = timer.elapsed();

    if (parser.isSet(outputOpt)) {
        QSaveFile outFile(parser.value(outputOpt));
        if (!outFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入输出文件: " << parser.value(outputOpt) << '\n';
            return 1;
        }
        osm::io::OsmBinaryWriter writer;
        if (!writer.write(outFile, data, &error)) {
            QTextStream(stderr) << "写入失败: " << error << '\n';
            return 1;
        }
        outFile.commit();
    }

    if (parser.isSet(jsonOpt)) {
        QSaveFile jsonFile(parser.value(jsonOpt));
        if (!jsonFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入 JSON 文件: " << parser.value(jsonOpt) << '\n';
            return 1;
        }
        osm::io::OsmJsonExporter jsonExporter;
        if (!jsonExporter.write(jsonFile, data, &error)) {
            QTextStream(stderr) << "JSON 导出失败: " << error << '\n';
            return 1;
        }
        jsonFile.commit();
    }

    if (parser.isSet(statsOpt))
        printStats(QTextStream(stdout), osm::computeStats(data), elapsed);
    return 0;
}
```

- [ ] **Step 3: 添加集成测试（tests/CMakeLists.txt 追加）**

```cmake
add_test(NAME cli_stats_smoke
         COMMAND osm_cli ${CMAKE_SOURCE_DIR}/data/sample/sample.osm --stats)
set_tests_properties(cli_stats_smoke PROPERTIES
    PASS_REGULAR_EXPRESSION "节点数: 4;路径数: 1;关系数: 1;highway: 3")
```

- [ ] **Step 4: 构建并跑全部测试**

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 全部 PASS（含 cli_stats_smoke）。

- [ ] **Step 5: 手工验证 CLI 全流程**

```bash
build/osm_cli.exe data/sample/sample.osm -o build/sample.osmx --json build/sample.json --stats
build/osm_cli.exe build/sample.osmx --stats
build/osm_cli.exe data/sample/sample.osm          # 无参数选项，静默成功，退出码 0
build/osm_cli.exe                                 # 无参数 → 打印用法到 stderr，退出码 2
build/osm_cli.exe 不存在.osm                      # 退出码 1 + 错误信息
```

Expected: 第一次命令输出上述固定格式统计；第二次读 .osmx 输出相同统计；退出码分别符合约定。

- [ ] **Step 6: Commit**

```bash
git add src/cli tests data/sample
git commit -m "feat: add osm_cli with stats, osmx/json export and sample data"
```

---

### Task 7: GUI 解析界面

**Files:**
- Create: `src/app/parseworker.h`, `src/app/parseworker.cpp`
- Modify: `src/app/mainwindow.ui`（整体替换）, `src/app/mainwindow.h`, `src/app/mainwindow.cpp`, `src/app/main.cpp`（加类型注册）, `src/app/CMakeLists.txt`（加 parseworker）

**Interfaces:**
- Consumes: Task 3 的 `OsmParser::createForPath` / `parse`、Task 5 的 `computeStats`、Task 2 的 `OsmData`
- Produces: GUI 支持 .osm 文件的 选择→后台解析（进度条/取消）→ 概览统计 + 标签分布 Top20 表格；`ParseWorker`（QObject，moveToThread 使用；槽 `run()` / `cancel()`；信号 `progressChanged(int)` / `finished(std::shared_ptr<osm::OsmData>, double)` / `failed(QString)`）

- [ ] **Step 1: 整体替换 src/app/mainwindow.ui**

```xml
<?xml version="1.0" encoding="UTF-8"?>
<ui version="4.0">
 <class>MainWindow</class>
 <widget class="QMainWindow" name="MainWindow">
  <property name="geometry">
   <rect>
    <x>0</x>
    <y>0</y>
    <width>720</width>
    <height>480</height>
   </rect>
  </property>
  <property name="windowTitle">
   <string>OSM 数据工作台</string>
  </property>
  <widget class="QWidget" name="centralwidget">
   <layout class="QVBoxLayout" name="verticalLayout">
    <item>
     <layout class="QHBoxLayout" name="fileLayout">
      <item>
       <widget class="QLineEdit" name="fileEdit">
        <property name="placeholderText">
         <string>选择 OSM 文件（.osm）…</string>
        </property>
       </widget>
      </item>
      <item>
       <widget class="QPushButton" name="browseButton">
        <property name="text">
         <string>浏览…</string>
        </property>
       </widget>
      </item>
      <item>
       <widget class="QPushButton" name="parseButton">
        <property name="text">
         <string>解析</string>
        </property>
       </widget>
      </item>
      <item>
       <widget class="QPushButton" name="cancelButton">
        <property name="enabled">
         <bool>false</bool>
        </property>
        <property name="text">
         <string>取消</string>
        </property>
       </widget>
      </item>
     </layout>
    </item>
    <item>
     <widget class="QProgressBar" name="progressBar">
      <property name="value">
       <number>0</number>
      </property>
      <property name="visible">
       <bool>false</bool>
      </property>
     </widget>
    </item>
    <item>
     <widget class="QTabWidget" name="tabWidget">
      <property name="currentIndex">
       <number>0</number>
      </property>
      <widget class="QWidget" name="overviewTab">
       <attribute name="title">
        <string>概览</string>
       </attribute>
       <layout class="QVBoxLayout" name="overviewLayout">
        <item>
         <widget class="QLabel" name="statsLabel">
          <property name="text">
           <string>尚未解析数据</string>
          </property>
         </widget>
        </item>
        <item>
         <spacer name="verticalSpacer">
          <property name="orientation">
           <enum>Qt::Vertical</enum>
          </property>
          <property name="sizeHint" stdset="0">
           <size>
            <width>20</width>
            <height>40</height>
           </size>
          </property>
         </spacer>
        </item>
       </layout>
      </widget>
      <widget class="QWidget" name="tagsTab">
       <attribute name="title">
        <string>标签分布</string>
       </attribute>
       <layout class="QVBoxLayout" name="tagsLayout">
        <item>
         <widget class="QTableWidget" name="tagTable"/>
        </item>
       </layout>
      </widget>
     </widget>
    </item>
   </layout>
  </widget>
  <widget class="QStatusBar" name="statusbar"/>
 </widget>
 <resources/>
 <connections/>
</ui>
```

- [ ] **Step 2: 创建 src/app/parseworker.h**

```cpp
#pragma once

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace osm {
class OsmData;
}

class ParseWorker : public QObject
{
    Q_OBJECT
public:
    explicit ParseWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void finished(std::shared_ptr<osm::OsmData> data, double elapsedMs);
    void failed(const QString &message);

private:
    QString m_path;
    std::atomic_bool m_cancel{false};
};
```

- [ ] **Step 3: 创建 src/app/parseworker.cpp**

```cpp
#include "parseworker.h"
#include "model/osmdata.h"
#include "parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>

ParseWorker::ParseWorker(QObject *parent)
    : QObject(parent)
{
}

void ParseWorker::setSourceFile(const QString &path)
{
    m_path = path;
}

void ParseWorker::run()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit failed(tr("无法打开文件: %1").arg(file.errorString()));
        return;
    }
    auto parser = osm::OsmParser::createForPath(m_path);
    if (!parser) {
        emit failed(tr("不支持的文件格式（仅支持 .osm XML 文件）"));
        return;
    }
    auto data = std::make_shared<osm::OsmData>();
    QString error;
    QElapsedTimer timer;
    timer.start();
    const bool ok = parser->parse(file, *data, &error,
                                  [this](double p) { emit progressChanged(int(p * 100.0)); },
                                  &m_cancel);
    if (!ok) {
        emit failed(error.isEmpty() ? tr("解析失败") : error);
        return;
    }
    emit finished(std::move(data), timer.elapsed());
}

void ParseWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
```

- [ ] **Step 4: 重写 src/app/mainwindow.h**

```cpp
#pragma once

#include <QMainWindow>

#include <memory>

QT_BEGIN_NAMESPACE
namespace Ui {
class MainWindow;
}
QT_END_NAMESPACE

namespace osm {
class OsmData;
}

class ParseWorker;
class QThread;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void onBrowseClicked();
    void onParseClicked();
    void onCancelClicked();
    void onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs);
    void onParseFailed(const QString &message);

private:
    void setUiEnabled(bool enabled);

    Ui::MainWindow *ui;
    QThread *m_thread = nullptr;
    ParseWorker *m_worker = nullptr;
    std::shared_ptr<osm::OsmData> m_data;
};
```

- [ ] **Step 5: 重写 src/app/mainwindow.cpp**

```cpp
#include "mainwindow.h"
#include "ui_mainwindow.h"

#include "model/osmdata.h"
#include "parseworker.h"
#include "stats/osmstats.h"

#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QMessageBox>
#include <QTableWidgetItem>
#include <QThread>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    connect(ui->browseButton, &QPushButton::clicked, this, &MainWindow::onBrowseClicked);
    connect(ui->parseButton, &QPushButton::clicked, this, &MainWindow::onParseClicked);
    connect(ui->cancelButton, &QPushButton::clicked, this, &MainWindow::onCancelClicked);

    ui->tagTable->setColumnCount(2);
    ui->tagTable->setHorizontalHeaderLabels({tr("标签键"), tr("出现次数")});
    ui->tagTable->horizontalHeader()->setStretchLastSection(true);
    ui->tagTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
}

MainWindow::~MainWindow()
{
    if (m_thread && m_thread->isRunning()) {
        if (m_worker)
            QMetaObject::invokeMethod(m_worker, "cancel", Qt::QueuedConnection);
        m_thread->quit();
        m_thread->wait();
    }
    delete m_worker; // 兜底释放（正常流程中已置 nullptr）
    delete ui;
}

void MainWindow::onBrowseClicked()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("选择 OSM 文件"),
                                                      QString(), tr("OSM 文件 (*.osm)"));
    if (!path.isEmpty())
        ui->fileEdit->setText(path);
}

void MainWindow::onParseClicked()
{
    const QString path = ui->fileEdit->text();
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("OSM 工作台"), tr("请先选择有效的 OSM 文件"));
        return;
    }

    setUiEnabled(false);
    ui->progressBar->setValue(0);
    ui->progressBar->setVisible(true);

    m_worker = new ParseWorker;
    m_worker->setSourceFile(path);
    m_thread = new QThread(this);
    m_worker->moveToThread(m_thread);
    connect(m_thread, &QThread::started, m_worker, &ParseWorker::run);
    connect(m_worker, &ParseWorker::progressChanged, ui->progressBar, &QProgressBar::setValue);
    connect(m_worker, &ParseWorker::finished, this, &MainWindow::onParseFinished);
    connect(m_worker, &ParseWorker::failed, this, &MainWindow::onParseFailed);
    // worker 在线程退出后由 onParseFinished/onParseFailed/析构函数显式 delete
    m_thread->start();
}

void MainWindow::onCancelClicked()
{
    if (m_worker)
        QMetaObject::invokeMethod(m_worker, "cancel", Qt::QueuedConnection);
}

void MainWindow::onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs)
{
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    m_thread->deleteLater();
    m_thread = nullptr;

    m_data = std::move(data);
    setUiEnabled(true);
    ui->progressBar->setVisible(false);

    const osm::OsmStats stats = osm::computeStats(*m_data);
    ui->statsLabel->setText(tr("节点数: %1\n路径数: %2\n关系数: %3\n解析耗时: %4 ms")
                                .arg(stats.nodeCount)
                                .arg(stats.wayCount)
                                .arg(stats.relationCount)
                                .arg(elapsedMs, 0, 'f', 0));

    const int top = qMin(20, stats.tagKeyCounts.size());
    ui->tagTable->setRowCount(top);
    for (int i = 0; i < top; ++i) {
        ui->tagTable->setItem(i, 0, new QTableWidgetItem(stats.tagKeyCounts[i].key));
        ui->tagTable->setItem(i, 1, new QTableWidgetItem(QString::number(stats.tagKeyCounts[i].count)));
    }
    statusBar()->showMessage(tr("解析完成"), 5000);
}

void MainWindow::onParseFailed(const QString &message)
{
    m_thread->quit();
    m_thread->wait();
    delete m_worker;
    m_worker = nullptr;
    m_thread->deleteLater();
    m_thread = nullptr;

    setUiEnabled(true);
    ui->progressBar->setVisible(false);
    QMessageBox::critical(this, tr("解析失败"), message);
}

void MainWindow::setUiEnabled(bool enabled)
{
    ui->browseButton->setEnabled(enabled);
    ui->parseButton->setEnabled(enabled);
    ui->fileEdit->setEnabled(enabled);
    ui->cancelButton->setEnabled(!enabled);
}
```

- [ ] **Step 6: 更新 src/app/main.cpp 与 src/app/CMakeLists.txt**

`src/app/main.cpp` 在 `MainWindow w;` 之前加入类型注册（跨线程 queued 信号需要）：

```cpp
#include "mainwindow.h"
#include "model/osmdata.h"

#include <QApplication>
#include <QLocale>
#include <QTranslator>

int main(int argc, char *argv[])
{
    QApplication a(argc, argv);

    qRegisterMetaType<std::shared_ptr<osm::OsmData>>("std::shared_ptr<osm::OsmData>");

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = "osm_workbench_" + QLocale(locale).name();
        if (translator.load(":/i18n/" + baseName)) {
            a.installTranslator(&translator);
            break;
        }
    }
    MainWindow w;
    w.show();
    return a.exec();
}
```

`src/app/CMakeLists.txt` 目标源文件列表变为：

```cmake
qt_add_executable(osm_workbench WIN32 MACOSX_BUNDLE
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    parseworker.cpp
    parseworker.h
)
target_link_libraries(osm_workbench PRIVATE osm_core Qt6::Widgets)
qt_add_translations(osm_workbench TS_FILES ${CMAKE_SOURCE_DIR}/resources/osm_workbench_zh_CN.ts)
```

- [ ] **Step 7: 构建并跑全部测试（回归）**

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 编译零错误，全部测试 PASS。

- [ ] **Step 8: 手工验证 GUI（清单）**

1. 启动 `build/osm_workbench.exe`
2. 浏览选择 `data/sample/sample.osm`，点"解析"
3. 概览页显示：节点数 4、路径数 1、关系数 1、解析耗时
4. 标签分布页表格 5 行，首行 highway: 3，按键降序
5. 选一个不存在/损坏的 .osm 文件解析 → 弹出错误对话框，UI 恢复可用
6. （可选）用真实城市大文件解析，进度条前进、"取消"能中断并恢复 UI

- [ ] **Step 9: Commit**

```bash
git add src/app
git commit -m "feat: add GUI parse flow with background thread, progress and stats view"
```

---

### Task 8: README、.gitignore 与交付文档

**Files:**
- Create: `README.md`, `docs/design/osm-parser-design.md`, `docs/reports/parser-test-report.md`
- Modify: `.gitignore`（追加 OSM 数据规则）

**Interfaces:**
- Consumes: 全部已实现代码与 CLI 固定输出格式
- Produces: 任务产出物中的文档部分（设计文档、测试报告）；此后第一阶段完成

- [ ] **Step 1: .gitignore 追加**

```gitignore
# OSM 数据与中间格式
*.osmx
/data/*
!/data/sample/
```

- [ ] **Step 2: 创建 README.md**

内容要求（中文）：
- 项目简介：OSM 数据导入与处理工具（第一阶段：解析器），技术栈 Qt6/C++17/CMake
- 目录结构树 + 后续子系统约定位置表（照抄 spec 第 3 节）
- 构建步骤：`cmake -S . -B build`、`cmake --build build`、`ctest --test-dir build --output-on-failure`；Qt Creator 打开 CMakeLists.txt 亦可
- CLI 用法与示例（照抄 Task 6 用法）
- 中间格式 .osmx 简介（magic/version/分段布局，指向设计文档）
- 数据来源说明：Geofabrik 城市提取（https://download.geofabrik.de/asia/china.html），大文件不入 git

- [ ] **Step 3: 创建 docs/design/osm-parser-design.md（解析器设计文档 = 任务产出物）**

内容要求（中文，以实际代码为准，引用具体文件路径）：
1. **概述**：目标、范围（XML 已实现 / PBF 预留接口后置）
2. **数据结构**：Node/Way/Relation/OsmData 定义（`src/core/model/`）；.osmx 格式规范——magic "OSMX"(4B) + version(quint32=1, LittleEndian) + 分段（header → nodes → ways → relations），每段计数 + 元素流，QDataStream Qt_6_5 版本；JSON 调试格式结构
3. **解析流程**：XmlOsmParser 基于 QXmlStreamReader 流式状态机（Context 切换、tag/nd/member 归集、EndElement 入库）；进度 = characterOffset/文件大小；取消 = atomic_bool 轮询；错误 = 行/列定位
4. **性能分析**：
   - 时间复杂度 O(n)（单遍流式，每元素常数次 hash 插入）
   - 内存估算：OsmData 全内存驻留；单节点 ≈ QHash 桶/键 16-24B + Node 结构（id 8B + lat/lon 16B + QVector<Tag> 头部 24B + 每标签 2×QString，UTF-16 字符串）≈ 100-200B/节点（含标签）；千万节点 ≈ 1.5-3 GB，百万节点 ≈ 150-300 MB
   - 优化方向（后置）：紧凑数组存储（SoA）、索引延迟构建、PBF 增量分块
5. **实测数据**：指向 `docs/reports/parser-test-report.md`

- [ ] **Step 4: 创建 docs/reports/parser-test-report.md（测试报告模板 + 实测步骤）**

文档骨架（中文）：
- 测试环境表（OS/CPU/内存/Qt 版本/编译器——从 `osm_cli --version` 与系统信息填写）
- 数据来源表（下载地址、文件大小、数据范围）
- 测试命令：`build/osm_cli.exe <城市文件.osm> --stats`
- 结果表：文件大小 / 解析时间（处理耗时）/ 峰值内存 / 节点数 / 路径数 / 关系数
- 分析：耗时与内存是否符合设计估算

- [ ] **Step 5: 城市级数据实测（真实数据，填入报告）**

1. 从 Geofabrik 下载一个城市级提取（如 https://download.geofabrik.de/asia/china.html 中某省份或城市 .osm.pbf 转出的 .osm，或直接下载 .osm 版本）
2. 运行 `build/osm_cli.exe <文件> --stats`，把完整输出粘贴进 `docs/reports/parser-test-report.md` 结果表
3. 若暂无数据可下载，在报告中注明"待实测"，先提交模板——后续拿到数据再补
4. 该步骤数据不入 git

- [ ] **Step 6: 最终全量验证**

Run: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`
Expected: 全部测试 PASS；`git status` 无意外文件（build/ 与 *.osmx 被忽略）。

- [ ] **Step 7: Commit**

```bash
git add README.md .gitignore docs/design docs/reports
git commit -m "docs: add readme, parser design doc and test report"
```

---

## 完成标准（Definition of Done）

- `ctest` 全绿：tst_model、tst_xmlparser、tst_io、tst_stats、cli_stats_smoke
- `osm_cli` 对样例数据输出固定格式统计（节点 4 / 路径 1 / 关系 1，highway: 3）
- GUI 能完成 选择→解析→统计展示 全流程，大文件解析不冻结 UI、可取消
- 交付物齐备：源代码（src/core）、两个可运行程序、设计文档（docs/design/）、测试报告（docs/reports/，城市数据实测后填写）
- 每任务独立提交，`git log` 呈现 8 个渐进提交
