// ============================================================================
// topologyissuemodel.h —— 拓扑问题清单的表格模型
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：把 qa::TopologyReport 里的一类问题明细（悬挂边 / 孤立节点 / 重复节点）
//       适配成 QTableView 能吃的表格：列集合随问题类型变化，行的前景色随
//       「确认断链 / 待确认」区分强弱。
// 思路：不复制明细。报告归 AppController 所有，本模型只持有它的裸指针并按行
//       取值——三类明细在省级数据下合计可达数万条，再整份拷一份进界面层没有
//       任何意义。生命周期上，报告总在下一次解析或换文件时被控制器丢弃，而那时
//       MainWindow 必然先调用 dock 的刷新/清空，因此指针在使用期内始终有效。
//       表头与列语义按类型分支：悬挂边关心「哪个端点断了」，重复节点关心「组里
//       有谁」，孤立节点只有坐标——用同一套列去套三类问题只会互相别扭。
// 调用：TopologyDock 装配三个视图；双击行→取 issueAt(row) 得到坐标与 id。
// ============================================================================

#pragma once

#include "algo/qa/topologycheck.h"

#include <QAbstractTableModel>

namespace app {

class TopologyIssueModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Roles {
        // 悬挂边：该条问题是否判为确认断链（true）/ 待确认（false）
        ConfirmedRole = Qt::UserRole + 1,
        // 该行是否属于「待确认」这类需要弱化的行
        PendingRole,
    };

    explicit TopologyIssueModel(osm::qa::IssueType type, QObject *parent = nullptr);

    // report 为 nullptr 表示暂无结果（空表）。指针不归本模型所有。
    void setReport(const osm::qa::TopologyReport *report);
    osm::qa::IssueType issueType() const { return m_type; }

    // 行对应的原始问题条目；越界返回 nullptr
    const osm::qa::TopologyIssue *issueAt(int row) const;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;

private:
    const osm::qa::TopologyReport *m_report = nullptr;
    osm::qa::IssueType m_type;
};

} // namespace app
