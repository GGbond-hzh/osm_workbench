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
