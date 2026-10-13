// ============================================================================
// tagcountmodel.h —— 标签分布 Top20 的两列表格模型 TagCountModel
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：向 QTableView 提供「标签键 / 出现次数」两列数据，同时保留 key/count
//       两个自定义角色（供委托与将来的图表复用）。
// 思路：数据量固定为 Top20 的小列表，setRows() 用 begin/endResetModel 整体
//       替换即可，无需增量插入/删除的复杂通知。列数、表头与 DisplayRole 必须
//       显式实现——基类默认只有 1 列且不处理 DisplayRole，直接挂 QTableView
//       会得到一列空白。
// 调用：AppController 持有并通过 tagModel 属性暴露；TagDistributionDock 作为
//       QTableView 的数据源。
// ============================================================================

#pragma once

#include <QAbstractTableModel>
#include <QPair>
#include <QString>

// 标签分布模型：两列（0=标签键，1=出现次数），行序按次数降序
class TagCountModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    enum Roles {
        KeyRole = Qt::UserRole + 1,
        CountRole
    };
    enum Column {
        KeyColumn = 0,
        CountColumn = 1,
        ColumnCount
    };

    explicit TagCountModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRows(const QList<QPair<QString, qint64>> &rows);
    // 值最大的那一行的次数（模型已按降序排列，即第 0 行）；空表返回 0。
    // 供 TagBarDelegate 做条形长度归一。
    qint64 maxCount() const;

private:
    QList<QPair<QString, qint64>> m_rows;
};
