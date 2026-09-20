#include "cleaner/osmcleaner.h"
#include "model/osmdata.h"

#include <QList>
#include <QSet>
#include <QStringList>

#include <algorithm>

namespace osm::cleaner {

namespace {

// ---------- 通用工具 ----------

// 两个节点是否位于同一坐标（精确相等，不引入容差）。
// 任一节点不存在时返回 false——悬空引用交由 DanglingReferences 规则处理。
bool samePosition(const OsmData &data, qint64 lhs, qint64 rhs)
{
    const auto left = data.nodes.constFind(lhs);
    const auto right = data.nodes.constFind(rhs);
    if (left == data.nodes.constEnd() || right == data.nodes.constEnd())
        return false;
    return left->lat == right->lat && left->lon == right->lon;
}

// 标签指纹：按 key 升序排列后做长度前缀编码，保证不同标签集合不会碰撞
QString tagsSignature(const QVector<Tag> &tags)
{
    QStringList parts;
    parts.reserve(tags.size());
    for (const Tag &t : tags)
        parts.append(t.key + QLatin1Char('=') + t.value);
    std::sort(parts.begin(), parts.end());

    QString signature;
    for (const QString &part : parts)
        signature += QString::number(part.size()) + QLatin1Char(':') + part;
    return signature;
}

// 坐标的精确文本表示（17 位有效数字可无损往返 double）
QString coordinateKey(double value)
{
    return QString::number(value, 'g', 17);
}

// ---------- 规则 1：坐标越界 ----------

void removeInvalidCoordinates(OsmData &data, CleanReport &report)
{
    for (auto it = data.nodes.begin(); it != data.nodes.end();) {
        const Node &node = it.value();
        // 写成"不满足区间"而非"越界"，可同时捕获 NaN
        const bool latValid = node.lat >= -90.0 && node.lat <= 90.0;
        const bool lonValid = node.lon >= -180.0 && node.lon <= 180.0;
        if (!latValid || !lonValid) {
            it = data.nodes.erase(it);
            ++report.nodesRemoved;
        } else {
            ++it;
        }
    }
}

// ---------- 规则 2：悬空引用 ----------

// 执行一轮引用清理；返回是否发生了任何改动
bool removeDanglingReferencesOnce(OsmData &data, CleanReport &report)
{
    bool changed = false;

    for (auto it = data.ways.begin(); it != data.ways.end();) {
        Way &way = it.value();

        const int before = way.nodeIds.size();
        QVector<qint64> keptRefs;
        keptRefs.reserve(before);
        for (const qint64 ref : way.nodeIds) {
            if (data.nodes.contains(ref))
                keptRefs.append(ref);
        }
        if (keptRefs.size() != before) {
            report.nodeRefsRemoved += before - keptRefs.size();
            way.nodeIds = std::move(keptRefs);
            changed = true;
        }

        // 级联：有效节点不足 2 个的 way 无法构成几何
        if (way.nodeIds.size() < 2) {
            it = data.ways.erase(it);
            ++report.waysRemoved;
            changed = true;
        } else {
            ++it;
        }
    }

    for (auto it = data.relations.begin(); it != data.relations.end();) {
        Relation &relation = it.value();

        const int before = relation.members.size();
        QVector<RelationMember> keptMembers;
        keptMembers.reserve(before);
        for (const RelationMember &member : relation.members) {
            bool exists = false;
            switch (member.type) {
            case RelationMember::Type::Node:
                exists = data.nodes.contains(member.ref);
                break;
            case RelationMember::Type::Way:
                exists = data.ways.contains(member.ref);
                break;
            case RelationMember::Type::Relation:
                exists = data.relations.contains(member.ref);
                break;
            }
            if (exists)
                keptMembers.append(member);
        }
        if (keptMembers.size() != before) {
            report.membersRemoved += before - keptMembers.size();
            relation.members = std::move(keptMembers);
            changed = true;
        }

        // 级联：成员被清空的关系已无意义
        if (relation.members.isEmpty()) {
            it = data.relations.erase(it);
            ++report.relationsRemoved;
            changed = true;
        } else {
            ++it;
        }
    }

    return changed;
}

void removeDanglingReferences(OsmData &data, CleanReport &report)
{
    // relation 可以引用 relation，且 QHash 迭代顺序不定——被引用的关系可能在本轮
    // 之后才被删除，因此需要迭代到不动点。上限仅作为防御，正常数据深度远小于此。
    constexpr int kMaxPasses = 64;
    for (int pass = 0; pass < kMaxPasses; ++pass) {
        if (!removeDanglingReferencesOnce(data, report))
            break;
    }
}

// ---------- 规则 3：标签清理 ----------

void cleanupTags(OsmData &data, CleanReport &report)
{
    const auto process = [&report](QVector<Tag> &tags) {
        QVector<Tag> kept;
        kept.reserve(tags.size());
        QSet<QString> seenKeys;
        for (Tag &tag : tags) {
            tag.key = tag.key.trimmed();
            tag.value = tag.value.trimmed();
            if (tag.key.isEmpty()) { // 空 key 无意义（空 value 保留）
                ++report.tagsRemoved;
                continue;
            }
            if (seenKeys.contains(tag.key)) { // 同 key 去重，保留首个
                ++report.tagsRemoved;
                continue;
            }
            seenKeys.insert(tag.key);
            kept.append(tag);
        }
        tags = std::move(kept);
    };

    for (auto it = data.nodes.begin(); it != data.nodes.end(); ++it)
        process(it.value().tags);
    for (auto it = data.ways.begin(); it != data.ways.end(); ++it)
        process(it.value().tags);
    for (auto it = data.relations.begin(); it != data.relations.end(); ++it)
        process(it.value().tags);
}

// ---------- 规则 9：标签脏值 ----------

bool hasDirtyValue(const QString &value)
{
    if (value.size() > kMaxTagValueLength)
        return true;
    for (const QChar &ch : value) {
        if (ch.unicode() >= 0x20)
            continue;
        // 制表/换行属于合法的多行文本，其余控制字符视为脏值
        if (ch == QLatin1Char('\t') || ch == QLatin1Char('\n') || ch == QLatin1Char('\r'))
            continue;
        return true;
    }
    return false;
}

void removeDirtyTagValues(OsmData &data, CleanReport &report)
{
    const auto process = [&report](QVector<Tag> &tags) {
        QVector<Tag> kept;
        kept.reserve(tags.size());
        for (const Tag &tag : tags) {
            if (hasDirtyValue(tag.value)) {
                ++report.tagsRemoved;
                continue;
            }
            kept.append(tag);
        }
        tags = std::move(kept);
    };

    for (auto it = data.nodes.begin(); it != data.nodes.end(); ++it)
        process(it.value().tags);
    for (auto it = data.ways.begin(); it != data.ways.end(); ++it)
        process(it.value().tags);
    for (auto it = data.relations.begin(); it != data.relations.end(); ++it)
        process(it.value().tags);
}

// ---------- 规则 5：Way 连续重复节点 ----------

void removeDuplicateWayNodes(OsmData &data, CleanReport &report)
{
    for (auto it = data.ways.begin(); it != data.ways.end(); ++it) {
        Way &way = it.value();
        if (way.nodeIds.size() < 2)
            continue;

        // 与上一个"已保留"节点比较，可把连续重复压缩成一个
        QVector<qint64> kept;
        kept.reserve(way.nodeIds.size());
        kept.append(way.nodeIds.first());
        for (int i = 1; i < way.nodeIds.size(); ++i) {
            if (samePosition(data, kept.last(), way.nodeIds[i])) {
                ++report.nodeRefsRemoved;
                continue;
            }
            kept.append(way.nodeIds[i]);
        }
        way.nodeIds = std::move(kept);
    }
}

// ---------- 规则 6：零长度 Way ----------

void removeZeroLengthWays(OsmData &data, CleanReport &report)
{
    for (auto it = data.ways.begin(); it != data.ways.end();) {
        const Way &way = it.value();

        // 只处理至少有两个节点的 way；少于两个节点的情形属于 DanglingReferences 的职责
        bool allSamePosition = way.nodeIds.size() >= 2;
        if (allSamePosition) {
            const auto first = data.nodes.constFind(way.nodeIds.first());
            if (first == data.nodes.constEnd()) {
                allSamePosition = false; // 首节点悬空，交给 DanglingReferences
            } else {
                for (int i = 1; i < way.nodeIds.size(); ++i) {
                    if (!samePosition(data, way.nodeIds.first(), way.nodeIds[i])) {
                        allSamePosition = false;
                        break;
                    }
                }
            }
        }

        if (allSamePosition) {
            it = data.ways.erase(it);
            ++report.waysRemoved;
        } else {
            ++it;
        }
    }
}

// ---------- 规则 7：完全重复要素去重 ----------

// 节点：坐标 + 标签完全相同即视为重复（后两者前置规则已保证标签可比）
void deduplicateNodes(OsmData &data, CleanReport &report)
{
    QHash<QString, qint64> survivors; // 指纹 -> 保留的 id
    QHash<qint64, qint64> remap;      // 被删 id -> 保留 id

    // QHash 迭代顺序随机，先按 id 升序处理以保证"保留最小 id"的确定性
    QList<qint64> ids = data.nodes.keys();
    std::sort(ids.begin(), ids.end());

    for (const qint64 id : ids) {
        const Node &node = data.nodes.value(id);
        const QString signature = QStringLiteral("N|") + coordinateKey(node.lat) + QLatin1Char('|')
                                  + coordinateKey(node.lon) + QLatin1Char('|')
                                  + tagsSignature(node.tags);
        const auto survivor = survivors.constFind(signature);
        if (survivor == survivors.constEnd())
            survivors.insert(signature, id);
        else
            remap.insert(id, survivor.value());
    }

    if (remap.isEmpty())
        return;

    for (auto it = remap.cbegin(); it != remap.cend(); ++it) {
        data.nodes.remove(it.key());
        ++report.nodesRemoved;
    }

    // 重映射引用，使 way/relation 指向幸存的节点
    for (auto it = data.ways.begin(); it != data.ways.end(); ++it) {
        for (qint64 &ref : it.value().nodeIds) {
            const auto replacement = remap.constFind(ref);
            if (replacement != remap.constEnd())
                ref = replacement.value();
        }
    }
    for (auto it = data.relations.begin(); it != data.relations.end(); ++it) {
        for (RelationMember &member : it.value().members) {
            if (member.type != RelationMember::Type::Node)
                continue;
            const auto replacement = remap.constFind(member.ref);
            if (replacement != remap.constEnd())
                member.ref = replacement.value();
        }
    }
}

void deduplicateWays(OsmData &data, CleanReport &report)
{
    QHash<QString, qint64> survivors;
    QHash<qint64, qint64> remap;

    QList<qint64> ids = data.ways.keys();
    std::sort(ids.begin(), ids.end());

    for (const qint64 id : ids) {
        const Way &way = data.ways.value(id);
        QString signature = QStringLiteral("W|");
        for (const qint64 ref : way.nodeIds)
            signature += QString::number(ref) + QLatin1Char(',');
        signature += QLatin1Char('|') + tagsSignature(way.tags);

        const auto survivor = survivors.constFind(signature);
        if (survivor == survivors.constEnd())
            survivors.insert(signature, id);
        else
            remap.insert(id, survivor.value());
    }

    if (remap.isEmpty())
        return;

    for (auto it = remap.cbegin(); it != remap.cend(); ++it) {
        data.ways.remove(it.key());
        ++report.waysRemoved;
    }

    for (auto it = data.relations.begin(); it != data.relations.end(); ++it) {
        for (RelationMember &member : it.value().members) {
            if (member.type != RelationMember::Type::Way)
                continue;
            const auto replacement = remap.constFind(member.ref);
            if (replacement != remap.constEnd())
                member.ref = replacement.value();
        }
    }
}

void deduplicateRelations(OsmData &data, CleanReport &report)
{
    QHash<QString, qint64> survivors;

    QList<qint64> ids = data.relations.keys();
    std::sort(ids.begin(), ids.end());

    QList<qint64> duplicates;
    for (const qint64 id : ids) {
        const Relation &relation = data.relations.value(id);
        QString signature = QStringLiteral("R|");
        for (const RelationMember &member : relation.members) {
            signature += QString::number(static_cast<qint32>(member.type)) + QLatin1Char(':')
                         + QString::number(member.ref) + QLatin1Char(':')
                         + QString::number(member.role.size()) + QLatin1Char(':') + member.role
                         + QLatin1Char(',');
        }
        signature += QLatin1Char('|') + tagsSignature(relation.tags);

        if (survivors.contains(signature))
            duplicates.append(id);
        else
            survivors.insert(signature, id);
    }

    // 关系之间不存在被本规则重映射的引用（重复关系本身被删除即可）
    for (const qint64 id : duplicates) {
        data.relations.remove(id);
        ++report.relationsRemoved;
    }
}

void deduplicateElements(OsmData &data, CleanReport &report)
{
    // 顺序不可颠倒：先合并节点，way 的引用重映射后才可能暴露重复的 way
    deduplicateNodes(data, report);
    deduplicateWays(data, report);
    deduplicateRelations(data, report);
}

// ---------- 规则 8：Multipolygon 校验 ----------

bool isMultipolygon(const Relation &relation)
{
    for (const Tag &tag : relation.tags) {
        if (tag.key == QLatin1String("type") && tag.value == QLatin1String("multipolygon"))
            return true;
    }
    return false;
}

// 环闭合判定：至少 4 个节点引用（A-B-C-A）且首尾节点坐标相同
bool isClosedRing(const OsmData &data, const Way &way)
{
    if (way.nodeIds.size() < 4)
        return false;
    return samePosition(data, way.nodeIds.first(), way.nodeIds.last());
}

void removeInvalidMultipolygons(OsmData &data, CleanReport &report)
{
    for (auto it = data.relations.begin(); it != data.relations.end();) {
        const Relation &relation = it.value();
        if (!isMultipolygon(relation)) {
            ++it;
            continue;
        }

        bool valid = !relation.members.isEmpty();
        for (const RelationMember &member : relation.members) {
            if (member.type != RelationMember::Type::Way) {
                valid = false;
                break;
            }
            if (member.role != QLatin1String("outer") && member.role != QLatin1String("inner")) {
                valid = false;
                break;
            }
            const auto way = data.ways.constFind(member.ref);
            if (way == data.ways.constEnd() || !isClosedRing(data, way.value())) {
                valid = false;
                break;
            }
        }

        if (valid) {
            ++it;
        } else {
            it = data.relations.erase(it);
            ++report.relationsRemoved;
        }
    }
}

// ---------- 规则 4：孤立节点 ----------

void removeOrphanNodes(OsmData &data, CleanReport &report)
{
    QSet<qint64> referenced;
    for (auto it = data.ways.cbegin(); it != data.ways.cend(); ++it) {
        for (const qint64 ref : it.value().nodeIds)
            referenced.insert(ref);
    }
    for (auto it = data.relations.cbegin(); it != data.relations.cend(); ++it) {
        for (const RelationMember &member : it.value().members) {
            if (member.type == RelationMember::Type::Node)
                referenced.insert(member.ref);
        }
    }

    for (auto it = data.nodes.begin(); it != data.nodes.end();) {
        const Node &node = it.value();
        if (!referenced.contains(node.id) && node.tags.isEmpty()) {
            it = data.nodes.erase(it);
            ++report.nodesRemoved;
        } else {
            ++it;
        }
    }
}

} // namespace

CleanReport clean(OsmData &data, Rules rules)
{
    CleanReport report;

    // 顺序即依赖：越界坐标先出局，标签清理须早于去重（去重按干净标签比对），
    // 孤立节点依赖最终引用集，故排最后。
    if (rules.testFlag(Rule::InvalidCoordinates))
        removeInvalidCoordinates(data, report);
    if (rules.testFlag(Rule::DanglingReferences))
        removeDanglingReferences(data, report);
    if (rules.testFlag(Rule::TagCleanup))
        cleanupTags(data, report);
    if (rules.testFlag(Rule::DirtyTagValues))
        removeDirtyTagValues(data, report);
    if (rules.testFlag(Rule::DuplicateWayNodes))
        removeDuplicateWayNodes(data, report);
    if (rules.testFlag(Rule::ZeroLengthWays))
        removeZeroLengthWays(data, report);
    if (rules.testFlag(Rule::DuplicateElements))
        deduplicateElements(data, report);
    if (rules.testFlag(Rule::Multipolygon))
        removeInvalidMultipolygons(data, report);
    // 去重与校验的级联删除可能产生新的悬空引用，再收一次
    if (rules.testFlag(Rule::DanglingReferences))
        removeDanglingReferences(data, report);
    if (rules.testFlag(Rule::OrphanNodes))
        removeOrphanNodes(data, report);

    return report;
}

} // namespace osm::cleaner
