#include "io/format/osmxmlwriter.h"

#include "data/osm/osmdata.h"

#include <QByteArray>
#include <QIODevice>
#include <QVector>

#include <algorithm>

namespace osm {
namespace io {
namespace {

constexpr qsizetype kBufferLimit = 256 * 1024;

void appendEscaped(QByteArray &out, const QString &text)
{
    const QByteArray utf8 = text.toUtf8();
    for (const char c : utf8) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\'': out += "&apos;"; break;
        case '\n': out += "&#10;"; break;
        case '\r': out += "&#13;"; break;
        case '\t': out += "&#9;"; break;
        default: out += c; break;
        }
    }
}

void appendNumber(QByteArray &out, double value)
{
    out += QByteArray::number(value, 'f', 8);
}

template <class Hash>
QVector<qint64> sortedKeys(const Hash &hash)
{
    QVector<qint64> keys;
    keys.reserve(hash.size());
    for (auto it = hash.cbegin(); it != hash.cend(); ++it)
        keys.append(it.key());
    std::sort(keys.begin(), keys.end());
    return keys;
}

const char *memberTypeName(RelationMember::Type type)
{
    switch (type) {
    case RelationMember::Type::Node: return "node";
    case RelationMember::Type::Way: return "way";
    case RelationMember::Type::Relation: return "relation";
    }
    return "node";
}

} // namespace

bool OsmXmlWriter::write(QIODevice &out, const OsmData &data, QString *error,
                         std::function<void(double)> progress, std::atomic_bool *cancel)
{
    if (error) error->clear();
    const qint64 total = qint64(data.nodes.size()) + qint64(data.ways.size())
                         + qint64(data.relations.size());
    qint64 done = 0;
    double lastProgress = -1.0;
    bool ok = true;
    QByteArray buffer;
    buffer.reserve(kBufferLimit);

    const auto report = [&] {
        if (!progress) return;
        const double value = total > 0 ? double(done) / double(total) : 1.0;
        if (done == total || value - lastProgress >= 0.01) {
            lastProgress = value;
            progress(std::clamp(value, 0.0, 1.0));
        }
    };
    const auto cancelled = [cancel] {
        return cancel && cancel->load(std::memory_order_relaxed);
    };
    const auto write = [&](const QByteArray &bytes) {
        if (!ok) return false;
        buffer += bytes;
        if (buffer.size() >= kBufferLimit) {
            if (out.write(buffer) != buffer.size()) {
                if (error) *error = QStringLiteral("写入输出流失败");
                ok = false;
                return false;
            }
            buffer.clear();
        }
        return true;
    };
    const auto appendTags = [&](QByteArray &line, const QVector<Tag> &tags, const char *indent) {
        for (const auto &tag : tags) {
            line += indent;
            line += "<tag k=\"";
            appendEscaped(line, tag.key);
            line += "\" v=\"";
            appendEscaped(line, tag.value);
            line += "\"/>\n";
        }
    };

    if (!write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
               "<osm version=\"0.6\" generator=\"osm_workbench\">\n"))
        return false;

    for (const qint64 id : sortedKeys(data.nodes)) {
        if (cancelled()) {
            if (error) *error = QStringLiteral("导出已取消");
            return false;
        }
        const auto &node = data.nodes[id];
        QByteArray line = "  <node id=\"";
        line += QByteArray::number(id);
        line += "\" lat=\"";
        appendNumber(line, node.lat);
        line += "\" lon=\"";
        appendNumber(line, node.lon);
        line += "\"";
        if (node.tags.isEmpty()) {
            line += "/>\n";
            ok = write(line);
        } else {
            line += ">\n";
            appendTags(line, node.tags, "    ");
            line += "  </node>\n";
            ok = write(line);
        }
        ++done;
        report();
        if (!ok) return false;
    }
    for (const qint64 id : sortedKeys(data.ways)) {
        if (cancelled()) {
            if (error) *error = QStringLiteral("导出已取消");
            return false;
        }
        const auto &way = data.ways[id];
        QByteArray line = "  <way id=\"";
        line += QByteArray::number(id);
        line += "\">\n";
        for (const qint64 ref : way.nodeIds) {
            line += "    <nd ref=\"";
            line += QByteArray::number(ref);
            line += "\"/>\n";
        }
        appendTags(line, way.tags, "    ");
        line += "  </way>\n";
        if (!write(line)) return false;
        ++done;
        report();
    }
    for (const qint64 id : sortedKeys(data.relations)) {
        if (cancelled()) {
            if (error) *error = QStringLiteral("导出已取消");
            return false;
        }
        const auto &relation = data.relations[id];
        QByteArray line = "  <relation id=\"";
        line += QByteArray::number(id);
        line += "\">\n";
        for (const auto &member : relation.members) {
            line += "    <member type=\"";
            line += memberTypeName(member.type);
            line += "\" ref=\"";
            line += QByteArray::number(member.ref);
            line += "\" role=\"";
            appendEscaped(line, member.role);
            line += "\"/>\n";
        }
        appendTags(line, relation.tags, "    ");
        line += "  </relation>\n";
        if (!write(line)) return false;
        ++done;
        report();
    }
    if (!write("</osm>\n")) return false;
    if (!buffer.isEmpty() && out.write(buffer) != buffer.size()) {
        if (error) *error = QStringLiteral("写入输出流失败");
        return false;
    }
    if (progress) progress(1.0);
    return true;
}

} // namespace io
} // namespace osm
