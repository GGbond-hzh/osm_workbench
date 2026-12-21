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

// Only these capabilities can be expressed. File writes, deletion, data edits,
// shell execution and remote calls have no execution path in this registry.
class WorkbenchAgent {
public:
    using Dispatch = std::function<void(const QString &)>;
    WorkbenchAgent(AppController *controller, MapCanvasWidget *canvas,
                   const QHash<QString, QAction *> &actions, Dispatch dispatch);
    QJsonArray tools() const;
    QJsonObject call(const QString &id, const QJsonObject &arguments = {}) const;
    QJsonObject preview(const QStringList &plan) const;
    QJsonObject executePlan(const QStringList &plan) const;

private:
    enum class Effect { Read, View, Dialog };
    struct Tool {
        QString id;
        QString title;
        Effect effect;
        QJsonObject outputs;
        QString plugin;
        QJsonObject inputs{};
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
