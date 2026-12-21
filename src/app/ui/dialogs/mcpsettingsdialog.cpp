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
        "开启后，WorkBuddy 等支持 MCP 的本机客户端可以通过 osm_workbench.exe --mcp 读取工作区、图层、选区与质检摘要，"
        "检索并定位地物，调整地图视图或获取画布截图，也可以在确认后编辑工作区数据（新建/移动/改标签/删除/撤销重做），"
        "并新建空白 OSM 文件图层或把图层导出为 .osm 等文件。\n\n"
        "· 仅在本机命名管道 / 域套接字监听，每次连接需携带随机令牌；\n"
        "· 只读工具自动执行；缩放、定位等视图类操作会弹窗请求确认；\n"
        "· 编辑类操作每次单独弹窗确认（可选本次运行内记住编辑许可），只修改工作区（可撤销），不会覆盖源文件；\n"
        "· 新建/导出文件每次单独弹窗确认，不会覆盖已有文件；\n"
        "· 不开放执行外部程序与打开插件窗口；\n"
        "· 所有外部调用都会写入审计日志。"), this);
    description->setObjectName("McpSettingsDescription");
    description->setWordWrap(true);
    description->setTextFormat(Qt::PlainText);
    layout->addWidget(description);

    m_enabled = new QCheckBox(tr("启用 MCP 服务（仅本机）"), this);
    m_enabled->setObjectName("McpSettingsEnabled");
    layout->addWidget(m_enabled);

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
