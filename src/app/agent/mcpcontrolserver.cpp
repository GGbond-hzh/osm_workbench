#include "agent/mcpcontrolserver.h"

#include "agent/mcpcommon.h"
#include "agent/workbenchagent.h"
#include "appcontroller.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QSettings>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QTimer>

namespace app {
namespace {
constexpr int kMaxLine = 256 * 1024;
constexpr int kDefaultApprovalTimeoutMs = 60000;
constexpr int kMaxAuditMessage = 200;
}

McpControlServer::McpControlServer(const WorkbenchAgent &agent, AppController *controller,
                                   QObject *parent)
    : QObject(parent), m_agent(agent), m_controller(controller), m_server(this)
{
    connect(&m_server, &QLocalServer::newConnection, this, &McpControlServer::onConnection);
    // When off there is no control socket or token. A bridge may only signal
    // that a client tried to connect. Never read or replay any request data.
    const auto marker=mcpRuntimeFilePath()+".request";
    const auto dir=QFileInfo(marker).absolutePath();
    auto *watcher=new QFileSystemWatcher(this);
    if (QDir().mkpath(dir)) {
        QFile::remove(marker);
        watcher->addPath(dir);
        connect(watcher,&QFileSystemWatcher::directoryChanged,this,[this,marker] {
            if (!QFile::exists(marker) || !QFile::remove(marker) || m_listening || m_enableNotified) return;
            m_enableNotified=true;
            emit enableRequested();
        });
    }
    if (!m_controller) return;
    connect(m_controller, &AppController::editApplied, this, [this](int type, qint64 id) {
        if (m_pendingEdits.isEmpty()) return;
        const QString tool = m_pendingEdits.first().tool;
        if (tool=="edit.begin" || tool=="edit.undo" || tool=="edit.redo") return;
        const QString typeName = QStringList{"node","way","relation"}.value(type, "node");
        const QJsonObject output{{"type",typeName},{"id",QString::number(id)},
            {"editing",m_controller->editing()},{"canUndo",m_controller->canUndo()},
            {"canRedo",m_controller->canRedo()},{"undoDepth",m_controller->undoDepth()},
            {"redoDepth",m_controller->redoDepth()}};
        finishPendingEdit(output, QString("已应用编辑：%1 #%2").arg(typeName,QString::number(id)), true);
    });
    connect(m_controller, &AppController::editReverted, this, [this](const QString &label, bool undone) {
        if (m_pendingEdits.isEmpty()) return;
        const QString tool = m_pendingEdits.first().tool;
        if (tool!="edit.undo" && tool!="edit.redo") return;
        const QJsonObject output{{"label",label},{"undone",undone},
            {"editing",m_controller->editing()},{"canUndo",m_controller->canUndo()},
            {"canRedo",m_controller->canRedo()},{"undoDepth",m_controller->undoDepth()},
            {"redoDepth",m_controller->redoDepth()}};
        finishPendingEdit(output, QString("%1：%2").arg(undone ? "已撤销" : "已重做", label), true);
    });
    connect(m_controller, &AppController::editFailed, this, [this](const QString &message) {
        if (m_pendingEdits.isEmpty()) return;
        finishPendingEdit(QJsonObject{}, message, false);
    });
    connect(m_controller, &AppController::editingChanged, this, [this] {
        if (m_pendingEdits.isEmpty()) return;
        if (m_pendingEdits.first().tool!="edit.begin") return;
        if (!m_controller->editing()) return;
        finishPendingEdit(QJsonObject{{"editing",true}}, "已进入编辑会话。", true);
    });
    connect(m_controller, &AppController::exportFinished, this,
            [this](const QString &path, double elapsedMs, qint64 nodes, qint64 ways,
                   qint64 relations, int workspaceLayers) {
        if (m_pendingFiles.isEmpty() || m_pendingFiles.first().tool != "layer.export") return;
        const QFileInfo info(path);
        const QJsonObject output{{"path", QDir::fromNativeSeparators(path)},
            {"format", info.suffix().toLower()}, {"nodes", nodes}, {"ways", ways},
            {"relations", relations}, {"workspaceLayers", workspaceLayers},
            {"bytes", info.size()}, {"elapsedMs", elapsedMs}};
        finishPendingFile(output,
            QString("已导出 %1：节点 %2，路径 %3，关系 %4，写入 %5 字节")
                .arg(QDir::toNativeSeparators(path)).arg(nodes).arg(ways).arg(relations).arg(info.size()),
            true, "approved");
    });
    connect(m_controller, &AppController::exportFailed, this, [this](const QString &message) {
        if (m_pendingFiles.isEmpty() || m_pendingFiles.first().tool != "layer.export") return;
        finishPendingFile(QJsonObject{}, message, false);
    });
    connect(m_controller, &AppController::filesLoadFinished, this, [this] {
        if (m_pendingFiles.isEmpty() || m_pendingFiles.first().tool != "layer.new") return;
        const PendingFile op = m_pendingFiles.first();
        const QString path = QFileInfo(op.arguments.value("path").toString().trimmed()).absoluteFilePath();
        const QString layerId = m_controller->fileLayerId(path);
        const app::FileLayer *layer = nullptr;
        for (const auto &candidate : m_controller->fileLayers())
            if (candidate.id == layerId) { layer = &candidate; break; }
        if (!layer || !layer->error.isEmpty() || !layer->data) {
            finishPendingFile(QJsonObject{},
                layer && !layer->error.isEmpty() ? layer->error : QString("新文件图层加载失败。"),
                false);
            return;
        }
        const qint64 count = layer->scene
            ? qint64(layer->scene->points.size()) + qint64(layer->scene->features.size()) : 0;
        const QJsonObject output{{"layerId", layer->id},
            {"path", QDir::fromNativeSeparators(layer->path)},
            {"name", QFileInfo(layer->path).fileName()}, {"featureCount", count}};
        finishPendingFile(output,
            QString("已创建并加载空白 OSM 文件图层：%1").arg(QFileInfo(layer->path).fileName()),
            true, "approved");
    });
}

McpControlServer::~McpControlServer()
{
    // The owning dock may already be half-destroyed; do not emit signals here.
    blockSignals(true);
    stop();
}

void McpControlServer::setConfirmOperations(bool enabled)
{
    m_confirmOperations=enabled;
    m_rememberViews=m_rememberEdits=false;
    QSettings().setValue("agent/mcpConfirmOperations",enabled);
}

bool McpControlServer::start()
{
    if (m_listening) return true;
    const QString runtime = mcpRuntimeFilePath();
    if (!QDir().mkpath(QFileInfo(runtime).absolutePath())) return false;
    m_serverName = mcpServerName();
    m_token.clear();
    auto *random = QRandomGenerator::system();
    for (int i = 0; i < 4; ++i)
        m_token += QStringLiteral("%1").arg(random->generate64(), 16, 16, QLatin1Char('0'));
    m_rememberViews = false;
    m_rememberEdits = false;
    QLocalServer::removeServer(m_serverName);
    if (!m_server.listen(m_serverName)) return false;
    const QJsonObject payload{{"server", m_serverName}, {"token", m_token},
                              {"pid", QCoreApplication::applicationPid()}};
    QSaveFile file(runtime);
    if (!file.open(QIODevice::WriteOnly)
        || file.write(QJsonDocument(payload).toJson(QJsonDocument::Compact)) < 0
        || !file.commit()) {
        m_server.close();
        return false;
    }
#ifndef Q_OS_WIN
    QFile::setPermissions(runtime, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
#endif
    m_listening = true;
    m_enableNotified=false;
    m_confirmOperations=QSettings().value("agent/mcpConfirmOperations",false).toBool();
    emit runningChanged(true);
    return true;
}

void McpControlServer::stop()
{
    if (!m_listening) return;
    const auto pendingIds = m_pending.keys();
    for (const auto &requestId : pendingIds)
        finishApproval(requestId, false, false);
    while (!m_pendingEdits.isEmpty()) {
        const PendingEdit pending = m_pendingEdits.takeFirst();
        if (pending.timer) {
            pending.timer->stop();
            pending.timer->deleteLater();
        }
        const QJsonObject result{{"ok", false}, {"message", "MCP 服务已关闭，未回传编辑结果。"}};
        audit(pending.client, pending.tool, pending.arguments, "cancelled", result);
    }
    while (!m_pendingFiles.isEmpty()) {
        const PendingFile pending = m_pendingFiles.takeFirst();
        if (pending.timer) {
            pending.timer->stop();
            pending.timer->deleteLater();
        }
        const QJsonObject result{{"ok", false}, {"message", "MCP 服务已关闭，未回传文件操作结果。"}};
        audit(pending.client, pending.tool, pending.arguments, "cancelled", result);
    }
    const auto sockets = m_connections.keys();
    m_connections.clear();
    for (auto *socket : sockets) {
        if (!socket) continue;
        socket->disconnect(this);
        socket->disconnectFromServer();
        socket->deleteLater();
    }
    m_server.close();
    const QString runtime = mcpRuntimeFilePath();
    QFile file(runtime);
    if (file.open(QIODevice::ReadOnly)) {
        const auto parsed = QJsonDocument::fromJson(file.readAll()).object();
        file.close();
        if (parsed.value("server").toString() == m_serverName
            && parsed.value("pid").toInteger() == QCoreApplication::applicationPid())
            QFile::remove(runtime);
    }
    m_listening = false;
    emit runningChanged(false);
}

void McpControlServer::onConnection()
{
    while (auto *socket = m_server.nextPendingConnection()) {
        m_connections.insert(socket, Connection{});
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] { onReadyRead(socket); });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] { onDisconnected(socket); });
    }
}

void McpControlServer::onReadyRead(QLocalSocket *socket)
{
    auto it = m_connections.find(socket);
    if (it == m_connections.end()) return;
    it->buffer.append(socket->readAll());
    if (it->buffer.size() > kMaxLine) {
        send(socket, {{"id", QJsonValue()}, {"ok", false}, {"message", "请求过大。"}});
        it->buffer.clear();
        socket->disconnectFromServer();
        return;
    }
    QList<QByteArray> lines;
    while (true) {
        const qsizetype newline = it->buffer.indexOf('\n');
        if (newline < 0) break;
        lines.append(it->buffer.left(newline));
        it->buffer.remove(0, newline + 1);
    }
    for (const auto &raw : lines) {
        if (!m_connections.contains(socket)) return;
        const QByteArray line = raw.trimmed();
        if (line.isEmpty()) continue;
        QJsonParseError parseError;
        const auto document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            send(socket, {{"id", QJsonValue()}, {"ok", false}, {"message", "请求不是合法的 JSON 对象。"}});
            continue;
        }
        handleRequest(socket, document.object());
    }
}

void McpControlServer::handleRequest(QLocalSocket *socket, const QJsonObject &request)
{
    auto connIt = m_connections.find(socket);
    if (connIt == m_connections.end()) return;
    const QJsonValue id = request.value("id");
    const QString method = request.value("method").toString();
    const QJsonObject params = request.value("params").toObject();
    if (method == "hello") {
        if (!m_token.isEmpty() && params.value("token").toString() == m_token) {
            connIt->authenticated = true;
            connIt->client = params.value("client").toString().trimmed().left(80);
            if (connIt->client.isEmpty()) connIt->client = QStringLiteral("MCP 客户端");
            send(socket, {{"id", id}, {"ok", true},
                {"result", QJsonObject{{"protocol", 1}, {"app", "osm_workbench"}}}});
        } else {
            send(socket, {{"id", id}, {"ok", false}, {"message", "鉴权失败。"}});
            socket->disconnectFromServer();
        }
        return;
    }
    if (!connIt->authenticated) {
        send(socket, {{"id", id}, {"ok", false}, {"message", "未通过鉴权。"}});
        socket->disconnectFromServer();
        return;
    }
    const QString client = connIt->client;
    if (method == "ping") {
        send(socket, {{"id", id}, {"ok", true}, {"result", QJsonObject{}}});
        return;
    }
    if (method == "listTools") {
        QJsonArray tools;
        for (const auto &value : m_agent.tools()) {
            const auto tool = value.toObject();
            const auto effect = tool.value("effect").toString();
            if (effect != "read" && effect != "view" && effect != "edit" && effect != "file" && effect != "plugin") continue;
            tools.append(tool);
        }
        send(socket, {{"id", id}, {"ok", true}, {"result", QJsonObject{{"tools", tools}}}});
        return;
    }
    if (method == "callTool") {
        QString toolId = params.value("name").toString();
        const QJsonObject arguments = params.value("arguments").toObject();
        QString effect, title;
        for (const auto &value : m_agent.tools()) {
            const auto tool = value.toObject();
            const QString id = tool.value("id").toString();
            // Accept both the canonical tool id (edit.create_line) and its MCP
            // name (edit_create_line); the mapping is not invertible because
            // ids may contain underscores of their own.
            if (id == toolId || mcpToolName(id) == toolId) {
                toolId = id;
                effect = tool.value("effect").toString();
                title = tool.value("title").toString();
                break;
            }
        }
        const auto reject = [&](const QString &message) {
            const QJsonObject result{{"ok", false}, {"message", message}};
            audit(client, toolId, arguments, "rejected", result);
            send(socket, {{"id", id}, {"ok", true}, {"result", result}});
        };
        if (effect.isEmpty()) {
            reject("工具不存在、当前不可用或未通过 MCP 开放。");
            return;
        }
        if (params.contains("arguments") && !params["arguments"].isObject()) {
            reject("工具参数必须是 JSON 对象。");
            return;
        }
        if (effect == "read") {
            const QJsonObject result = m_agent.call(toolId, arguments);
            audit(client, toolId, arguments, "auto", result);
            send(socket, {{"id", id}, {"ok", true}, {"result", result}});
            return;
        }
        if (effect == "view" || effect == "edit" || effect == "file" || effect == "plugin") {
            const bool remember = effect == "view" ? m_rememberViews
                                : effect == "edit" ? m_rememberEdits : false;
            if (!m_confirmOperations || remember) {
                const QJsonObject result = m_agent.call(toolId, arguments);
                if (result.value("pending").toBool()) {
                    Pending autoApproved;
                    autoApproved.automatic = true;
                    autoApproved.tool = toolId;
                    autoApproved.effect = effect;
                    autoApproved.arguments = arguments;
                    autoApproved.client = client;
                    autoApproved.socket = socket;
                    autoApproved.controlId = id;
                    if (effect=="file") startFileOp(autoApproved);
                    else startEdit(autoApproved);
                    return;
                }
                audit(client, toolId, arguments, "auto-"+effect, result);
                send(socket, {{"id", id}, {"ok", true}, {"result", result}});
                return;
            }
            const QString requestId = QStringLiteral("req-%1").arg(++m_nextApproval);
            Pending pending;
            pending.tool = toolId;
            pending.effect = effect;
            pending.arguments = arguments;
            pending.client = client;
            pending.socket = socket;
            pending.controlId = id;
            auto *timer = new QTimer(this);
            timer->setSingleShot(true);
            int timeoutMs = qEnvironmentVariableIntValue("OSM_WORKBENCH_MCP_APPROVAL_TIMEOUT_MS");
            if (timeoutMs <= 0) timeoutMs = kDefaultApprovalTimeoutMs;
            timer->setInterval(timeoutMs);
            pending.timer = timer;
            connect(timer, &QTimer::timeout, this, [this, requestId] {
                auto it = m_pending.find(requestId);
                if (it == m_pending.end()) return;
                Pending expired = *it;
                m_pending.erase(it);
                if (expired.timer) {
                    expired.timer->stop();
                    expired.timer->deleteLater();
                }
                const QJsonObject result{{"ok", false}, {"message", "等待用户确认超时，已拒绝。"}};
                audit(expired.client, expired.tool, expired.arguments, "timeout", result);
                if (!expired.socket.isNull() && expired.socket->state() == QLocalSocket::ConnectedState)
                    send(expired.socket, {{"id", expired.controlId}, {"ok", true}, {"result", result}});
                emit approvalFinished(requestId, false);
            });
            m_pending.insert(requestId, pending);
            timer->start();
            emit approvalRequested(QJsonObject{{"requestId", requestId}, {"tool", toolId},
                {"title", title}, {"arguments", arguments}, {"client", client}, {"effect", effect}});
            return;
        }
        reject("该工具不支持通过 MCP 调用。");
        return;
    }
    send(socket, {{"id", id}, {"ok", false}, {"message", "未知方法：" + method}});
}

void McpControlServer::answerApproval(const QString &requestId, bool allow, bool rememberViews)
{
    finishApproval(requestId, allow, rememberViews);
}

void McpControlServer::finishApproval(const QString &requestId, bool allow, bool rememberViews)
{
    auto it = m_pending.find(requestId);
    if (it == m_pending.end()) return;
    const Pending pending = *it;
    m_pending.erase(it);
    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    if (allow && rememberViews) {
        if (pending.effect == "edit") m_rememberEdits = true;
        else if (pending.effect == "view") m_rememberViews = true;
    }
    QJsonObject result;
    QString decision;
    if (allow) {
        result = m_agent.call(pending.tool, pending.arguments);
        decision = QStringLiteral("approved");
    } else {
        result = {{"ok", false}, {"message", "用户拒绝了本次调用。"}};
        decision = QStringLiteral("denied");
    }
    if (allow && result.value("pending").toBool()) {
        // Edit/file tools finish asynchronously; the response is held until
        // AppController reports completion through its signals.
        if (pending.effect == "file") startFileOp(pending);
        else startEdit(pending);
        emit approvalFinished(requestId, allow);
        return;
    }
    audit(pending.client, pending.tool, pending.arguments, decision, result);
    if (!pending.socket.isNull() && pending.socket->state() == QLocalSocket::ConnectedState)
        send(pending.socket, {{"id", pending.controlId}, {"ok", true}, {"result", result}});
    emit approvalFinished(requestId, allow);
}

void McpControlServer::startEdit(const Pending &approved)
{
    PendingEdit pending;
    pending.automatic = approved.automatic;
    pending.tool = approved.tool;
    pending.arguments = approved.arguments;
    pending.client = approved.client;
    pending.socket = approved.socket;
    pending.controlId = approved.controlId;
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(120000);
    pending.timer = timer;
    connect(timer, &QTimer::timeout, this, [this, timer] {
        if (m_pendingEdits.isEmpty() || m_pendingEdits.first().timer != timer) return;
        finishPendingEdit(QJsonObject{}, QStringLiteral("等待编辑完成超时。"), false,
                          QStringLiteral("timeout"));
    });
    m_pendingEdits.append(pending);
    timer->start();
}

void McpControlServer::finishPendingEdit(const QJsonObject &output, const QString &message, bool ok,
                                         const QString &decision)
{
    if (m_pendingEdits.isEmpty()) return;
    const PendingEdit pending = m_pendingEdits.takeFirst();
    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    QJsonObject result;
    if (ok)
        result = {{"ok", true}, {"tool", pending.tool}, {"output", output}, {"message", message}};
    else
        result = {{"ok", false}, {"message", message}};
    audit(pending.client, pending.tool, pending.arguments,
          pending.automatic && decision=="approved" ? QStringLiteral("auto-edit") : decision, result);
    if (!pending.socket.isNull() && pending.socket->state() == QLocalSocket::ConnectedState)
        send(pending.socket, {{"id", pending.controlId}, {"ok", true}, {"result", result}});
}

void McpControlServer::startFileOp(const Pending &approved)
{
    PendingFile pending;
    pending.automatic = approved.automatic;
    pending.tool = approved.tool;
    pending.arguments = approved.arguments;
    pending.client = approved.client;
    pending.socket = approved.socket;
    pending.controlId = approved.controlId;
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(120000);
    pending.timer = timer;
    connect(timer, &QTimer::timeout, this, [this, timer] {
        if (m_pendingFiles.isEmpty() || m_pendingFiles.first().timer != timer) return;
        finishPendingFile(QJsonObject{}, QStringLiteral("等待文件操作完成超时。"), false,
                          QStringLiteral("timeout"));
    });
    m_pendingFiles.append(pending);
    timer->start();
}

void McpControlServer::finishPendingFile(const QJsonObject &output, const QString &message, bool ok,
                                         const QString &decision)
{
    if (m_pendingFiles.isEmpty()) return;
    const PendingFile pending = m_pendingFiles.takeFirst();
    if (pending.timer) {
        pending.timer->stop();
        pending.timer->deleteLater();
    }
    QJsonObject result;
    if (ok)
        result = {{"ok", true}, {"tool", pending.tool}, {"output", output}, {"message", message}};
    else
        result = {{"ok", false}, {"message", message}};
    audit(pending.client, pending.tool, pending.arguments,
          pending.automatic && decision=="approved" ? QStringLiteral("auto-file") : decision, result);
    if (!pending.socket.isNull() && pending.socket->state() == QLocalSocket::ConnectedState)
        send(pending.socket, {{"id", pending.controlId}, {"ok", true}, {"result", result}});
}

void McpControlServer::onDisconnected(QLocalSocket *socket)
{
    const auto pendingIds = m_pending.keys();
    for (const auto &requestId : pendingIds) {
        auto it = m_pending.find(requestId);
        if (it == m_pending.end() || it->socket != socket) continue;
        const Pending pending = *it;
        m_pending.erase(it);
        if (pending.timer) {
            pending.timer->stop();
            pending.timer->deleteLater();
        }
        const QJsonObject result{{"ok", false}, {"message", "客户端已断开，已取消。"}};
        audit(pending.client, pending.tool, pending.arguments, "cancelled", result);
        emit approvalFinished(requestId, false);
    }
    for (int i = m_pendingEdits.size() - 1; i >= 0; --i) {
        if (m_pendingEdits.at(i).socket != socket) continue;
        const PendingEdit pending = m_pendingEdits.takeAt(i);
        if (pending.timer) {
            pending.timer->stop();
            pending.timer->deleteLater();
        }
        const QJsonObject result{{"ok", false}, {"message", "客户端已断开，编辑结果未回传。"}};
        audit(pending.client, pending.tool, pending.arguments, "cancelled", result);
    }
    for (int i = m_pendingFiles.size() - 1; i >= 0; --i) {
        if (m_pendingFiles.at(i).socket != socket) continue;
        const PendingFile pending = m_pendingFiles.takeAt(i);
        if (pending.timer) {
            pending.timer->stop();
            pending.timer->deleteLater();
        }
        const QJsonObject result{{"ok", false}, {"message", "客户端已断开，文件操作结果未回传。"}};
        audit(pending.client, pending.tool, pending.arguments, "cancelled", result);
    }
    m_connections.remove(socket);
    socket->deleteLater();
}

void McpControlServer::send(QLocalSocket *socket, const QJsonObject &message)
{
    if (!socket) return;
    QByteArray line = QJsonDocument(message).toJson(QJsonDocument::Compact);
    line.append('\n');
    socket->write(line);
    socket->flush();
}

void McpControlServer::audit(const QString &client, const QString &tool, const QJsonObject &arguments,
                             const QString &decision, const QJsonObject &result)
{
    const QJsonObject entry{
        {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"client", client}, {"tool", tool}, {"arguments", arguments},
        {"decision", decision}, {"ok", result.value("ok").toBool()},
        {"message", result.value("message").toString().left(kMaxAuditMessage)}};
    const QByteArray line = QJsonDocument(entry).toJson(QJsonDocument::Compact);
    const QString path = mcpAuditFilePath();
    if (QDir().mkpath(QFileInfo(path).absolutePath())) {
        QFile file(path);
        if (file.open(QIODevice::Append)) {
            file.write(line);
            file.write("\n");
        }
    }
    emit auditLine(QString::fromUtf8(line));
}

} // namespace app
