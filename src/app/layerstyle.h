// ============================================================================
// layerstyle.h —— 图层样式（符号系统）：把「写死的颜色数组」换成可配置的数据
// 所属：src/app（osm_workbench 可执行目标，GUI 与渲染线程共用）
//
// 作用：定义一套与主题无关的样式描述——每个要素类别的描边/填充、线宽、线型、
//       点符号、透明度，以及「单一符号 / 按类别」两种绘制口径；并提供内置
//       样式集（配色参考若干开源地图样式）与 JSON 序列化，供工程文件持久化。
// 思路：
//   · 类别口径与 MapFeature::Style 完全一致（八类，下标相同）。样式按同一口径
//     分类，图例上看到的类别与地图上实际画出来的分组永远不会错位；
//   · 样式对象只描述「长什么样」，不含任何几何或画刷缓存，因此可以在渲染线程
//     安全共享（以 shared_ptr<const LayerStyle> 传递）；
//   · 预设只存 id：未自定义的样式在渲染时按当前主题重新解析颜色，切到深色
//     主题不会留下一片浅色描边；一旦用户改过颜色（customized），就以用户值为准；
//   · 样式集配色取自开源地图样式（OSM Carto / OSM Bright / Positron /
//     Dark Matter）的公开配色，数值为接近该风格的近似值，不做逐层复刻。
// 调用：app/maprenderer、app/mapoverview（绘制）、app/ui/dialogs/
//       layerpropertiesdialog（编辑）、osm::project（持久化）。
// 文档：docs/design/layer-styling.md
// ============================================================================

#pragma once

#include <QColor>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <array>
#include <memory>

namespace app {

/**
 * 要素类别数量，取值与 MapFeature::Style 的枚举顺序一一对应：
 * 0 Land 用地、1 Water 水域、2 Building 建筑、3 Generic 其他、
 * 4 Waterway 水道、5 Railway 铁路、6 Road 道路、7 MajorRoad 主干道。
 * 这里不直接引用 MapFeature::Style 是为了避免 mapscene.h ↔ layerstyle.h 的
 * 循环包含；两处的一致性由 tst_layerstyle 的静态断言守住。
 */
inline constexpr int kStyleCategoryCount = 8;

/** 单个符号：一条线/一个面/一个点怎么画。 */
struct StyleSymbol
{
    QColor stroke{QStringLiteral("#a4a6a7")};  ///< 描边色
    QColor fill{QStringLiteral("#e8e9df")};    ///< 填充色（filled == false 时忽略）
    bool filled = false;                        ///< 面是否填充
    double width = 0.8;                         ///< 线宽（屏幕像素，cosmetic）
    Qt::PenStyle lineStyle = Qt::SolidLine;
    double pointSize = 2.0;                     ///< 点符号直径（屏幕像素）
    double opacity = 1.0;                       ///< 0..1，叠加到颜色 alpha 上
    bool visible = true;                        ///< 该类要素是否绘制

    bool operator==(const StyleSymbol &other) const;
    bool operator!=(const StyleSymbol &other) const { return !(*this == other); }
    QJsonObject toJson() const;
    static StyleSymbol fromJson(const QJsonObject &object, const StyleSymbol &fallback = {});
};

/** 绘制口径：单一符号（所有要素同一种样式）/ 按类别（八类各自一种样式）。 */
enum class SymbolMode
{
    Single,
    Categorized,
};

/**
 * 一个图层的完整样式。
 *
 * 刻意不写自定义构造函数：默认构造出的符号是「中性灰」，要拿到与改版前一致
 * 的观感请用 defaultLayerStyle()。这样 LayerStyle 仍是聚合体，拷贝/比较都简单，
 * 也避免默认构造与 defaultLayerStyle() 互相调用。
 */
struct LayerStyle
{
    SymbolMode mode = SymbolMode::Categorized;
    StyleSymbol single;                                  ///< Single 模式使用的符号
    std::array<StyleSymbol, kStyleCategoryCount> categories{};  ///< Categorized 模式
    StyleSymbol point;                                   ///< 节点符号

    /** 样式集 id（见 stylePresets）；空表示内置默认。 */
    QString presetId;
    /**
     * 用户是否改过颜色/线宽等具体数值。为 true 时渲染不再按主题重新解析预设，
     * 否则「切到深色主题后自己挑的颜色被换掉」会显得像 bug。
     */
    bool customized = false;

    QString legendLabel;   ///< 图例里的名称（ArcGIS：Label appearing next to the symbol）
    QString description;   ///< 图例附加说明
    double opacity = 1.0;  ///< 图层整体透明度
    /** 可见缩放范围：0 表示该端不限制（与 ArcGIS 的 scale range 同义）。 */
    double minZoom = 0.0;
    double maxZoom = 0.0;

    bool operator==(const LayerStyle &other) const;
    bool operator!=(const LayerStyle &other) const { return !(*this == other); }

    /** 当前口径下某一类要素实际使用的符号。 */
    const StyleSymbol &symbol(int category) const;

    QJsonObject toJson() const;
    /** 宽容解析：未知字段忽略，非法值回退到内置默认，绝不因样式损坏而打不开工程。 */
    static LayerStyle fromJson(const QJsonObject &object);
};

/** 内置默认样式（与改版前的硬编码配色一致，按主题区分）。 */
LayerStyle defaultLayerStyle(bool dark = false);

/** 按主题把「未自定义」的样式解析成具体颜色；已自定义的原样返回。 */
LayerStyle resolveLayerStyle(const LayerStyle &style, bool dark);

/** 八类要素的显示名（下标同 MapFeature::Style）。 */
QString styleCategoryName(int category);
/** 线型的显示名与互转（下拉框用）。 */
QString penStyleName(Qt::PenStyle style);
QVector<Qt::PenStyle> penStyles();

/** 一个内置样式集：id 稳定、可写进工程文件，名称与出处用于界面显示。 */
struct StylePreset
{
    QString id;
    QString name;
    QString attribution;  ///< 出处与许可说明，显示在对话框底部
    LayerStyle style;
};

/** 当前主题下可选的样式集（第一项是内置默认）。 */
QVector<StylePreset> stylePresets(bool dark);
/** 按 id 取样式集；找不到返回内置默认并置 found=false。 */
LayerStyle presetStyle(const QString &id, bool dark, bool *found = nullptr);

/** 便利构造：一份样式深拷贝后改一个类别的符号（对话框编辑分类时用）。 */
LayerStyle withSymbol(const LayerStyle &style, int category, const StyleSymbol &symbol);

/** 渲染用的不透明拷贝指针，便于在渲染线程安全共享。 */
using LayerStylePtr = std::shared_ptr<const LayerStyle>;

inline LayerStylePtr makeStylePtr(const LayerStyle &style)
{
    return std::make_shared<const LayerStyle>(style);
}

} // namespace app
