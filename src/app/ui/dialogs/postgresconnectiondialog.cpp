#include "ui/dialogs/postgresconnectiondialog.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

namespace app {

PostgresConnectionDialog::PostgresConnectionDialog(
    const BrowserSettings &settings, const PostgresConnectionProfile *existing, QWidget *parent)
    : QDialog(parent)
    , mSettings(&settings)
    , mExistingId(existing ? existing->id : QString())
{
    setWindowTitle(existing ? tr("编辑 PostgreSQL 连接") : tr("新建 PostgreSQL 连接"));
    setModal(true);

    mNameEdit = new QLineEdit(this);
    mNameEdit->setObjectName(QStringLiteral("ConnectionNameEdit"));
    mNameEdit->setPlaceholderText(tr("留空自动生成 user@host:port/db"));

    mHostEdit = new QLineEdit(this);
    mHostEdit->setObjectName(QStringLiteral("HostEdit"));
    mHostEdit->setText(QStringLiteral("localhost"));

    mPortSpin = new QSpinBox(this);
    mPortSpin->setObjectName(QStringLiteral("PortSpin"));
    mPortSpin->setRange(1, 65535);
    mPortSpin->setValue(5432);

    mDatabaseEdit = new QLineEdit(this);
    mDatabaseEdit->setObjectName(QStringLiteral("DatabaseEdit"));

    mUserEdit = new QLineEdit(this);
    mUserEdit->setObjectName(QStringLiteral("UserEdit"));

    mPasswordEdit = new QLineEdit(this);
    mPasswordEdit->setObjectName(QStringLiteral("PasswordEdit"));
    mPasswordEdit->setEchoMode(QLineEdit::Password);
    mPasswordEdit->setPlaceholderText(
        existing ? tr("留空则沿用本次运行已保存的密码") : tr("必填"));

    if (existing) {
        mNameEdit->setText(existing->name);
        mHostEdit->setText(existing->host);
        mPortSpin->setValue(existing->port);
        mDatabaseEdit->setText(existing->database);
        mUserEdit->setText(existing->userName);
    }

    auto *form = new QFormLayout;
    form->addRow(tr("连接名称"), mNameEdit);
    form->addRow(tr("主机"), mHostEdit);
    form->addRow(tr("端口"), mPortSpin);
    form->addRow(tr("数据库"), mDatabaseEdit);
    form->addRow(tr("用户名"), mUserEdit);
    form->addRow(tr("密码"), mPasswordEdit);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &PostgresConnectionDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(buttons);
    resize(460, sizeHint().height());
}

PostgresConnectionProfile PostgresConnectionDialog::profile() const
{
    return mProfile;
}

QString PostgresConnectionDialog::password() const
{
    return mPasswordEdit->text();
}

QString PostgresConnectionDialog::suggestedName() const
{
    const QString base = QStringLiteral("%1@%2:%3/%4")
                             .arg(mUserEdit->text().trimmed(), mHostEdit->text().trimmed())
                             .arg(mPortSpin->value())
                             .arg(mDatabaseEdit->text().trimmed());
    if (!mSettings || !mSettings->hasPostgresProfileName(base, mExistingId))
        return base;

    for (int suffix = 2; ; ++suffix) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(base).arg(suffix);
        if (!mSettings->hasPostgresProfileName(candidate, mExistingId))
            return candidate;
    }
}

bool PostgresConnectionDialog::buildProfile(PostgresConnectionProfile *profile,
                                            QString *error) const
{
    if (error)
        error->clear();
    if (!profile)
        return false;

    PostgresConnectionProfile result;
    result.id = mExistingId;
    result.host = mHostEdit->text().trimmed();
    result.port = mPortSpin->value();
    result.database = mDatabaseEdit->text().trimmed();
    result.userName = mUserEdit->text().trimmed();
    result.name = mNameEdit->text().trimmed();

    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };

    if (result.host.isEmpty())
        return fail(tr("主机不能为空"));
    if (result.database.isEmpty())
        return fail(tr("数据库不能为空"));
    if (result.userName.isEmpty())
        return fail(tr("用户名不能为空"));

    if (result.name.isEmpty()) {
        if (!result.id.isEmpty())
            return fail(tr("连接名称不能为空"));
        result.name = suggestedName();
    } else if (mSettings && mSettings->hasPostgresProfileName(result.name, result.id)) {
        return fail(tr("连接名称已存在: %1").arg(result.name));
    }

    if (mExistingId.isEmpty() && mPasswordEdit->text().isEmpty())
        return fail(tr("请输入密码"));

    *profile = result;
    return true;
}

void PostgresConnectionDialog::accept()
{
    PostgresConnectionProfile result;
    QString error;
    if (!buildProfile(&result, &error)) {
        if (mSettings && !mNameEdit->text().trimmed().isEmpty()
            && mSettings->hasPostgresProfileName(mNameEdit->text().trimmed(), mExistingId)) {
            mNameEdit->setFocus();
            mNameEdit->selectAll();
        }
        QMessageBox::warning(this, tr("连接信息不完整"), error);
        return;
    }

    if (result.id.isEmpty())
        result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    mProfile = result;
    QDialog::accept();
}

} // namespace app
