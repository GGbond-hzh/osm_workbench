#pragma once
#include "data/osm/osmdata.h"
#include <QPointF>
#include <memory>
namespace app {
// id == 0 creates a new feature; existing IDs are never reassigned.
struct EditRequest {
    int type = 0; // node=0, way=1, existing relation=2
    qint64 id = 0;
    double lon = 0, lat = 0;
    QVector<osm::Tag> tags;
    QVector<qint64> nodeIds;
    QVector<osm::RelationMember> members;
    QVector<QPointF> coordinates; // alternative to node IDs, for new ways only
    bool area = false;
    bool deleteNode = false; // remove an existing node and its valid way references
};
struct EditResult {
    std::shared_ptr<osm::OsmData> data;
    qint64 id = 0;
    QString error;
};
EditResult applyEdit(const osm::OsmData &source, const EditRequest &request);
}
