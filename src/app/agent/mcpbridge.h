#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QString>
#include <functional>

namespace app {

// Headless stdio MCP server. Translates MCP JSON-RPC calls into requests on
// the GUI process's local control socket and formats the results back.
class McpBridge : public QObject {
    Q_OBJECT
public:
    explicit McpBridge(QObject *parent = nullptr);
    bool idle() const { return m_inflight == 0; }

public slots:
    void handleLine(const QByteArray &line);

signals:
    void responseLine(const QByteArray &line);
    void idleChanged();
    void shutdownRequested();

private:
    void sendResult(const QJsonValue &id, const QJsonObject &result);
    void sendError(const QJsonValue &id, int code, const QString &message);
    void callControl(const QString &method, const QJsonObject &params, int timeoutMs,
                     const std::function<void(const QJsonObject &)> &done);
    QString resolveToolId(const QString &mcpName) const;

    QHash<QString, QString> m_toolIds; // MCP tool name -> WorkbenchAgent tool id
    int m_nextControlId = 1;
    int m_inflight = 0;
    QString m_clientLabel = QStringLiteral("MCP 客户端");
};

// Entry point of `osm_workbench.exe --mcp`. Runs a QCoreApplication (no GUI)
// and serves newline-delimited JSON-RPC 2.0 on stdin/stdout.
int runMcpStdio(int &argc, char **argv);

} // namespace app
