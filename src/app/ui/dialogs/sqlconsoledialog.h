// ============================================================================
// ui/dialogs/sqlconsoledialog.h —— 数据库 SQL 控制台（仿 QGIS DB Manager）
//
// 职责：对当前数据库执行任意 SQL，查询结果显示在前 1000 行；
//       DDL/DML 成功后通知 Browser 刷新目录。
// 线程：语句在 GUI 线程同步执行（连接超时 5 s、结果上限 1000 行）；
//       极慢的查询会阻塞界面，这是本轮明确接受的范围（见设计文档）。
// ============================================================================

#pragma once

#include "databasetable.h"
#include "io/provider/SqlSession.h"

#include <QtWidgets/QDialog>

QT_BEGIN_NAMESPACE
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
QT_END_NAMESPACE

namespace app {

class SqlConsoleDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SqlConsoleDialog(const DatabaseTable &target, QWidget *parent = nullptr);

    /** 执行编辑框里的脚本；供测试与按钮共用（失败不弹模态框）。 */
    bool runScript();

signals:
    /** 执行过非查询语句（DDL/DML），Browser 需要重新枚举目录。 */
    void schemaChanged();

private:
    void showResults(const QVector<core::SqlResultSet> &results);
    void updateStatus(const QString &text, bool error);

    DatabaseTable mTarget;
    QPlainTextEdit *mEditor = nullptr;
    QTableWidget *mResults = nullptr;
    QLabel *mStatus = nullptr;
    QPushButton *mRun = nullptr;
};

} // namespace app
