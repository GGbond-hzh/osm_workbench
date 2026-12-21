#pragma once

#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QLocalServer>
#include <QObject>
#include <QPointer>

class QLocalSocket;
class QTimer;
class AppController;

namespace app {
class WorkbenchAgent;

// GUI-side endpoint of the local MCP bridge. Listens on a per-user local
// socket, authenticates each connection with a random token, exposes only
// registered tools. Interactive approvals are optional.
class McpControlServer : public QObject {
    Q_OBJECT
public:
    explicit McpControlServer(const WorkbenchAgent &agent, AppController *controller,
                              QObject *parent = nullptr);
    ~McpControlServer() override;
    bool start();
    void stop();
    bool isRunning() const { return m_listening; }
    void setConfirmOperations(bool enabled);

public slots:
    void answerApproval(const QString &requestId, bool allow, bool rememberViews = false);

signals:
    void auditLine(const QString &line);
    void approvalRequested(const QJsonObject &request);
    void approvalFinished(const QString &requestId, bool allowed);
    void runningChanged(bool running);
    void enableRequested();

private:
    struct Connection {
        QByteArray buffer;
        bool authenticated = false;
        QString client;
    };
    struct Pending {
        bool automatic = false;
        QString tool;
        QString effect;
        QJsonObject arguments;
        QString client;
        QPointer<QLocalSocket> socket;
        QJsonValue controlId;
        QPointer<QTimer> timer;
    };
    // An edit tool was approved and submitted; the response waits for the
    // controller's editApplied / editFailed / editReverted / editingChanged.
    struct PendingEdit {
        bool automatic = false;
        QString tool;
        QJsonObject arguments;
        QString client;
        QPointer<QLocalSocket> socket;
        QJsonValue controlId;
        QPointer<QTimer> timer;
    };
    // A file tool (layer.new / layer.export) was approved and started; the
    // response waits for exportFinished/exportFailed or filesLoadFinished.
    struct PendingFile {
        bool automatic = false;
        QString tool;
        QJsonObject arguments;
        QString client;
        QPointer<QLocalSocket> socket;
        QJsonValue controlId;
        QPointer<QTimer> timer;
    };
    void onConnection();
    void onReadyRead(QLocalSocket *socket);
    void onDisconnected(QLocalSocket *socket);
    void handleRequest(QLocalSocket *socket, const QJsonObject &request);
    void send(QLocalSocket *socket, const QJsonObject &message);
    void finishApproval(const QString &requestId, bool allow, bool rememberViews);
    void startEdit(const Pending &approved);
    void finishPendingEdit(const QJsonObject &output, const QString &message, bool ok,
                           const QString &decision = QStringLiteral("approved"));
    void startFileOp(const Pending &approved);
    void finishPendingFile(const QJsonObject &output, const QString &message, bool ok,
                           const QString &decision = QStringLiteral("approved"));
    void audit(const QString &client, const QString &tool, const QJsonObject &arguments,
               const QString &decision, const QJsonObject &result);

    const WorkbenchAgent &m_agent;
    AppController *m_controller = nullptr;
    QLocalServer m_server;
    QString m_token;
    QString m_serverName;
    bool m_listening = false;
    bool m_enableNotified = false;
    bool m_confirmOperations = false;
    bool m_rememberViews = false;
    bool m_rememberEdits = false;
    quint64 m_nextApproval = 0;
    QHash<QLocalSocket *, Connection> m_connections;
    QHash<QString, Pending> m_pending;
    QList<PendingEdit> m_pendingEdits;
    QList<PendingFile> m_pendingFiles;
};

} // namespace app
