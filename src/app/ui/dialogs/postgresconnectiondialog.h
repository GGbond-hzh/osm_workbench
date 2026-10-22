#pragma once

#include "browser/browsersettings.h"

#include <QDialog>

QT_BEGIN_NAMESPACE
class QLineEdit;
class QSpinBox;
QT_END_NAMESPACE

namespace app {

class PostgresConnectionDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PostgresConnectionDialog(const BrowserSettings &settings,
                                      const PostgresConnectionProfile *existing = nullptr,
                                      QWidget *parent = nullptr);

    PostgresConnectionProfile profile() const;
    QString password() const;

    /// 供 accept() 与单元测试共用；成功时写入 *profile，失败时写入 *error。
    bool buildProfile(PostgresConnectionProfile *profile, QString *error) const;

    void accept() override;

private:
    QString suggestedName() const;

    const BrowserSettings *mSettings = nullptr;
    QString mExistingId;
    QLineEdit *mNameEdit = nullptr;
    QLineEdit *mHostEdit = nullptr;
    QSpinBox *mPortSpin = nullptr;
    QLineEdit *mDatabaseEdit = nullptr;
    QLineEdit *mUserEdit = nullptr;
    QLineEdit *mPasswordEdit = nullptr;
    PostgresConnectionProfile mProfile;
};

} // namespace app
