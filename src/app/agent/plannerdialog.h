#pragma once
#include "agent/workbenchagent.h"
#include <QDialog>
#include <QNetworkAccessManager>

class QLineEdit;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace app {
class PlannerDialog final : public QDialog {
public:
    PlannerDialog(const WorkbenchAgent &agent, AppController *controller,
                  MapCanvasWidget *canvas, QWidget *parent);
    void prepare(const QString &instruction);
    QString resultMessage() const { return completed; }

private:
    void invalidate();
    void send();
    void receive(const QByteArray &bytes);
    void execute();
    void updatePayload();
    const WorkbenchAgent &engine;
    QNetworkAccessManager network;
    QNetworkReply *pending = nullptr;
    QLineEdit *endpoint, *model, *key, *request;
    QPushButton *submit, *apply, *stop;
    QPlainTextEdit *payload, *planView;
    QLabel *status;
    QStringList plan;
    QString completed;
};
} // namespace app
