// ============================================================================
// topologyissuemodel.cpp —— 拓扑问题清单表格模型的实现
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：按问题类型给出列定义与单元格内容；为整行提供 tooltip（报告里的说明
//       文字）与前景色（待确认的悬挂边弱化显示）。
// 思路：列集合用 switch 分支写死而不是配置表——三个类型各只有三到五列，配置表
//       反而更难读。前景色走 ForegroundRole，不写自定义委托：委托要多一份
//       paint() 重写与主题刷新接线，而 ForegroundRole 由视图在每次重绘时重新
//       取值，主题切换后视图重绘即自动生效（TopologyDock 已接好 themeChanged）。
// 调用：TopologyDock 装配视图；行数据经 issueAt() 取原条目。
// ============================================================================

#include "topologyissuemodel.h"

#include "ui/thememanager.h"

#include <QStringList>

namespace app {

namespace {

// 悬挂边的列
enum DanglingColumn {
    DanglingWayId = 0,
    DanglingEndNodes,
    DanglingLon,
    DanglingLat,
    DanglingVerdict,
    DanglingColumnCount,
};

// 孤立节点的列
enum IsolatedColumn {
    IsolatedNodeId = 0,
    IsolatedLon,
    IsolatedLat,
    IsolatedDetail,
    IsolatedColumnCount,
};

// 重复节点的列。同组其余节点可能是一长串 id，所以排在最后（视图把它撑成
// 吃掉剩余宽度的那一列，超长时省略号收尾，完整值在行的 tooltip 里）。
// 不放「节点数」列：它由其余节点列表 + 1 直接得到，占掉的 48 像素不如让给
// 变量长的 id 列表；组内节点数在行的 tooltip 与 CSV 里都有。
enum DuplicateColumn {
    DuplicateGroupId = 0,
    DuplicateLon,
    DuplicateLat,
    DuplicateMembers,
    DuplicateColumnCount,
};

QString joinIds(const QVector<qint64> &ids)
{
    QStringList parts;
    parts.reserve(ids.size());
    for (qint64 id : ids)
        parts << QString::number(id);
    return parts.join(QStringLiteral(", "));
}

// 坐标按 6 位小数显示（约 0.1 m），与 OSM 自身的精度一致。再多的位数既超出
// 数据本身的意义，也把左侧定宽的坐标列撑爆。CSV 里写的是完整双精度值。
QString formatCoordinate(double value)
{
    return QString::number(value, 'f', 6);
}

} // namespace

TopologyIssueModel::TopologyIssueModel(osm::qa::IssueType type, QObject *parent)
    : QAbstractTableModel(parent)
    , m_type(type)
{
}

void TopologyIssueModel::setReport(const osm::qa::TopologyReport *report)
{
    beginResetModel();
    m_report = report;
    endResetModel();
}

const osm::qa::TopologyIssue *TopologyIssueModel::issueAt(int row) const
{
    if (!m_report || row < 0)
        return nullptr;
    const QVector<osm::qa::TopologyIssue> &issues = m_report->issues(m_type);
    if (row >= issues.size())
        return nullptr;
    return &issues.at(row);
}

int TopologyIssueModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid() || !m_report)
        return 0;
    return int(m_report->issues(m_type).size());
}

int TopologyIssueModel::columnCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    switch (m_type) {
    case osm::qa::IssueType::DanglingEdge:
        return DanglingColumnCount;
    case osm::qa::IssueType::IsolatedNode:
        return IsolatedColumnCount;
    case osm::qa::IssueType::DuplicateNode:
        return DuplicateColumnCount;
    }
    return 0;
}

QVariant TopologyIssueModel::data(const QModelIndex &index, int role) const
{
    const osm::qa::TopologyIssue *issue = issueAt(index.row());
    if (!issue)
        return {};

    if (role == ConfirmedRole)
        return issue->confirmed;
    if (role == PendingRole)
        return m_type == osm::qa::IssueType::DanglingEdge && !issue->confirmed;
    if (role == Qt::ToolTipRole) {
        // 孤立节点的说明列为了塞进窄列只有六个字，悬停时补上完整判据与 id
        if (m_type == osm::qa::IssueType::IsolatedNode)
            return tr("节点 %1：既未被任何路径或关系引用，也没有任何标签").arg(issue->id);
        return issue->detail;
    }

    if (role == Qt::ForegroundRole) {
        // 「待确认」是合法尽头路的常见形态，不该和真断链同样醒目
        if (m_type == osm::qa::IssueType::DanglingEdge && !issue->confirmed)
            return ThemeManager::instance().theme().text3;
        return {};
    }

    if (role == Qt::TextAlignmentRole) {
        switch (m_type) {
        case osm::qa::IssueType::DanglingEdge:
            return int(DanglingLon <= index.column() && index.column() <= DanglingLat
                           ? (Qt::AlignRight | Qt::AlignVCenter)
                           : (Qt::AlignLeft | Qt::AlignVCenter));
        case osm::qa::IssueType::IsolatedNode:
            return int(IsolatedLon <= index.column() && index.column() <= IsolatedLat
                           ? (Qt::AlignRight | Qt::AlignVCenter)
                           : (Qt::AlignLeft | Qt::AlignVCenter));
        case osm::qa::IssueType::DuplicateNode:
            return int(DuplicateLon <= index.column() && index.column() <= DuplicateLat
                           ? (Qt::AlignRight | Qt::AlignVCenter)
                           : (Qt::AlignLeft | Qt::AlignVCenter));
        }
        return {};
    }

    if (role != Qt::DisplayRole)
        return {};

    switch (m_type) {
    case osm::qa::IssueType::DanglingEdge:
        switch (index.column()) {
        case DanglingWayId:
            return issue->id;
        case DanglingEndNodes:
            return joinIds(issue->relatedIds);
        case DanglingLon:
            return formatCoordinate(issue->lon);
        case DanglingLat:
            return formatCoordinate(issue->lat);
        case DanglingVerdict:
            // 两字短词：判定列只有约 57 逻辑像素，「确认断链 / 待确认」会省略成
            // 「待确…」。完整说法在表头 tooltip、行 tooltip 与 CSV 里。
            return issue->confirmed ? tr("确认") : tr("疑似");
        default:
            return {};
        }
    case osm::qa::IssueType::IsolatedNode:
        switch (index.column()) {
        case IsolatedNodeId:
            return issue->id;
        case IsolatedLon:
            return formatCoordinate(issue->lon);
        case IsolatedLat:
            return formatCoordinate(issue->lat);
        case IsolatedDetail:
            return issue->detail;
        default:
            return {};
        }
    case osm::qa::IssueType::DuplicateNode:
        switch (index.column()) {
        case DuplicateGroupId:
            return issue->id;
        case DuplicateLon:
            return formatCoordinate(issue->lon);
        case DuplicateLat:
            return formatCoordinate(issue->lat);
        case DuplicateMembers:
            return joinIds(issue->relatedIds);
        default:
            return {};
        }
    }
    return {};
}

QVariant TopologyIssueModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation != Qt::Horizontal)
        return {};

    // 列宽受限，表头都用短词，完整说法挂 tooltip，免得「端点」「判定」这类
    // 缩写离开上下文就没人看得懂
    if (role == Qt::ToolTipRole) {
        switch (m_type) {
        case osm::qa::IssueType::DanglingEdge:
            switch (section) {
            case DanglingWayId:
                return tr("路径 ID");
            case DanglingEndNodes:
                return tr("悬挂端点：该路径上只被引用一次的节点");
            case DanglingLon:
            case DanglingLat:
                return tr("报告位置（第一个悬挂端点）");
            case DanglingVerdict:
                return tr("确认 = 附近有其他道路却未接上；待确认 = 附近无路，可能是合法尽头路");
            default:
                break;
            }
            break;
        case osm::qa::IssueType::IsolatedNode:
            switch (section) {
            case IsolatedNodeId:
                return tr("节点 ID");
            case IsolatedLon:
            case IsolatedLat:
                return tr("节点坐标");
            case IsolatedDetail:
                // 单元格里只有「无路径引用、无标签」九个字，完整判据放这里
                return tr("该节点未被任何路径或关系引用，且自身没有任何标签");
            default:
                break;
            }
            break;
        case osm::qa::IssueType::DuplicateNode:
            switch (section) {
            case DuplicateGroupId:
                return tr("组代表 ID：同组中 id 最小的节点");
            case DuplicateLon:
            case DuplicateLat:
                return tr("组代表坐标");
            case DuplicateMembers:
                return tr("同组其余节点 id");
            default:
                break;
            }
            break;
        }
        return {};
    }

    if (role != Qt::DisplayRole)
        return {};

    switch (m_type) {
    case osm::qa::IssueType::DanglingEdge:
        switch (section) {
        case DanglingWayId:
            return tr("路径 ID");
        case DanglingEndNodes:
            return tr("端点");
        case DanglingLon:
            return tr("经度");
        case DanglingLat:
            return tr("纬度");
        case DanglingVerdict:
            return tr("判定");
        default:
            return {};
        }
    case osm::qa::IssueType::IsolatedNode:
        switch (section) {
        case IsolatedNodeId:
            return tr("节点 ID");
        case IsolatedLon:
            return tr("经度");
        case IsolatedLat:
            return tr("纬度");
        case IsolatedDetail:
            return tr("说明");
        default:
            return {};
        }
    case osm::qa::IssueType::DuplicateNode:
        switch (section) {
        case DuplicateGroupId:
            // 列窄，表头用短词：完整说法（组代表/同组其余节点）在行的 tooltip 里
            return tr("代表 ID");
        case DuplicateLon:
            return tr("经度");
        case DuplicateLat:
            return tr("纬度");
        case DuplicateMembers:
            return tr("同组其余节点");
        default:
            return {};
        }
    }
    return {};
}

} // namespace app
