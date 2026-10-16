// ============================================================================
// core/feature/Feature.h —— 要素：FeatureId + Geometry + 属性值
//
// 职责：数据模型的基本单元。属性值按索引与 VectorLayer 持有的 Fields 对齐，
//       Feature 本身不持有字段定义（百万级要素时省下每要素一份 schema 拷贝，
//       与 QGIS 的 QgsFeature 一致）。
// NULL 约定：属性里的无效 QVariant 表示 NULL（与 Fields::convertValue 一致），
//       与空字符串/0 严格区分。
// 线程安全：id 与属性操作无限制；含几何的 Feature 不跨线程裸传（Geometry
//       的 GEOS 亲和限制，见 Geometry.h），worker → GUI 边界由 VectorLayer
//       负责序列化。
// ============================================================================

#pragma once

#include "FeatureId.h"
#include "data/geometry/Geometry.h"

#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>
#include <QtCore/qvariant.h>
#include <QtCore/qvector.h>

#include <utility>

namespace core {

class Fields;   // 属性按名称访问时才需要；Feature 不持有字段定义

class Feature
{
public:
    Feature() = default;

    FeatureId id() const { return mId; }
    void setId(FeatureId id) { mId = id; }
    /** 是否持有有效 id（!= kNullId）。 */
    bool isValid() const { return !mId.isNull(); }

    // ---- 几何（值语义；线程亲和限制见 Geometry.h） ----
    bool hasGeometry() const { return !mGeometry.isNull(); }
    const Geometry &geometry() const { return mGeometry; }
    void setGeometry(const Geometry &geometry) { mGeometry = geometry; }
    void setGeometry(Geometry &&geometry) { mGeometry = std::move(geometry); }
    /** 取走几何（move）：写入 Provider 前把大几何移出要素，避免一次深拷贝。 */
    Geometry takeGeometry() { return std::move(mGeometry); }
    void clearGeometry() { mGeometry = Geometry(); }

    // ---- 属性（按索引与 VectorLayer 的 Fields 对齐） ----
    QVector<QVariant> &attributes() { return mAttributes; }
    const QVector<QVariant> &attributes() const { return mAttributes; }

    /** 按索引取属性；越界返回无效 QVariant（即 NULL）。 */
    QVariant attribute(int index) const;
    /** 按名称取属性（需外部 Fields 做名称→索引）；名称不存在返回无效 QVariant。 */
    QVariant attribute(const QString &name, const Fields &fields) const;
    /** 按索引设属性；越界自动扩充，中间位置填无效 QVariant（与 QGIS 一致）。 */
    void setAttribute(int index, const QVariant &value);
    void setAttributes(const QVector<QVariant> &attributes) { mAttributes = attributes; }
    void clearAttributes() { mAttributes.clear(); }

    /** 比较 id + 属性 + 几何（几何按拓扑相等）。 */
    bool operator==(const Feature &other) const;
    bool operator!=(const Feature &other) const { return !(*this == other); }

private:
    FeatureId mId;
    Geometry mGeometry;
    QVector<QVariant> mAttributes;
};

} // namespace core

Q_DECLARE_METATYPE(core::Feature)
