#include "ui/dialogs/mcpapprovaldialog.h"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace app {

McpApprovalDialog::McpApprovalDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName("McpApprovalDialog");
    setWindowTitle(tr("外部 MCP 调用确认"));
    setModal(true);
    setWindowModality(Qt::ApplicationModal);
    resize(480, 220);
    auto *layout = new QVBoxLayout(this);
    m_heading = new QLabel(this);
    m_heading->setObjectName("McpApprovalHeading");
    QFont bold = m_heading->font();
    bold.setBold(true);
    m_heading->setFont(bold);
    layout->addWidget(m_heading);
    m_label = new QLabel(this);
    m_label->setObjectName("McpApprovalLabel");
    m_label->setWordWrap(true);
    m_label->setTextFormat(Qt::PlainText);
    m_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_label, 1);
    m_remember = new QCheckBox(tr("本次运行内允许所有视图操作（不再逐次询问）"), this);
    m_remember->setObjectName("McpApprovalRemember");
    layout->addWidget(m_remember);
    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto *allow = new QPushButton(tr("允许"), this);
    allow->setObjectName("McpApprovalAllow");
    allow->setDefault(true);
    allow->setAutoDefault(false);
    auto *deny = new QPushButton(tr("拒绝"), this);
    deny->setObjectName("McpApprovalDeny");
    deny->setAutoDefault(false);
    buttons->addWidget(deny);
    buttons->addWidget(allow);
    layout->addLayout(buttons);
    connect(allow, &QPushButton::clicked, this, [this] { answer(true, m_remember->isChecked()); });
    connect(deny, &QPushButton::clicked, this, [this] { answer(false, false); });
    // Closing the window (X / Esc) counts as a refusal.
    connect(this, &QDialog::rejected, this, [this] { answer(false, false); });
}

void McpApprovalDialog::setAnswerHandler(std::function<void(bool allow, bool remember)> handler)
{
    m_handler = std::move(handler);
}

void McpApprovalDialog::request(const QJsonObject &request)
{
    m_answered = false;
    const QString effect = request.value("effect").toString();
    const bool edit = effect == QLatin1String("edit");
    const bool file = effect == QLatin1String("file");
    m_heading->setText(file ? tr("有外部 MCP 客户端请求写入本机文件")
                            : edit ? tr("有外部 MCP 客户端请求修改工作区数据")
                                   : tr("有外部 MCP 客户端请求调整地图视图"));
    const QString args = QString::fromUtf8(QJsonDocument(request.value("arguments").toObject())
                                               .toJson(QJsonDocument::Compact));
    QString text = tr("客户端：%1\n工具：%2\n参数：%3")
        .arg(request.value("client").toString(),
             request.value("title").toString(),
             args.isEmpty() ? QStringLiteral("{}") : args);
    QString rememberText;
    if (effect=="plugin") {
        m_heading->setText(tr("有外部 MCP 客户端请求调用插件"));
        text += tr("\n\n此命令可能打开插件窗口或修改数据。请确认信任该插件。");
    } else if (file) {
        text += tr("\n\n此操作会在本机创建或写入文件（不会覆盖已有文件），完成后返回写入结果。");
    } else if (edit) {
        text += tr("\n\n此操作会修改当前文件的编辑数据（可在编辑会话中撤销，不会覆盖源文件）。");
        rememberText = tr("本次运行内允许所有编辑操作（不再逐次询问）");
    } else {
        rememberText = tr("本次运行内允许所有视图操作（不再逐次询问）");
    }
    // The opt-in is per confirmation, never inherited from a previous request.
    m_remember->setChecked(false);
    if (rememberText.isEmpty()) {
        m_remember->hide();
    } else {
        m_remember->setText(rememberText);
        m_remember->show();
    }
    m_label->setText(text);
    show();
    raise();
    activateWindow();
}

void McpApprovalDialog::dismiss()
{
    m_answered = true;
    hide();
}

void McpApprovalDialog::answer(bool allow, bool remember)
{
    if (m_answered) return;
    m_answered = true;
    hide();
    if (m_handler) m_handler(allow, remember);
}

} // namespace app
