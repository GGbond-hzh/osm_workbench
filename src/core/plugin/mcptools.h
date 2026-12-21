#pragma once
#include <QJsonObject>
#include <QList>

namespace core::plugin {
// Optional supplement to registerFeature(). All fields are required, specified
// as primitive type names or schemas in the same subset used by WorkbenchAgent.
struct McpToolV1 {
    QString name, title, description;
    QJsonObject inputs, outputs;
};
struct McpToolsV1 {
    virtual ~McpToolsV1() = default;
    virtual QList<McpToolV1> mcpTools() const = 0;
    virtual QString callMcp(const QString &name, const QJsonObject &arguments, QJsonObject &output) = 0;
};
}
