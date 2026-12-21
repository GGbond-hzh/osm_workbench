#pragma once

#include <QString>

namespace app {

// Local endpoint description shared by the GUI-side control server and the
// `--mcp` stdio bridge. All paths are overridable through environment
// variables so tests (and portable runs) can isolate themselves.
QString mcpRuntimeFilePath();
QString mcpAuditFilePath();
QString mcpServerName();

// MCP tool names only allow letters, digits, '_' and '-'; tool ids use dots.
QString mcpToolName(const QString &toolId);

} // namespace app
