// ============================================================================
// tagcountmodel.h —— 标签分布 Top20 的列表模型 TagCountModel
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：QAbstractListModel 子类，向 QML 暴露 key/count 两个角色。
// 思路：数据量固定为 Top20 的小列表，setRows() 用 begin/endResetModel
//       整体替换即可，无需增量插入/删除的复杂通知。
// 调用：AppController 持有并通过 tagModel 属性暴露；TagsPage.qml 作为
//       ListView 的数据源。
// ============================================================================

#pragma once

#include <QAbstractListModel>
#include <QPair>
#include <QString>

// 标签分布列表模型：供 QML ListView 显示 "标签键 / 出现次数" 两列表格
class TagCountModel : public QAbstractListModel
{
    Q_OBJECT
public:
    enum Roles {
        KeyRole = Qt::UserRole + 1,
        CountRole
    };

    explicit TagCountModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setRows(const QList<QPair<QString, qint64>> &rows);

private:
    QList<QPair<QString, qint64>> m_rows;
};
