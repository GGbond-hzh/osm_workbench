#include "agent/mcpbridge.h"

#include "agent/mcpcommon.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QTimer>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace app {
namespace {
QByteArray encodeLine(const QJsonObject &object)
{
    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}
}

McpBridge::McpBridge(QObject *parent) : QObject(parent) {}

void McpBridge::handleLine(const QByteArray &raw)
{
    const QByteArray line = raw.trimmed();
    if (line.isEmpty()) return;
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        sendError(QJsonValue(), -32700, QStringLiteral("Parse error"));
        return;
    }
    const QJsonObject message = document.object();
    if (!message.contains("id")) {
        // Notifications (notifications/initialized, notifications/cancelled, ...)
        // never get a response.
        return;
    }
    const QJsonValue id = message.value("id");
    const QString method = message.value("method").toString();
    const QJsonObject params = message.value("params").toObject();
    if (method == "initialize") {
        const auto client = params.value("clientInfo").toObject();
        const QString name = client.value("name").toString().trimmed();
        const QString version = client.value("version").toString().trimmed();
        if (!name.isEmpty()) m_clientLabel = version.isEmpty() ? name : name + "/" + version;
        QString protocolVersion = params.value("protocolVersion").toString();
        static const QRegularExpression datePattern(QStringLiteral("^\\d{4}-\\d{2}-\\d{2}$"));
        if (!datePattern.match(protocolVersion).hasMatch())
            protocolVersion = QStringLiteral("2025-06-18");
        const QString appVersion = QCoreApplication::applicationVersion().isEmpty()
            ? QStringLiteral("0.1") : QCoreApplication::applicationVersion();
        sendResult(id, QJsonObject{
            {"protocolVersion", protocolVersion},
            {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
            {"serverInfo", QJsonObject{{"name", "osm-workbench"}, {"version", appVersion}}},
            {"instructions", QStringLiteral(
                "工作台通过本机 MCP 提供地图、编辑、文件和已加载插件工具。默认直接执行，可在工作台开启逐次确认。")}});
        return;
    }
    if (method == "ping") {
        sendResult(id, QJsonObject{});
        return;
    }
    if (method == "tools/list") {
        callControl(QStringLiteral("listTools"), {}, 8000, [this, id](const QJsonObject &response) {
            if (!response.value("ok").toBool()) {
                sendError(id, -32000, response.value("message").toString());
                return;
            }
            QJsonArray tools;
            const auto list = response.value("result").toObject().value("tools").toArray();
            for (const auto &value : list) {
                const auto tool = value.toObject();
                const QString toolId = tool.value("id").toString();
                const QString name = mcpToolName(toolId);
                m_toolIds.insert(name, toolId);
                QString description = tool.value("summary").toString().trimmed();
                const QString title = tool.value("title").toString();
                if (description.isEmpty()) description = title;
                else if (!title.isEmpty()) description = title + "：" + description;
                tools.append(QJsonObject{{"name", name}, {"description", description},
                                         {"inputSchema", tool.value("inputSchema")}});
            }
            sendResult(id, QJsonObject{{"tools", tools}});
        });
        return;
    }
    if (method == "tools/call") {
        const QString name = params.value("name").toString();
        const QJsonValue argumentsValue = params.value("arguments");
        if (!argumentsValue.isUndefined() && !argumentsValue.isObject()) {
            sendError(id,-32602,"工具参数必须是 JSON 对象。");
            return;
        }
        const QJsonObject arguments = argumentsValue.isObject() ? argumentsValue.toObject() : QJsonObject{};
        const QString toolId = resolveToolId(name);
        callControl(QStringLiteral("callTool"),
                    QJsonObject{{"name", toolId}, {"arguments", arguments}}, 180000,
                    [this, id](const QJsonObject &response) {
            if (!response.value("ok").toBool()) {
                sendError(id, -32000, response.value("message").toString());
                return;
            }
            const auto result = response.value("result").toObject();
            const bool ok = result.value("ok").toBool();
            QString text = result.value("message").toString();
            const auto output = result.value("output").toObject();
            if (!output.isEmpty()) {
                const auto compact = QString::fromUtf8(QJsonDocument(output).toJson(QJsonDocument::Compact));
                text = text.isEmpty() ? compact : text + "\n" + compact;
            }
            sendResult(id, QJsonObject{
                {"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}},
                {"isError", !ok}});
        });
        return;
    }
    sendError(id, -32601, QStringLiteral("Method not found: ") + method);
}

void McpBridge::sendResult(const QJsonValue &id, const QJsonObject &result)
{
    const QJsonObject message{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}};
    emit responseLine(QJsonDocument(message).toJson(QJsonDocument::Compact));
}

void McpBridge::sendError(const QJsonValue &id, int code, const QString &message)
{
    const QJsonObject error{{"code", code}, {"message", message}};
    const QJsonObject response{{"jsonrpc", "2.0"}, {"id", id}, {"error", error}};
    emit responseLine(QJsonDocument(response).toJson(QJsonDocument::Compact));
}

QString McpBridge::resolveToolId(const QString &mcpName) const
{
    const auto found = m_toolIds.constFind(mcpName);
    if (found != m_toolIds.constEnd()) return *found;
    // Unknown name: pass it through unchanged. The control server resolves both
    // canonical ids and MCP names without trying to reverse a lossy mapping
    // (tool ids may contain underscores themselves).
    return mcpName;
}

void McpBridge::callControl(const QString &method, const QJsonObject &params, int timeoutMs,
                            const std::function<void(const QJsonObject &)> &done)
{
    struct CallState {
        bool done = false;
    };
    auto state = std::make_shared<CallState>();

    QFile runtime(mcpRuntimeFilePath());
    if (!runtime.open(QIODevice::ReadOnly)) {
        QFile marker(runtime.fileName()+".request");
        if (marker.open(QIODevice::WriteOnly|QIODevice::NewOnly)) marker.close();
        done(QJsonObject{{"ok", false}, {"message", QStringLiteral(
            "工作台 MCP 服务未开启：请先在主程序「设置 → MCP 服务…」中启用。")}});
        return;
    }
    const auto info = QJsonDocument::fromJson(runtime.readAll()).object();
    runtime.close();
    const QString server = info.value("server").toString();
    const QString token = info.value("token").toString();
    if (server.isEmpty() || token.isEmpty()) {
        done(QJsonObject{{"ok", false}, {"message", QStringLiteral("工作台 MCP 运行时文件无效，请在主程序重新开关 MCP 服务。")}});
        return;
    }

    auto *socket = new QLocalSocket(this);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    auto buffer = std::make_shared<QByteArray>();
    auto stage = std::make_shared<int>(0); // 0 = awaiting hello reply, 1 = awaiting response
    const int controlId = m_nextControlId++;

    auto complete = [this, state, socket, timer, done](const QJsonObject &response) {
        if (state->done) return;
        state->done = true;
        timer->stop();
        timer->deleteLater();
        if (socket->state() != QLocalSocket::UnconnectedState) socket->disconnectFromServer();
        socket->deleteLater();
        done(response);
        --m_inflight;
        emit idleChanged();
    };

    connect(socket, &QLocalSocket::connected, this, [socket, server, token, method, params, controlId, this] {
        Q_UNUSED(server);
        socket->write(encodeLine(QJsonObject{{"id", 0}, {"method", "hello"},
            {"params", QJsonObject{{"token", token}, {"client", m_clientLabel}}}}));
        socket->flush();
    });
    connect(socket, &QLocalSocket::readyRead, this,
            [socket, buffer, stage, method, params, controlId, complete] {
        buffer->append(socket->readAll());
        while (true) {
            const qsizetype newline = buffer->indexOf('\n');
            if (newline < 0) break;
            const QByteArray line = buffer->left(newline).trimmed();
            buffer->remove(0, newline + 1);
            if (line.isEmpty()) continue;
            const auto response = QJsonDocument::fromJson(line).object();
            if (*stage == 0) {
                if (!response.value("ok").toBool()) {
                    complete(QJsonObject{{"ok", false}, {"message", QStringLiteral("工作台拒绝了 MCP 桥的鉴权，请重新开关一次 MCP 服务。")}});
                    return;
                }
                *stage = 1;
                socket->write(encodeLine(QJsonObject{{"id", controlId}, {"method", method}, {"params", params}}));
                socket->flush();
            } else {
                complete(response);
                return;
            }
        }
    });
    connect(socket, &QLocalSocket::errorOccurred, this, [complete](QLocalSocket::LocalSocketError) {
        complete(QJsonObject{{"ok", false}, {"message", QStringLiteral(
            "无法连接工作台（请确认主程序正在运行并已开启 MCP 服务）。")}});
    });
    connect(socket, &QLocalSocket::disconnected, this, [complete] {
        complete(QJsonObject{{"ok", false}, {"message", QStringLiteral("与工作台的连接已断开。")}});
    });
    connect(timer, &QTimer::timeout, this, [complete] {
        complete(QJsonObject{{"ok", false}, {"message", QStringLiteral("等待工作台响应超时。")}});
    });

    ++m_inflight;
    emit idleChanged();
    timer->start(timeoutMs);
    socket->connectToServer(server);
}

int runMcpStdio(int &argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("OSMWorkbench"));
    QCoreApplication::setApplicationName(QStringLiteral("OSM Workbench"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1"));
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    McpBridge bridge;
    QObject::connect(&bridge, &McpBridge::responseLine, [](const QByteArray &line) {
        std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
        std::fputc('\n', stdout);
        std::fflush(stdout);
    });
    bool shuttingDown = false;
    auto maybeQuit = [&app, &bridge, &shuttingDown] {
        if (shuttingDown && bridge.idle()) app.quit();
    };
    QObject::connect(&bridge, &McpBridge::idleChanged, &app, [&maybeQuit] { maybeQuit(); });
    QObject::connect(&bridge, &McpBridge::shutdownRequested, &app, [&shuttingDown, &maybeQuit] {
        shuttingDown = true;
        maybeQuit();
    });
    std::thread reader([&bridge] {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            QMetaObject::invokeMethod(&bridge, "handleLine", Qt::QueuedConnection,
                                      Q_ARG(QByteArray, QByteArray::fromStdString(line)));
        }
        QMetaObject::invokeMethod(&bridge, "shutdownRequested", Qt::QueuedConnection);
    });
    const int code = app.exec();
    reader.join();
    return code;
}

} // namespace app
