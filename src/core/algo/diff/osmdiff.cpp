#include "osmdiff.h"

#include <QCoreApplication>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace osm::diff {
namespace {

QString tr(const char *message)
{
    return QCoreApplication::translate("OsmDiff", message);
}

bool validPosition(const Node &node)
{
    return std::abs(node.lon) <= 180.0 && std::abs(node.lat) <= 90.0;
}

bool sameTags(const QVector<Tag> &before, const QVector<Tag> &after)
{
    const auto equal = [](const Tag &a, const Tag &b) {
        return a.key == b.key && a.value == b.value;
    };
    if (before.size() != after.size())
        return false;
    if (std::equal(before.begin(), before.end(), after.begin(), equal))
        return true;
    auto a = before;
    auto b = after;
    const auto less = [](const Tag &x, const Tag &y) {
        return x.key == y.key ? x.value < y.value : x.key < y.key;
    };
    std::sort(a.begin(), a.end(), less);
    std::sort(b.begin(), b.end(), less);
    return std::equal(a.cbegin(), a.cend(), b.cbegin(), equal);
}

template<class T>
const T *find(const QHash<qint64, T> &elements, qint64 id)
{
    const auto it = elements.constFind(id);
    return it == elements.cend() ? nullptr : &it.value();
}

template<class T, class Compare>
bool scan(const QHash<qint64, T> &oldElements, const QHash<qint64, T> &newElements,
          bool matchLocalIds, const std::function<bool()> &step, Compare &&compare)
{
    for (auto it = oldElements.cbegin(); it != oldElements.cend(); ++it) {
        if (!step())
            return false;
        const auto *newElement = it.key() > 0 || matchLocalIds ? find(newElements, it.key()) : nullptr;
        if (!compare(&it.value(), newElement))
            return false;
    }
    for (auto it = newElements.cbegin(); it != newElements.cend(); ++it) {
        if (!step())
            return false;
        if ((it.key() > 0 || matchLocalIds) && oldElements.contains(it.key()))
            continue;
        if (!compare(nullptr, &it.value()))
            return false;
    }
    return true;
}

ChangeKind kind(bool before, bool after)
{
    return before ? (after ? ChangeKind::Modified : ChangeKind::Removed) : ChangeKind::Added;
}

void append(Report &report, ElementType type, qint64 id, ChangeKind kind, Reasons reasons)
{
    if (kind == ChangeKind::Modified && !reasons)
        return;
    const Change change{type, id, kind, reasons};
    report.changes.append(change);
    switch (kind) {
    case ChangeKind::Added: ++report.added; break;
    case ChangeKind::Removed: ++report.removed; break;
    case ChangeKind::Modified:
        ++report.modified;
        if (change.directlyModified())
            ++report.directlyModified;
        else
            ++report.affectedOnly;
        break;
    }
}

Reasons wayImpact(const Way &a, const Way &b, const OsmData &before, const OsmData &after,
                  const QHash<qint64, Reasons> &nodeImpacts)
{
    Reasons result;
    if (a.nodeIds == b.nodeIds) {
        for (qint64 id : a.nodeIds)
            result |= nodeImpacts.value(id);
        return result;
    }

    // Paths can have identical traces after replacing node IDs or reversing
    // their order. Their ordered references are still a direct change.
    bool forward = a.nodeIds.size() == b.nodeIds.size();
    bool reverse = forward;
    bool oldComplete = true;
    bool newComplete = true;
    for (qsizetype i = 0; i < a.nodeIds.size(); ++i) {
        const auto *x = find(before.nodes, a.nodeIds.at(i));
        oldComplete &= x != nullptr;
        if (forward) {
            const auto *y = find(after.nodes, b.nodeIds.at(i));
            forward = x && y && samePosition(*x, *y);
        }
        if (reverse) {
            const auto *y = find(after.nodes, b.nodeIds.at(b.nodeIds.size() - 1 - i));
            reverse = x && y && samePosition(*x, *y);
        }
    }
    for (qint64 id : b.nodeIds)
        newComplete &= after.nodes.contains(id);
    if (!oldComplete || !newComplete)
        return Reason::ReferenceAvailability;
    if (!forward && !reverse)
        result |= Reason::ReferencedGeometry;
    return result;
}

} // namespace

bool samePosition(const Node &a, const Node &b)
{
    constexpr double nanodegrees = 1e9;
    return std::round(a.lon * nanodegrees) == std::round(b.lon * nanodegrees)
        && std::round(a.lat * nanodegrees) == std::round(b.lat * nanodegrees);
}

bool Change::directlyModified() const
{
    return reasons.testAnyFlags(Reason::Tags | Reason::Coordinates | Reason::References);
}

Report compare(const OsmData &before, const OsmData &after, bool matchLocalIds,
               const std::atomic_bool *cancel, std::function<void(double)> progress)
{
    Report report;
    if (before.summaryOnly || after.summaryOnly || before.retainElement || after.retainElement) {
        report.error = tr("数据对比需要两个完整的文件快照。");
        return report;
    }
    const qsizetype total = before.nodes.size() + after.nodes.size()
        + before.ways.size() + after.ways.size() + before.relations.size() + after.relations.size();
    qsizetype completed = 0;
    const auto stopped = [&] { return cancel && cancel->load(std::memory_order_relaxed); };
    const auto step = [&] {
        if (((++completed) & 4095) == 0 && progress)
            progress(double(completed) / double(total));
        return !stopped();
    };
    QHash<qint64, Reasons> nodeImpacts;
    QHash<qint64, Reasons> wayImpacts;
    const auto node = [&](const Node *a, const Node *b) {
        if ((a && !validPosition(*a)) || (b && !validPosition(*b))) {
            report.error = tr("节点 %1 的坐标无效或超出经纬度范围。请输入 WGS84 快照。").arg(a ? a->id : b->id);
            return false;
        }
        const qint64 id = a ? a->id : b->id;
        Reasons reasons;
        if (!a || !b) {
            nodeImpacts.insert(id, Reason::ReferenceAvailability);
        } else {
            if (!sameTags(a->tags, b->tags))
                reasons |= Reason::Tags;
            if (!samePosition(*a, *b)) {
                reasons |= Reason::Coordinates;
                nodeImpacts.insert(id, Reason::ReferencedGeometry);
            }
        }
        append(report, ElementType::Node, id, kind(a, b), reasons);
        return true;
    };
    const auto way = [&](const Way *a, const Way *b) {
        const qint64 id = a ? a->id : b->id;
        Reasons reasons;
        if (!a || !b) {
            wayImpacts.insert(id, Reason::ReferenceAvailability);
        } else {
            if (!sameTags(a->tags, b->tags))
                reasons |= Reason::Tags;
            if (a->nodeIds != b->nodeIds || (!matchLocalIds && std::any_of(
                    a->nodeIds.cbegin(), a->nodeIds.cend(), [](qint64 ref) { return ref < 0; })))
                reasons |= Reason::References;
            const Reasons impact = wayImpact(*a, *b, before, after, nodeImpacts);
            reasons |= impact;
            if (impact)
                wayImpacts.insert(id, impact);
        }
        append(report, ElementType::Way, id, kind(a, b), reasons);
        return true;
    };
    QHash<qint64, Reasons> relationChanges;
    QMultiHash<qint64, qint64> parents;
    QVector<qint64> affectedRelations;
    const auto relation = [&](const Relation *a, const Relation *b) {
        const qint64 id = a ? a->id : b->id;
        if (!a || !b) {
            append(report, ElementType::Relation, id, kind(a, b), {});
            if (id > 0 || matchLocalIds)
                affectedRelations.append(id);
            return true;
        }

        Reasons reasons;
        if (!sameTags(a->tags, b->tags))
            reasons |= Reason::Tags;
        const auto sameMember = [matchLocalIds](const RelationMember &x, const RelationMember &y) {
            return x.type == y.type && x.ref == y.ref && x.role == y.role
                && (x.ref > 0 || matchLocalIds);
        };
        const bool changedMembers = a->members.size() != b->members.size()
            || !std::equal(a->members.cbegin(), a->members.cend(), b->members.cbegin(), sameMember);
        if (changedMembers)
            reasons |= Reason::References;

        const auto inspect = [&](const QVector<RelationMember> &members) {
            for (const auto &member : members) {
                if (stopped())
                    return false;
                if (member.type == ElementType::Node)
                    reasons |= nodeImpacts.value(member.ref);
                else if (member.type == ElementType::Way)
                    reasons |= wayImpacts.value(member.ref);
                else if (member.ref != id && (member.ref > 0 || matchLocalIds))
                    parents.insert(member.ref, id);
            }
            return true;
        };
        if (!inspect(a->members) || (changedMembers && !inspect(b->members)))
            return false;

        if (reasons)
            relationChanges.insert(id, reasons);
        if (reasons.testAnyFlags(Reason::References | Reason::ReferencedGeometry
                                | Reason::ReferenceAvailability))
            affectedRelations.append(id);
        return true;
    };

    if (stopped() || !scan(before.nodes, after.nodes, matchLocalIds, step, node)
        || !scan(before.ways, after.ways, matchLocalIds, step, way)
        || !scan(before.relations, after.relations, matchLocalIds, step, relation)) {
        Report failed;
        failed.cancelled = stopped();
        failed.error = std::move(report.error);
        return failed;
    }

    // Propagate only reference/geometry impact. A tag-only edit does not make
    // every ancestor change, and each relation is expanded once even in cycles.
    QSet<qint64> propagated;
    for (qsizetype i = 0; i < affectedRelations.size(); ++i) {
        if (stopped())
            break;
        const auto child = affectedRelations.at(i);
        if (propagated.contains(child))
            continue;
        propagated.insert(child);
        const auto limit = parents.cend();
        for (auto it = parents.constFind(child); it != limit && it.key() == child; ++it) {
            auto &reasons = relationChanges[it.value()];
            if (!reasons.testFlag(Reason::NestedMemberImpact)) {
                reasons |= Reason::NestedMemberImpact;
                affectedRelations.append(it.value());
            }
        }
    }
    for (auto it = relationChanges.cbegin(); it != relationChanges.cend() && !stopped(); ++it)
        append(report, ElementType::Relation, it.key(), ChangeKind::Modified, it.value());
    if (stopped()) {
        Report cancelled;
        cancelled.cancelled = true;
        return cancelled;
    }

    std::sort(report.changes.begin(), report.changes.end(), [](const Change &a, const Change &b) {
        if (a.kind != b.kind)
            return a.kind < b.kind;
        if (a.type != b.type)
            return a.type < b.type;
        return a.id < b.id;
    });
    if (stopped()) {
        Report cancelled;
        cancelled.cancelled = true;
        return cancelled;
    }
    if (progress)
        progress(1);
    return report;
}

} // namespace osm::diff
