#pragma once

#include <QDialog>

class QCheckBox;
class QLabel;

namespace app {

class McpControlServer;

// Settings page for the local MCP endpoint. Opening this dialog is reached
// from the 设置 menu; toggling the checkbox starts/stops the control server
// immediately and persists the choice.
class McpSettingsDialog final : public QDialog {
public:
    explicit McpSettingsDialog(McpControlServer *server, QWidget *parent = nullptr);

private:
    void applyEnabled(bool enabled);
    void refreshStatus();
    McpControlServer *m_server = nullptr;
    QCheckBox *m_enabled = nullptr;
    QLabel *m_status = nullptr;
};

} // namespace app
