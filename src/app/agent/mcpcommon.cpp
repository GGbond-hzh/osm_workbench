#include "agent/mcpcommon.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace app {
namespace {
QString appDataDirectory()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dir.isEmpty()) dir = QDir::tempPath() + QStringLiteral("/osm_workbench");
    return dir;
}
}

QString mcpRuntimeFilePath()
{
    const QString overridePath = qEnvironmentVariable("OSM_WORKBENCH_MCP_RUNTIME_FILE");
    if (!overridePath.isEmpty()) return overridePath;
    return QDir(appDataDirectory()).filePath(QStringLiteral("mcp-runtime.json"));
}

QString mcpAuditFilePath()
{
    const QString overridePath = qEnvironmentVariable("OSM_WORKBENCH_MCP_AUDIT_FILE");
    if (!overridePath.isEmpty()) return overridePath;
    return QDir(QFileInfo(mcpRuntimeFilePath()).absolutePath()).filePath(QStringLiteral("mcp-audit.log"));
}

QString mcpServerName()
{
    const QString overrideName = qEnvironmentVariable("OSM_WORKBENCH_MCP_SERVER_NAME");
    if (!overrideName.isEmpty()) return overrideName;
    const QByteArray hash = QCryptographicHash::hash(QDir::homePath().toUtf8(), QCryptographicHash::Sha1);
    return QStringLiteral("osm_workbench-agent-") + QString::fromLatin1(hash.toHex().left(12));
}

QString mcpToolName(const QString &toolId)
{
    QString name = toolId;
    name.replace(QLatin1Char('.'), QLatin1Char('_'));
    return name;
}

} // namespace app
