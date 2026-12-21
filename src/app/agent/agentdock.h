#pragma once
#include "agent/workbenchagent.h"
#include <QDockWidget>

namespace app {
class AgentDock final : public QDockWidget {
public:
    AgentDock(AppController *controller, MapCanvasWidget *canvas,
              const QHash<QString,QAction *> &actions,
              WorkbenchAgent::Dispatch dispatch, QWidget *parent);
    const WorkbenchAgent &agent() const { return engine; }
private:
    WorkbenchAgent engine;
};
}
