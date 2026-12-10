// ============================================================================
// presetcatalog.h —— 地物预设：一条地物是什么、写哪些标签、能填哪些字段
// 所属：src/app/preset（osm_workbench 可执行目标）
//
// 作用：把「水体 / 建筑 / 林地 / 主干道……」这些地物描述成纯数据，并提供
//       四件纯函数能力：解析内置 JSON、按几何筛选、按标签反查、把预设合并
//       进现有标签。
// 思路：
//   · 刻意不依赖 QtWidgets，也不认识 MapCanvasWidget::Tool——几何用位掩码
//     （Point/Line/Area）表达，界面侧把 (type, area) 换算成位掩码再来问，
//     这样数据层可以被单元测试直接驱动；
//   · 反查用「固定标签命中率」打分而不是等值比较：真实 OSM 数据几乎总带
//     name/source，等值匹配会全部失配；
//   · 合并只做两件事：清掉「值仍等于旧预设默认值」的旧固定键、写入新固定键。
//     用户手工改过的值一律保留并记进 notes——宁可少删，也不能吃掉用户数据。
// 调用：ui/widgets/presetbar、ui/docks/editordock、mainwindow；
//       tests/tst_presetcatalog 直接构造 Catalog 断言规则。
// 数据：resources/presets/features.json，经 presets.qrc 编为 :/presets/features.json
// ============================================================================

#pragma once

#include "data/osm/element.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

namespace app {
namespace preset {

// 字段控件类型。只做这四种：覆盖名称/类型/数值/是-否四类输入，
// 再多的控件（日期、多选）等真实需求出现再加，不预先设计。
enum class FieldType {
    Text,
    Enum,
    Number,
    Check,
};

// 允许的几何类型。位掩码而不是枚举列表：一条预设可以同时允许线与面
// （例如「围墙」既能画线也能画面），用位运算判断比穷举组合清爽。
enum GeometryFlag : quint8 {
    Point = 1,
    Line = 2,
    Area = 4,
    LineOrArea = Line | Area,
};

inline constexpr double kIdentifyThreshold = 0.6;

// 位掩码 → 中文几何名。声明放在这里而不是文件末尾：Preset::geometryText()
// 的 inline 成员函数体要用它，而类内定义的函数体只能看到「之前」声明的名字。
QString geometryText(quint8 geometry);          // "点" / "线" / "面" / "线或面"

struct Field
{
    QString key;          // OSM 标签键，如 "height"
    QString label;        // 界面显示名，如 "建筑高度"
    FieldType type = FieldType::Text;
    QStringList options;  // Enum 的候选值
    bool required = false;
    QString defaultValue; // 新建时的初值（Check 用 "yes"）
    QString unit;         // 仅用于提示，如 "m"
    QString placeholder;
};

struct Preset
{
    QString id;                // 稳定 id："water"、"building"
    QString name;              // "水体"
    QString group;             // 分组："水系 / 建筑与设施 / 植被与土地 / 交通 / 其他"
    quint8 geometry = Area;    // GeometryFlag 的位或
    QVector<osm::Tag> tags;    // 固定标签
    QVector<Field> fields;     // 可编辑字段
    int styleCategory = 3;     // 对应 MapFeature::Style 的 0..7 下标
    QString icon;              // 预留：图标资源名
    QStringList aliases;       // 搜索别名："湖"、"pond"

    /** 这条预设是否允许该几何：(kind, area) 的语义与 MapCanvasWidget 一致。 */
    bool supports(int kind, bool area) const;
    /** "点" / "线" / "面" / "线或面"，下拉里标在名称后面。 */
    QString geometryText() const { return preset::geometryText(geometry); }
    /** "natural=water" 形式，给下拉右侧的灰色小字与搜索用。 */
    QString tagSummary() const;
    const Field *field(const QString &key) const;
};

struct Catalog
{
    QVector<Preset> presets;

    bool isEmpty() const { return presets.isEmpty(); }
    const Preset *byId(const QString &id) const;
    /** 某几何下可用的预设（保持 JSON 顺序，界面直接照此排列）。kind < 0 表示不过滤。 */
    QVector<const Preset *> forGeometry(int kind, bool area) const;
    /** 名称/别名/id/标签键的子串匹配，空串返回全部。 */
    QVector<const Preset *> search(const QString &query) const;
    /**
     * 按标签反查预设。返回 nullptr 表示「未识别」（无固定标签的兜底预设不参与）。
     * 打分（按固定标签数归一化）：值相同 1.0；键相同且值是该预设自己的候选值
     * 0.8；键相同但值不认识 0.15；缺键 0。低于 kIdentifyThreshold 判为未识别。
     * confidence 无论是否命中都会回填最高分，界面可显示「未识别（0.42）」。
     */
    const Preset *identify(const QVector<osm::Tag> &tags, double *confidence = nullptr) const;
    /** 数据自检：重复 id、空名称、未知几何、固定标签为空等，返回可读问题列表。 */
    QStringList problems() const;
};

/** 解析预设 JSON。解析失败返回空 Catalog 并在 error 里给出原因。 */
Catalog parseCatalog(const QByteArray &json, QString *error = nullptr);
/** 内置预设（首次调用解析 :/presets/features.json 并缓存）。 */
const Catalog &builtinCatalog();
/** 内置预设解析失败的原因，成功时为空串。 */
QString builtinCatalogError();

/** 换地物/新建要素时把预设写进标签的结果。 */
struct MergeResult
{
    QVector<osm::Tag> tags;
    QStringList notes; // 需要提示用户的事项（例如「保留了手工修改的 building=house」）
};

/**
 * 把 preset 合并进 current。
 * previous 为要素当前所属的地物（新建时为 nullptr）：只清理 previous 的固定键，
 * 且仅当该键的值仍等于 previous 的默认值——用户改过就保留并写进 notes。
 */
MergeResult mergePreset(const Preset *preset, const Preset *previous,
                        const QVector<osm::Tag> &current);

// ---- 标签键值小工具（合并、界面、测试共用同一份实现）----
QString tagValue(const QVector<osm::Tag> &tags, const QString &key);
/** 写一个键：值为空时删除该键。返回是否真的发生了变化。 */
bool setTagValue(QVector<osm::Tag> &tags, const QString &key, const QString &value);
/** 标签合法性：键非空、不含空格与 '='。 */
bool validTagKey(const QString &key);

// ---- 几何与类别的字符串互转（JSON 与界面共用）----
QString geometryId(quint8 geometry);            // "point" / "line" / "area" / "line-area"
quint8 geometryFromId(const QString &id);       // 未知返回 0
QString styleCategoryId(int category);          // 0..7 → "land" / "water" / …
int styleCategoryFromId(const QString &id, int fallback = 3);

} // namespace preset
} // namespace app
