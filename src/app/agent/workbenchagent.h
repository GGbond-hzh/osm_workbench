#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <functional>

class QAction;
class AppController;

namespace app {
class MapCanvasWidget;

// Native tools and commands contributed by successfully initialized plugins.
class WorkbenchAgent {
public:
    using Dispatch = std::function<void(const QString &)>;
    WorkbenchAgent(AppController *controller, MapCanvasWidget *canvas,
                   const QHash<QString, QAction *> &actions, Dispatch dispatch);
    QJsonArray tools() const;
    QJsonObject call(const QString &id, const QJsonObject &arguments = {}) const;

private:
    enum class Effect { Read, View, Edit, File, Plugin };
    struct Tool {
        QString id;
        QString title;
        Effect effect;
        QJsonObject outputs;
        QString plugin;
        QJsonObject inputs{};
        // Short description for planners / MCP clients: what the tool reads or does.
        QString summary;
        QString command{};
        QString providerFile{};
        QString method{};
    };
    bool available(const Tool &tool) const;
    const Tool *lookup(const QString &id) const;
    QList<Tool> catalog;
    AppController *controller;
    MapCanvasWidget *canvas;
    const QHash<QString, QAction *> &actions;
    Dispatch dispatch;
};
} // namespace app
