// ============================================================================
// ui/dialogs/newtabledialog.h —— 在数据库里新建表格（仿 QGIS「新建表格」）
//
// 职责：表名 + 可选几何列（类型 / SRID / 列名）+ 属性列；确定时调用
//       core::createTable()，失败留在对话框里显示数据库原文。
// 设计：几何类型选「无几何」即建普通属性表；SRID 默认 4326，与 OSM 主框架
//       一致，用户不用改就能直接导入地图。
// ============================================================================

#pragma once

#include "databasetable.h"

#include <QtWidgets/QDialog>

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;
QT_END_NAMESPACE

namespace app {

class NewTableDialog : public QDialog
{
    Q_OBJECT

public:
    explicit NewTableDialog(const DatabaseTable &target, QWidget *parent = nullptr);

signals:
    /** 建表成功，Browser 需要重新枚举目录。 */
    void schemaChanged();

private:
    void addFieldRow(const QString &name = QString(), const QString &type = QStringLiteral("文本"));
    void createTable();
    QStringList fieldNames() const;
    QString lastError() const { return mError; }

    DatabaseTable mTarget;
    QLineEdit *mNameEdit = nullptr;
    QComboBox *mGeometryCombo = nullptr;
    QSpinBox *mSridSpin = nullptr;
    QLineEdit *mGeometryColumnEdit = nullptr;
    QTableWidget *mFields = nullptr;
    QLabel *mStatus = nullptr;
    QPushButton *mCreate = nullptr;
    QString mError;
};

} // namespace app
