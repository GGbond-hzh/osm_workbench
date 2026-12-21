#include "agent/agentdock.h"

#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace app {
AgentDock::AgentDock(AppController *controller, MapCanvasWidget *canvas,
                     const QHash<QString,QAction *> &actions,
                     WorkbenchAgent::Dispatch dispatch, QWidget *parent)
    : QDockWidget("工作台助手", parent), engine(controller,canvas,actions,std::move(dispatch))
{
    setObjectName("AgentDock");
    auto *body = new QWidget(this);
    auto *layout = new QVBoxLayout(body);
    auto *help = new QLabel("本地中文指令 · 不联网\n可读取选区、调整视图或打开已授权的插件窗口。");
    help->setWordWrap(true);
    layout->addWidget(help);
    auto *history = new QPlainTextEdit;
    history->setObjectName("AgentHistory");
    history->setReadOnly(true);
    history->setMaximumBlockCount(120);
    history->setPlaceholderText("试试「查看工作区」或「查看选区并放大一级」");
    layout->addWidget(history,1);
    auto *input = new QLineEdit;
    input->setObjectName("AgentInput");
    input->setPlaceholderText("输入指令，按回车执行");
    input->setMaxLength(128);
    layout->addWidget(input);
    auto *buttons = new QHBoxLayout;
    auto *tools = new QPushButton("可用工具");
    auto *execute = new QPushButton("执行");
    buttons->addWidget(tools);
    buttons->addWidget(execute);
    layout->addLayout(buttons);
    setWidget(body);
    connect(tools,&QPushButton::clicked,this,[this,history] {
        QStringList lines;
        for (const auto &item : engine.tools()) {
            const auto t = item.toObject();
            const auto effect = t["effect"].toString();
            const auto title = effect=="read" ? "只读" : effect=="view" ? "视图" : "插件窗口";
            lines << QString("【%1】%2").arg(title,t["phrases"].toArray().first().toString());
        }
        history->appendPlainText(lines.join("\n"));
    });
    auto submit = [this,input,history] {
        const auto text = input->text().trimmed();
        if (text.isEmpty()) return;
        history->appendPlainText("› "+text);
        input->clear();
        const auto result = engine.run(text);
        history->appendPlainText(result["message"].toString());
    };
    connect(input,&QLineEdit::returnPressed,this,submit);
    connect(execute,&QPushButton::clicked,this,submit);
}
} // namespace app
