#include "ui/dialogs/mcpsettingsdialog.h"

#include "agent/mcpcommon.h"
#include "agent/mcpcontrolserver.h"

#include <QCheckBox>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace app {

McpSettingsDialog::McpSettingsDialog(McpControlServer *server, QWidget *parent)
    : QDialog(parent), m_server(server)
{
    setObjectName("McpSettingsDialog");
    setWindowTitle(tr("设置 · MCP 服务"));
    resize(540, 360);
    auto *layout = new QVBoxLayout(this);
    auto *title = new QLabel(tr("MCP 服务（仅本机）"), this);
    QFont bold = title->font();
    bold.setBold(true);
    title->setFont(bold);
    layout->addWidget(title);
    auto *description = new QLabel(tr(
        "开启后，已认证的本机客户端默认可以直接读取地图、调整视图、编辑或删除地物、新建或导出文件，并调用已加载插件的注册命令。\n\n"
        "请只加载可信插件。插件命令可能打开自己的操作窗口或修改数据。所有调用保留审计记录。"
        "服务关闭时，首次连接只提示一次，不执行请求。"), this);
    description->setObjectName("McpSettingsDescription");
    description->setWordWrap(true);
    description->setTextFormat(Qt::PlainText);
    layout->addWidget(description);

    m_enabled = new QCheckBox(tr("启用 MCP 服务（仅本机）"), this);
    m_enabled->setObjectName("McpSettingsEnabled");
    layout->addWidget(m_enabled);
    auto *confirm=new QCheckBox(tr("非只读操作逐次确认（默认关闭）"),this);
    confirm->setObjectName("McpSettingsConfirmOperations");
    confirm->setChecked(QSettings().value("agent/mcpConfirmOperations",false).toBool());
    connect(confirm,&QCheckBox::toggled,server,&McpControlServer::setConfirmOperations);
    layout->addWidget(confirm);

    m_status = new QLabel(this);
    m_status->setObjectName("McpSettingsStatus");
    m_status->setTextFormat(Qt::PlainText);
    layout->addWidget(m_status);

    auto *paths = new QLabel(tr("接入命令：osm_workbench.exe --mcp\n审计日志：%1")
                                 .arg(QDir::toNativeSeparators(mcpAuditFilePath())), this);
    paths->setObjectName("McpSettingsPaths");
    paths->setWordWrap(true);
    paths->setTextFormat(Qt::PlainText);
    layout->addWidget(paths);
    layout->addStretch(1);

    auto *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto *close = new QPushButton(tr("关闭"), this);
    close->setObjectName("McpSettingsClose");
    close->setDefault(true);
    buttons->addWidget(close);
    layout->addLayout(buttons);
    connect(close, &QPushButton::clicked, this, &QDialog::accept);

    {
        QSignalBlocker blocker(m_enabled);
        m_enabled->setChecked(QSettings().value("agent/mcpEnabled", false).toBool());
    }
    connect(m_enabled, &QCheckBox::toggled, this, [this](bool checked) { applyEnabled(checked); });
    refreshStatus();
}

void McpSettingsDialog::applyEnabled(bool enabled)
{
    if (!m_server) return;
    if (enabled) {
        if (!m_server->start()) {
            QMessageBox::warning(this, tr("MCP 服务"),
                                 tr("启动失败：本机端点被占用或运行时文件不可写。"));
            {
                QSignalBlocker blocker(m_enabled);
                m_enabled->setChecked(false);
            }
            QSettings().setValue("agent/mcpEnabled", false);
            refreshStatus();
            return;
        }
        QSettings().setValue("agent/mcpEnabled", true);
    } else {
        m_server->stop();
        QSettings().setValue("agent/mcpEnabled", false);
    }
    refreshStatus();
}

void McpSettingsDialog::refreshStatus()
{
    if (m_server && m_server->isRunning())
        m_status->setText(tr("状态：运行中（仅本机可连接）"));
    else
        m_status->setText(tr("状态：已关闭（关闭时不监听任何本机端点）"));
}

} // namespace app
