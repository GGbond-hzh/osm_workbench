// ============================================================================
// databaseconnectdialog.h —— 打开工程前解锁数据库连接
// 所属：src/app/ui/dialogs（osm_workbench 可执行目标）
//
// 作用：工程文件只存连接参数、不存密码（明文 JSON 里放密码等于把库交出去），
//       因此打开含数据库图层的工程时，必须先让用户补齐密码。本对话框按连接
//       列出所需的密码输入框，点「打开工程」后由外部校验（真连一次库），
//       校验不通过就停在对话框里，工程不会被打开。
// 思路：
//   · 对话框只负责收密码与校验结果的展示，不认识 PostgreSQL：真正连库的
//     验证回调由 MainWindow 注入（它可以顺带给出「密码错误 / 库不存在」这类
//     具体原因），对话框本身不依赖 core 的 Provider。
//   · 同一台库上有多张表时只出现一个输入框（按 key 去重），避免让用户把同一
//     个密码敲三遍。
// 调用：MainWindow::openProject()。
// ============================================================================

#pragma once

#include <QDialog>
#include <QString>
#include <QVector>

#include <functional>

QT_BEGIN_NAMESPACE
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;
QT_END_NAMESPACE

namespace app {

/** 一条待解锁的数据库连接（同一连接下的多张表合并成一条）。 */
struct DatabaseConnectionPrompt
{
    QString key;        ///< 去重键：provider|host|port|database|user
    QString title;      ///< 形如 "postgresql://localhost:5432/osm_test"
    QString detail;     ///< 用户名、受影响的图层等补充说明
    QString password;   ///< 用户输入的结果
};

class DatabaseConnectDialog : public QDialog
{
    Q_OBJECT

public:
    /**
     * @param projectName 工程文件名（只用于提示文案，可为空）
     */
    explicit DatabaseConnectDialog(const QString &projectName, QWidget *parent = nullptr);

    /** 追加一条需要密码的连接；key 相同不会重复添加。 */
    void addConnection(const DatabaseConnectionPrompt &prompt);

    /** 按添加顺序返回（含用户输入的密码）。 */
    QVector<DatabaseConnectionPrompt> connections() const;

    /**
     * 校验回调：返回空字符串表示通过，否则返回要展示给用户的中文原因。
     * 由调用方注入，真正去连库；验证期间按钮与输入框会被禁用。
     */
    using Validator = std::function<QString(const QVector<DatabaseConnectionPrompt> &)>;
    void setValidator(Validator validator);

    void accept() override;

private:
    struct Row
    {
        DatabaseConnectionPrompt prompt;
        QLineEdit *edit = nullptr;
    };

    void setBusy(bool busy);

    QVector<Row> m_rows;
    QVBoxLayout *m_rowsLayout = nullptr;
    QLabel *m_hint = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_openButton = nullptr;
    Validator mValidator;
};

} // namespace app
