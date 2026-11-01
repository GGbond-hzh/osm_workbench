// ============================================================================
// osmjsonexporter.cpp —— JSON 流式写出实现（JsonStream + 手写转义）
// 所属：src/core/io（osm_core 静态库）
//
// 作用：按 nodes → ways → relations 顺序输出紧凑 JSON；负责字符串转义、
//       数字格式化（qint64 / double 'g' 15 位）、标签数组序列化。
// 思路：JsonStream 以 256 KB 缓冲分块直写，用 QVector<bool> 栈管理各层
//       容器的逗号状态（nextElement() 决定是否补逗号）；每 1000 个元素检查
//       取消、每 10000 个元素回调进度，结束补报 1.0。
// 调用：CLI（--json）与 ExportWorker（.json 输出）调用 write()。
// ============================================================================

#include "io/format/osmjsonexporter.h"
#include "data/osm/osmdata.h"

#include <QIODevice>
#include <QDateTime>

namespace osm::io {

namespace {

// JSON 字符串转义：处理 \" \\ 与控制字符。
// 实现：QString 先转 UTF-8 再逐字节扫描——多字节 UTF-8 序列（≥0x80）
// 与 ASCII 转义集不相交，可直接透传，无需按码点解析。
void appendJsonString(QByteArray &out, const QString &s)
{
    out.append('"');
    const QByteArray utf8 = s.toUtf8();
    for (const char c : utf8) {
        const uchar u = uchar(c);
        switch (u) {
        case '"': out.append("\\\""); break;
        case '\\': out.append("\\\\"); break;
        case '\b': out.append("\\b"); break;
        case '\f': out.append("\\f"); break;
        case '\n': out.append("\\n"); break;
        case '\r': out.append("\\r"); break;
        case '\t': out.append("\\t"); break;
        default:
            if (u < 0x20)
                out.append("\\u" + QByteArray::number(u, 16).rightJustified(4, '0'));
            else
                out.append(c);
        }
    }
    out.append('"');
}

// 最小 JSON 流式写出器：按需分块刷盘（256KB），不构建整棵 DOM。
// 逗号约定：调用方在每个容器元素前调用 nextElement()（数组元素、对象键均算元素），
// beginObject/beginArray/key/value 本身不输出逗号。
class JsonStream
{
public:
    explicit JsonStream(QIODevice &dev)
        : m_dev(dev)
    {
    }

    // 容器元素间的分隔符：首个元素无逗号，其后补 ","
    bool nextElement()
    {
        if (m_firstStack.isEmpty())
            return true;
        if (m_firstStack.last()) {
            m_firstStack.last() = false;
            return true;
        }
        return put(",");
    }

    bool beginObject()
    {
        m_firstStack.append(true);
        return put("{");
    }

    bool endObject()
    {
        m_firstStack.removeLast();
        return put("}");
    }

    bool beginArray()
    {
        m_firstStack.append(true);
        return put("[");
    }

    bool endArray()
    {
        m_firstStack.removeLast();
        return put("]");
    }

    bool key(const char *k)
    {
        QByteArray b;
        b.append('"');
        b.append(k);
        b.append("\":");
        return put(b);
    }

    bool value(const QString &s)
    {
        QByteArray b;
        appendJsonString(b, s);
        return put(b);
    }

    bool value(qint64 n)
    {
        return put(QByteArray::number(n));
    }

    bool value(double d)
    {
        // 'g' 15 位有效数字保证双精度无损往返，且自动去除末尾零
        return put(QByteArray::number(d, 'g', 15));
    }

    bool flush()
    {
        if (m_buffer.isEmpty())
            return true;
        const bool ok = m_dev.write(m_buffer) == m_buffer.size();
        m_buffer.clear();
        return ok;
    }

private:
    bool put(const QByteArray &bytes)
    {
        m_buffer.append(bytes);
        if (m_buffer.size() >= 256 * 1024)
            return flush();
        return true;
    }

    QIODevice &m_dev;
    QByteArray m_buffer;
    QVector<bool> m_firstStack; // 每层容器是否尚未写过元素
};

// 统一的失败出口：写入错误原因并返回 false
bool fail(QString *error, const QString &msg)
{
    if (error)
        *error = msg;
    return false;
}

} // namespace

bool OsmJsonExporter::write(QIODevice &out, const OsmData &data, QString *error,
                            std::function<void(double)> progress, std::atomic_bool *cancel)
{
    // 启动前取消检查
    if (cancel && cancel->load(std::memory_order_relaxed))
        return fail(error, QStringLiteral("JSON 导出已取消"));

    JsonStream js(out);
    const qint64 total = qint64(data.nodes.size()) + data.ways.size() + data.relations.size();
    qint64 done = 0;
    // 每写一个元素后调用：节流上报进度（每 1 万元素或最后一个），并检查取消
    const auto report = [&]() -> bool {
        ++done;
        if (cancel && done % 1000 == 0 && cancel->load(std::memory_order_relaxed))
            return fail(error, QStringLiteral("JSON 导出已取消"));
        if (progress && total > 0 && (done % 10000 == 0 || done == total))
            progress(double(done) / double(total));
        return true;
    };
    // 注意：调用点在 key("tags") 之后，value 前不允许逗号，因此这里不加 nextElement
    const auto writeTags = [&js](const QVector<Tag> &tags) -> bool {
        if (!js.beginArray())
            return false;
        for (const Tag &t : tags) {
            // 数组元素之间需要 nextElement（逗号）
            if (!js.nextElement() || !js.beginObject())
                return false;
            if (!js.nextElement() || !js.key("k") || !js.value(t.key))
                return false;
            if (!js.nextElement() || !js.key("v") || !js.value(t.value))
                return false;
            if (!js.endObject())
                return false;
        }
        return js.endArray();
    };

    if (!js.beginObject())
        return fail(error, QStringLiteral("JSON 写入失败"));

    if (!js.nextElement() || !js.key("source_file") || !js.value(data.sourceFile))
        return fail(error, QStringLiteral("JSON 写入失败"));

    // nodes 段
    if (!js.nextElement() || !js.key("nodes") || !js.beginArray())
        return fail(error, QStringLiteral("JSON 写入失败"));
    for (auto it = data.nodes.cbegin(); it != data.nodes.cend(); ++it) {
        const Node &n = it.value();
        if (!js.nextElement() || !js.beginObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("id") || !js.value(n.id))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("lat") || !js.value(n.lat))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("lon") || !js.value(n.lon))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (n.timestampMs != kUnknownTimestamp && (!js.nextElement() || !js.key("timestamp")
            || !js.value(QDateTime::fromMSecsSinceEpoch(n.timestampMs, Qt::UTC).toString(Qt::ISODateWithMs))))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("tags") || !writeTags(n.tags))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.endObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!report())
            return false;
    }
    if (!js.endArray())
        return fail(error, QStringLiteral("JSON 写入失败"));

    // ways 段
    if (!js.nextElement() || !js.key("ways") || !js.beginArray())
        return fail(error, QStringLiteral("JSON 写入失败"));
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        const Way &w = it.value();
        if (!js.nextElement() || !js.beginObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("id") || !js.value(w.id))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("nds") || !js.beginArray())
            return fail(error, QStringLiteral("JSON 写入失败"));
        for (const qint64 ref : w.nodeIds) {
            if (!js.nextElement() || !js.value(ref))
                return fail(error, QStringLiteral("JSON 写入失败"));
        }
        if (!js.endArray())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (w.timestampMs != kUnknownTimestamp && (!js.nextElement() || !js.key("timestamp")
            || !js.value(QDateTime::fromMSecsSinceEpoch(w.timestampMs, Qt::UTC).toString(Qt::ISODateWithMs))))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("tags") || !writeTags(w.tags))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.endObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!report())
            return false;
    }
    if (!js.endArray())
        return fail(error, QStringLiteral("JSON 写入失败"));

    // relations 段
    if (!js.nextElement() || !js.key("relations") || !js.beginArray())
        return fail(error, QStringLiteral("JSON 写入失败"));
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        const Relation &r = it.value();
        if (!js.nextElement() || !js.beginObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("id") || !js.value(r.id))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("members") || !js.beginArray())
            return fail(error, QStringLiteral("JSON 写入失败"));
        for (const RelationMember &m : r.members) {
            if (!js.nextElement() || !js.beginObject())
                return fail(error, QStringLiteral("JSON 写入失败"));
            // 枚举转字符串，保持 JSON 可读性
            const char *type = "node";
            if (m.type == RelationMember::Type::Way)
                type = "way";
            else if (m.type == RelationMember::Type::Relation)
                type = "relation";
            if (!js.nextElement() || !js.key("type") || !js.value(QString::fromLatin1(type)))
                return fail(error, QStringLiteral("JSON 写入失败"));
            if (!js.nextElement() || !js.key("ref") || !js.value(m.ref))
                return fail(error, QStringLiteral("JSON 写入失败"));
            if (!js.nextElement() || !js.key("role") || !js.value(m.role))
                return fail(error, QStringLiteral("JSON 写入失败"));
            if (!js.endObject())
                return fail(error, QStringLiteral("JSON 写入失败"));
        }
        if (!js.endArray())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (r.timestampMs != kUnknownTimestamp && (!js.nextElement() || !js.key("timestamp")
            || !js.value(QDateTime::fromMSecsSinceEpoch(r.timestampMs, Qt::UTC).toString(Qt::ISODateWithMs))))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.nextElement() || !js.key("tags") || !writeTags(r.tags))
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!js.endObject())
            return fail(error, QStringLiteral("JSON 写入失败"));
        if (!report())
            return false;
    }
    if (!js.endArray())
        return fail(error, QStringLiteral("JSON 写入失败"));

    if (!js.endObject() || !js.flush())
        return fail(error, QStringLiteral("JSON 写入失败"));

    // 结束显式补报 1.0（接口契约：进度必达 1.0）
    if (progress && total > 0)
        progress(1.0);
    return true;
}

} // namespace osm::io
