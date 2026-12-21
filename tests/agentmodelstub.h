#pragma once
#include <QComboBox>
#include <QDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QTcpServer>
#include <QTcpSocket>

// A loopback-only Chat Completions endpoint. It never contacts a model provider.
class AgentModelStub : public QTcpServer {
public:
    QStringList steps;
    QString overrideContent;
    QByteArray headers, body;
    bool hold = false;
    int requests = 0;
    AgentModelStub() {
        connect(this,&QTcpServer::newConnection,this,[this] {
            auto *socket = nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,socket,[this,socket,buffer=QByteArray()]() mutable {
                buffer.append(socket->readAll());
                const auto end = buffer.indexOf("\r\n\r\n");
                if (end<0) return;
                const auto head = buffer.left(end).toLower();
                int length = -1;
                for (const auto &line : head.split('\n'))
                    if (line.startsWith("content-length:")) length = line.mid(15).trimmed().toInt();
                if (length<0 || buffer.size()<end+4+length) return;
                headers = head;
                body = buffer.mid(end+4,length);
                ++requests;
                if (hold) return;
                const QJsonObject plan{{"steps",QJsonArray::fromStringList(steps)}};
                const auto text = overrideContent.isEmpty()
                    ? QString::fromUtf8(QJsonDocument(plan).toJson(QJsonDocument::Compact)) : overrideContent;
                const QJsonObject message{{"content",text},{"reasoning_content","hidden"}};
                const QJsonObject choice{{"message",message},{"finish_reason","stop"}};
                const QJsonObject result{{"choices",QJsonArray{choice}}};
                const auto bytes = QJsonDocument(result).toJson();
                socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(bytes.size())+"\r\n\r\n"+bytes);
                socket->disconnectFromHost();
            });
        });
    }

    bool configure(QDialog *dialog) {
        if (!listen(QHostAddress::LocalHost)) return false;
        dialog->findChild<QComboBox *>("PlannerProvider")->setCurrentIndex(2);
        dialog->findChild<QLineEdit *>("PlannerEndpoint")->setText(
            QString("http://127.0.0.1:%1/v1").arg(serverPort()));
        dialog->findChild<QLineEdit *>("PlannerModel")->setText("test-chat");
        dialog->findChild<QLineEdit *>("PlannerKey")->setText("test-secret");
        return true;
    }
};
