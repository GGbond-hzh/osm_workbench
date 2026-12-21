#include "agent/agentdock.h"

#include "agent/plannerdialog.h"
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
    auto *help = new QLabel("AI 工作台 · 支持 OpenAI、DeepSeek 和兼容服务\n先描述目标，再核对模型给出的操作。");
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
    input->setPlaceholderText("输入需求，按回车进入 AI 规划");
    input->setMaxLength(512);
    layout->addWidget(input);
    auto *buttons = new QHBoxLayout;
    auto *tools = new QPushButton("可用工具");
    auto *execute = new QPushButton("AI 规划…");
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
            lines << QString("【%1】%2").arg(title,t["title"].toString());
        }
        history->appendPlainText(lines.join("\n"));
    });
    auto *planner = new PlannerDialog(engine,controller,canvas,this);
    auto submit = [input,planner] {
        if (planner->isVisible()) {
            planner->raise();
            planner->activateWindow();
            return;
        }
        planner->prepare(input->text().trimmed());
    };
    connect(planner,&QDialog::accepted,this,[input,history,planner] {
        history->appendPlainText(planner->resultMessage());
        input->clear();
    });
    connect(input,&QLineEdit::returnPressed,this,submit);
    connect(execute,&QPushButton::clicked,this,submit);
}
} // namespace app
