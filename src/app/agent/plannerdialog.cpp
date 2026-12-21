#include "agent/plannerdialog.h"
#include "appcontroller.h"
#include "ui/widgets/mapcanvaswidget.h"

#include <QFormLayout>
#include <QComboBox>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace app {
namespace {
constexpr int maxReply = 256 * 1024;

QUrl chatEndpoint(const QString &address)
{
    QUrl url(address.trimmed(), QUrl::StrictMode);
    const bool local = QStringList{"localhost","127.0.0.1","::1"}.contains(url.host());
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()
        || url.hasQuery() || url.hasFragment()
        || (url.scheme()!="https" && !(local && url.scheme()=="http"))) return {};
    QString path = url.path();
    while (path.endsWith('/')) path.chop(1);
    if (path.isEmpty() && url.host()!="api.deepseek.com") path = "/v1";
    if (!path.endsWith("/chat/completions")) path += "/chat/completions";
    url.setPath(path);
    return url;
}
}

PlannerDialog::PlannerDialog(const WorkbenchAgent &agent, AppController *controller,
                             MapCanvasWidget *canvas, QWidget *parent)
    : QDialog(parent), engine(agent)
{
    setObjectName("AgentPlanner");
    setWindowTitle("工作台助手 · AI 规划");
    resize(570,570);
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    auto *provider = new QComboBox;
    provider->setObjectName("PlannerProvider");
    provider->addItems({"OpenAI","DeepSeek","自定义 · OpenAI 兼容"});
    form->addRow("服务商",provider);
    auto field = [form](const QString &name, const QString &title, const QString &hint) {
        auto *edit = new QLineEdit;
        edit->setObjectName(name);
        edit->setPlaceholderText(hint);
        form->addRow(title,edit);
        return edit;
    };
    endpoint = field("PlannerEndpoint","接口地址","https://服务地址/v1 或完整的 Chat Completions 地址");
    model = field("PlannerModel","模型","服务商提供的模型名");
    key = field("PlannerKey","API Key","本机服务可留空，仅在本次运行中使用");
    key->setEchoMode(QLineEdit::Password);
    request = field("PlannerInstruction","本次指令","例如 先看看选区，把它移到屏幕中央，再放大两级");
    request->setMaxLength(512);
    layout->addLayout(form);
    auto *notice = new QLabel("点击发送后，接口会收到下方请求正文，可能产生费用。密钥仅用于请求头。请核对地址，避免在指令里填写隐私信息。");
    notice->setWordWrap(true);
    layout->addWidget(notice);
    payload = new QPlainTextEdit;
    payload->setObjectName("PlannerPayload");
    payload->setReadOnly(true);
    layout->addWidget(payload,1);
    auto *actions = new QHBoxLayout;
    submit = new QPushButton("发送并规划");
    submit->setObjectName("PlannerSend");
    stop = new QPushButton("停止");
    stop->setObjectName("PlannerStop");
    actions->addWidget(submit);
    actions->addWidget(stop);
    actions->addStretch();
    layout->addLayout(actions);
    status = new QLabel;
    status->setObjectName("PlannerStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);
    planView = new QPlainTextEdit;
    planView->setObjectName("PlannerSteps");
    planView->setReadOnly(true);
    planView->setPlaceholderText("模型只能建议工具顺序。工作台会逐项检查，确认前不执行。");
    layout->addWidget(planView,1);
    auto *footer = new QHBoxLayout;
    auto *close = new QPushButton("关闭");
    apply = new QPushButton("确认执行");
    apply->setObjectName("PlannerApply");
    footer->addStretch();
    footer->addWidget(close);
    footer->addWidget(apply);
    layout->addLayout(footer);
    for (auto *button : {submit,stop,close,apply}) button->setAutoDefault(false);
    connect(endpoint,&QLineEdit::textChanged,key,&QLineEdit::clear);
    auto selectProvider = [this](int index) {
        key->clear();
        endpoint->setReadOnly(index!=2);
        endpoint->setText(index==0 ? "https://api.openai.com/v1" :
                          index==1 ? "https://api.deepseek.com" : "");
        model->setText(index==0 ? "gpt-5-mini" : index==1 ? "deepseek-flash" : "");
    };
    connect(provider,&QComboBox::currentIndexChanged,this,selectProvider);
    selectProvider(0);
    for (auto *edit : {endpoint,model,key,request})
        connect(edit,&QLineEdit::textChanged,this,[this] { invalidate(); updatePayload(); });
    auto changed = [this] {
        if (!isVisible() && !pending && plan.isEmpty()) return;
        invalidate();
        updatePayload();
        status->setText("工作区或选区已变化，请重新规划。");
    };
    connect(controller,&AppController::busyChanged,this,changed);
    connect(controller,&AppController::layersChanged,this,changed);
    connect(canvas,&MapCanvasWidget::selectionChanged,this,changed);
    connect(submit,&QPushButton::clicked,this,&PlannerDialog::send);
    connect(stop,&QPushButton::clicked,this,[this] { invalidate(); status->setText("已停止。"); });
    connect(close,&QPushButton::clicked,this,&QDialog::reject);
    connect(apply,&QPushButton::clicked,this,&PlannerDialog::execute);
    connect(this,&QDialog::finished,this,[this] { invalidate(); request->clear(); });
}

void PlannerDialog::prepare(const QString &instruction)
{
    invalidate();
    completed.clear();
    request->setText(instruction);
    updatePayload();
    show();
    raise();
    request->setFocus();
}

void PlannerDialog::invalidate()
{
    if (pending) {
        auto *reply = pending;
        pending = nullptr;
        reply->abort();
    }
    plan.clear();
    planView->clear();
    status->clear();
    submit->setEnabled(true);
    apply->setEnabled(false);
    stop->setEnabled(false);
}

void PlannerDialog::updatePayload()
{
    QJsonArray tools;
    for (const auto &value : engine.tools()) {
        const auto t = value.toObject();
        tools.append(QJsonObject{{"id",t["id"]},{"action",t["title"]},
                                 {"effect",t["effect"]}});
    }
    const QString rules =
        "你是地图工作台的中文指令规划器。仅使用给出的工具 ID。只返回 JSON 对象，"
        "格式为 {\"steps\":[\"selection.read\",\"selection.focus\"]}。"
        "按用户要求排序，重复放大或缩小可重复对应 ID，总计最多六步。"
        "定位前先读取选区。插件只会打开窗口且只能放在最后一步。"
        "不要执行指令或提供参数。无法完整满足、含糊、修改数据或外发时返回 {\"steps\":[]}。";
    const auto list = QString::fromUtf8(QJsonDocument(tools).toJson(QJsonDocument::Compact));
    const QJsonArray messages{
        QJsonObject{{"role","system"},{"content",rules+"\n"+list}},
        QJsonObject{{"role","user"},{"content",request->text().trimmed()}}};
    const QJsonObject body{{"model",model->text().trimmed()},{"messages",messages},{"stream",false}};
    payload->setPlainText(QString::fromUtf8(QJsonDocument(body).toJson()));
}

void PlannerDialog::send()
{
    invalidate();
    const auto url = chatEndpoint(endpoint->text());
    if (url.isEmpty() || model->text().trimmed().isEmpty() || request->text().trimmed().isEmpty()) {
        status->setText("请填写 HTTPS 接口、模型名和指令。本机回环地址可用 HTTP。");
        return;
    }
    const auto token = key->text().trimmed().toUtf8();
    if (token.isEmpty() && endpoint->isReadOnly()) {
        status->setText("请填写所选服务商的 API Key。");
        return;
    }
    if (token.contains('\r') || token.contains('\n')) {
        status->setText("密钥格式无效。");
        return;
    }
    QNetworkRequest req(url);
    req.setTransferTimeout(45000);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
    req.setAttribute(QNetworkRequest::CookieLoadControlAttribute,QNetworkRequest::Manual);
    req.setAttribute(QNetworkRequest::CookieSaveControlAttribute,QNetworkRequest::Manual);
    req.setHeader(QNetworkRequest::ContentTypeHeader,"application/json");
    if (!token.isEmpty()) req.setRawHeader("Authorization","Bearer "+token);
    submit->setEnabled(false);
    stop->setEnabled(true);
    status->setText("等待模型返回工具顺序…");
    auto *reply = network.post(req,payload->toPlainText().toUtf8());
    pending = reply;
    reply->setReadBufferSize(maxReply+1);
    QTimer::singleShot(60000,reply,[reply] { if (reply->isRunning()) reply->abort(); });
    connect(reply,&QNetworkReply::readyRead,this,[reply] {
        if (reply->bytesAvailable()>maxReply) reply->abort();
    });
    connect(reply,&QNetworkReply::finished,this,[this,reply] {
        reply->deleteLater();
        if (reply!=pending) return;
        pending = nullptr;
        submit->setEnabled(true);
        stop->setEnabled(false);
        const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error()!=QNetworkReply::NoError || code!=200 || reply->bytesAvailable()>maxReply) {
            status->setText(code && code!=200 ? QString("请求失败（HTTP %1），请核对接口和授权。").arg(code)
                                              : QString("连接失败、超时或响应过大。"));
            return;
        }
        receive(reply->readAll());
    });
}

void PlannerDialog::receive(const QByteArray &bytes)
{
    const auto choices = QJsonDocument::fromJson(bytes).object().value("choices").toArray();
    const auto choice = choices.isEmpty() ? QJsonObject{} : choices.first().toObject();
    const auto message = choice.value("message").toObject();
    auto content = message.value("content").toString().trimmed();
    // Some compatible models wrap the single JSON result in a Markdown fence.
    if (content.endsWith("```") && (content.startsWith("```json\n") || content.startsWith("```\n")))
        content = content.mid(content.indexOf('\n')+1).chopped(3).trimmed();
    const auto decoded = QJsonDocument::fromJson(content.toUtf8()).object();
    const auto steps = decoded.value("steps");
    if (choice.value("finish_reason").toString("stop")!="stop"
        || !message.value("tool_calls").toArray().isEmpty()
        || !message.value("refusal").toString().isEmpty()
        || message.value("function_call").isObject()
        || decoded.size()!=1 || !steps.isArray() || steps.toArray().size()>6) {
        status->setText("模型返回的计划格式无效，未执行。");
        return;
    }
    QStringList ids;
    for (const auto &item : steps.toArray()) ids.append(item.toString());
    if (ids.isEmpty()) {
        status->setText("模型未找到能完成这条指令的工具。请换个说法或查看可用工具。");
        return;
    }
    const auto check = engine.preview(ids);
    if (!check["ok"].toBool()) {
        status->setText(check["message"].toString());
        return;
    }
    plan = ids;
    planView->setPlainText(check["message"].toString());
    status->setText("请核对以下操作，确认后按顺序执行。");
    apply->setEnabled(true);
}

void PlannerDialog::execute()
{
    const auto approved = plan;
    invalidate();
    const auto result = engine.executePlan(approved);
    if (!result["ok"].toBool()) {
        status->setText(result["message"].toString());
        return;
    }
    completed = "› "+request->text()+"\n"+result["message"].toString();
    accept();
}
} // namespace app
