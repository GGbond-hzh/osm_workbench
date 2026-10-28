#include "ui/dialogs/databaseconnectdialog.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QFont>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

#include <utility>

namespace app {

DatabaseConnectDialog::DatabaseConnectDialog(const QString &projectName, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("连接数据库"));
    setModal(true);

    const QString titleText =
        projectName.isEmpty()
            ? tr("这个工程的图层来自数据库，请先输入密码。")
            : tr("工程「%1」的图层来自数据库，请先输入密码。").arg(projectName);
    auto *title = new QLabel(titleText, this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() + 1.0);
    title->setFont(titleFont);
    title->setWordWrap(true);

    m_hint = new QLabel(tr("工程文件只保存连接参数与表名，不保存密码；"
                           "密码仅用于本次连接，不会写回工程文件。"),
                        this);
    m_hint->setWordWrap(true);
    m_hint->setEnabled(false); // 次要说明，用禁用色区分层级

    m_rowsLayout = new QVBoxLayout;

    m_status = new QLabel(this);
    m_status->setWordWrap(true);
    m_status->hide();

    auto *buttons = new QDialogButtonBox(this);
    m_openButton = buttons->addButton(tr("打开工程"), QDialogButtonBox::AcceptRole);
    m_openButton->setDefault(true);
    auto *cancelButton = buttons->addButton(tr("取消"), QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &DatabaseConnectDialog::accept);
    connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(title);
    layout->addWidget(m_hint);
    layout->addSpacing(4);
    layout->addLayout(m_rowsLayout);
    layout->addWidget(m_status);
    layout->addWidget(buttons);

    resize(480, sizeHint().height());
}

void DatabaseConnectDialog::addConnection(const DatabaseConnectionPrompt &prompt)
{
    for (const Row &row : std::as_const(m_rows)) {
        if (row.prompt.key == prompt.key)
            return;
    }

    auto *box = new QWidget(this);
    auto *boxLayout = new QVBoxLayout(box);
    boxLayout->setContentsMargins(0, 6, 0, 6);
    boxLayout->setSpacing(2);

    auto *caption = new QLabel(prompt.title, box);
    QFont captionFont = caption->font();
    captionFont.setBold(true);
    caption->setFont(captionFont);
    caption->setTextInteractionFlags(Qt::TextSelectableByMouse);
    boxLayout->addWidget(caption);

    if (!prompt.detail.isEmpty()) {
        auto *detail = new QLabel(prompt.detail, box);
        detail->setWordWrap(true);
        detail->setEnabled(false);
        boxLayout->addWidget(detail);
    }

    auto *passwordRow = new QHBoxLayout;
    auto *label = new QLabel(tr("密码"), box);
    auto *edit = new QLineEdit(box);
    edit->setObjectName(QStringLiteral("DatabasePasswordEdit"));
    edit->setEchoMode(QLineEdit::Password);
    edit->setPlaceholderText(tr("数据库密码（如为免密登录可留空）"));
    edit->setText(prompt.password);
    passwordRow->addWidget(label);
    passwordRow->addWidget(edit, 1);
    boxLayout->addLayout(passwordRow);

    m_rowsLayout->addWidget(box);

    Row row;
    row.prompt = prompt;
    row.edit = edit;
    m_rows.append(row);
}

QVector<DatabaseConnectionPrompt> DatabaseConnectDialog::connections() const
{
    QVector<DatabaseConnectionPrompt> list;
    list.reserve(m_rows.size());
    for (const Row &row : m_rows) {
        DatabaseConnectionPrompt prompt = row.prompt;
        prompt.password = row.edit ? row.edit->text() : QString();
        list.append(prompt);
    }
    return list;
}

void DatabaseConnectDialog::setValidator(Validator validator)
{
    mValidator = std::move(validator);
}

void DatabaseConnectDialog::setBusy(bool busy)
{
    if (busy)
        QApplication::setOverrideCursor(Qt::WaitCursor);
    else
        QApplication::restoreOverrideCursor();

    m_openButton->setEnabled(!busy);
    for (const Row &row : std::as_const(m_rows)) {
        if (row.edit)
            row.edit->setEnabled(!busy);
    }
    if (busy) {
        m_status->setText(tr("正在连接数据库…"));
        m_status->show();
    }
}

void DatabaseConnectDialog::accept()
{
    if (mValidator) {
        setBusy(true);
        const QString error = mValidator(connections());
        setBusy(false);
        if (!error.isEmpty()) {
            // 校验没过就停在对话框里：工程不能带着一个连不上的数据源打开
            m_status->setText(error);
            m_status->show();
            if (!m_rows.isEmpty() && m_rows.first().edit) {
                m_rows.first().edit->setFocus();
                m_rows.first().edit->selectAll();
            }
            QMessageBox::warning(this, tr("无法连接数据库"), error);
            return;
        }
        m_status->hide();
    }
    QDialog::accept();
}

} // namespace app
