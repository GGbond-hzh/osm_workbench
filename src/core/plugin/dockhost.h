#pragma once
#include <QList>
#include <functional>

class QDockWidget;
class QWidget;

namespace core::plugin {
// Optional widget extension. Factories run after plugin discovery, before layout restore.
struct DockHost {
    struct Contribution {
        std::function<QDockWidget *(QWidget *)> create;
        std::function<void()> refreshSelection;
    };
    virtual ~DockHost() = default;
    QList<Contribution> docks;
};
}
