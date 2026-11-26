#include "layerstyle.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace app {
namespace {

// ---- 内置默认配色 -----------------------------------------------------------
// 取值与改版前 maprenderer.cpp 里那两个写死的数组一致（含 .darker(110) 的
// 结果），这样「不改任何设置」的老用户看到的还是同一张图。
struct CategoryColors
{
    const char *fill;
    const char *stroke;
    double width;
    bool filled;
};

struct Palette
{
    std::array<CategoryColors, kStyleCategoryCount> categories;
    const char *point;
};

const Palette kDefaultLight{ {{
    { "#d8e8cb", "#c4d3b9", 0.8, true },   // Land
    { "#aad3e5", "#9bc0d0", 0.8, true },   // Water
    { "#d9c5b6", "#b6a393", 0.8, true },   // Building
    { "#e8e9df", "#a4a6a7", 0.8, true },   // Generic
    { "#000000", "#78b8d5", 1.3, false },  // Waterway
    { "#000000", "#777777", 0.8, false },  // Railway
    { "#000000", "#ffffff", 1.6, false },  // Road
    { "#000000", "#f4bd6b", 2.5, false },  // MajorRoad
}}, "#487c95" };

const Palette kDefaultDark{ {{
    { "#294339", "#253d34", 0.8, true },
    { "#244d68", "#21465f", 0.8, true },
    { "#625449", "#8b7867", 0.8, true },
    { "#303c38", "#7d8995", 0.8, true },
    { "#000000", "#4e9bc2", 1.3, false },
    { "#000000", "#b5a9b8", 0.8, false },
    { "#000000", "#bdc4cb", 1.6, false },
    { "#000000", "#e6b965", 2.5, false },
}}, "#78b6cf" };

// 配色参考自开源地图样式（数值为接近该风格的近似值，不逐层复刻原样式表）：
//   OSM Carto    —— openstreetmap-carto（GPL-2.0）的陆地/水域/道路配色
//   OSM Bright   —— openmaptiles/osm-bright-gl-style（代码 BSD-3，设计 CC BY 4.0）
//   Positron     —— openmaptiles/positron-gl-style（源自 CARTO Positron，CC BY 4.0）
//   Dark Matter  —— openmaptiles/dark-matter-gl-style（源自 CARTO Dark Matter，CC BY 4.0）
const Palette kOsmCarto{ {{
    { "#d8e8bd", "#bdd2a2", 0.8, true },
    { "#aad3df", "#8fb8c6", 0.8, true },
    { "#d9d0c9", "#c2b5a8", 0.8, true },
    { "#f2efe9", "#b5b0a8", 0.8, true },
    { "#000000", "#7fb2c9", 1.3, false },
    { "#000000", "#a5a5a5", 1.0, false },
    { "#000000", "#cfc7b6", 1.4, false },
    { "#000000", "#e892a2", 2.4, false },
}}, "#5b7f96" };

const Palette kOsmBright{ {{
    { "#dde8cc", "#c6d5b2", 0.8, true },
    { "#a6cbe8", "#8ab3d6", 0.8, true },
    { "#d9d0c9", "#bfb6ac", 0.8, true },
    { "#f0efe9", "#b6b6b6", 0.8, true },
    { "#000000", "#6fa8c9", 1.3, false },
    { "#000000", "#9a9a9a", 1.0, false },
    { "#000000", "#d8d3c8", 1.4, false },
    { "#000000", "#f2a488", 2.4, false },
}}, "#3f7ea6" };

const Palette kPositron{ {{
    { "#f2f2ef", "#dcdcd6", 0.7, true },
    { "#d4dadc", "#c2c8ca", 0.7, true },
    { "#e3e3e0", "#d0d0cc", 0.7, true },
    { "#f5f5f3", "#c9c9c4", 0.7, true },
    { "#000000", "#c3d0d4", 1.1, false },
    { "#000000", "#c4c4c0", 0.9, false },
    { "#000000", "#c9c9c4", 1.2, false },
    { "#000000", "#b3b3ad", 2.2, false },
}}, "#8c8c88" };

const Palette kDarkMatter{ {{
    { "#1b2530", "#232f3c", 0.8, true },
    { "#0f1f2e", "#16324a", 0.8, true },
    { "#161c24", "#232b36", 0.8, true },
    { "#1a2029", "#2b3441", 0.8, true },
    { "#000000", "#2f6a8a", 1.2, false },
    { "#000000", "#3a4350", 0.9, false },
    { "#000000", "#2e3742", 1.4, false },
    { "#000000", "#4b5a6b", 2.4, false },
}}, "#6fa8cc" };

LayerStyle fromPalette(const Palette &palette)
{
    // 聚合初始化：LayerStyle 没有自定义构造函数，这里得到的是中性默认符号
    LayerStyle style;
    style.mode = SymbolMode::Categorized;
    for (int i = 0; i < kStyleCategoryCount; ++i) {
        const auto &entry = palette.categories[size_t(i)];
        auto &symbol = style.categories[size_t(i)];
        symbol.filled = entry.filled;
        symbol.stroke = QColor(QString::fromLatin1(entry.stroke));
        if (entry.filled)
            symbol.fill = QColor(QString::fromLatin1(entry.fill));
        symbol.width = entry.width;
        symbol.pointSize = 2.0;
        symbol.opacity = 1.0;
        symbol.visible = true;
    }
    // 单一符号模式默认借用「其他」类的观感：所有线/面都用同一种灰，
    // 与 ArcGIS 打开单符号页时看到的一致（而不是把道路颜色套到面上）。
    style.single = style.categories[3];
    style.single.filled = false;
    style.single.width = 0.8;
    style.point.stroke = QColor(QString::fromLatin1(palette.point));
    style.point.fill = style.point.stroke;
    style.point.filled = true;
    style.point.pointSize = 2.0;
    return style;
}

QString penStyleKey(Qt::PenStyle style)
{
    switch (style) {
    case Qt::SolidLine: return QStringLiteral("solid");
    case Qt::DashLine: return QStringLiteral("dash");
    case Qt::DotLine: return QStringLiteral("dot");
    case Qt::DashDotLine: return QStringLiteral("dashdot");
    case Qt::DashDotDotLine: return QStringLiteral("dashdotdot");
    default: return QStringLiteral("solid");
    }
}

Qt::PenStyle penStyleFromKey(const QString &key, Qt::PenStyle fallback)
{
    if (key == QLatin1String("solid")) return Qt::SolidLine;
    if (key == QLatin1String("dash")) return Qt::DashLine;
    if (key == QLatin1String("dot")) return Qt::DotLine;
    if (key == QLatin1String("dashdot")) return Qt::DashDotLine;
    if (key == QLatin1String("dashdotdot")) return Qt::DashDotDotLine;
    return fallback;
}

QColor colorValue(const QJsonObject &object, const char *key, const QColor &fallback)
{
    const auto value = object.value(QLatin1String(key));
    if (!value.isString())
        return fallback;
    const QColor color(value.toString());
    return color.isValid() ? color : fallback;
}

double numberValue(const QJsonObject &object, const char *key, double fallback,
                   double minimum, double maximum)
{
    const auto value = object.value(QLatin1String(key));
    if (!value.isDouble())
        return fallback;
    const double number = value.toDouble();
    if (!std::isfinite(number))
        return fallback;
    return std::clamp(number, minimum, maximum);
}

bool boolValue(const QJsonObject &object, const char *key, bool fallback)
{
    const auto value = object.value(QLatin1String(key));
    return value.isBool() ? value.toBool() : fallback;
}

} // namespace

// ---------------------------------------------------------------- StyleSymbol

bool StyleSymbol::operator==(const StyleSymbol &other) const
{
    return stroke == other.stroke && fill == other.fill && filled == other.filled
        && qFuzzyCompare(width + 1.0, other.width + 1.0) && lineStyle == other.lineStyle
        && qFuzzyCompare(pointSize + 1.0, other.pointSize + 1.0)
        && qFuzzyCompare(opacity + 1.0, other.opacity + 1.0) && visible == other.visible;
}

QJsonObject StyleSymbol::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("stroke"), stroke.name(QColor::HexRgb));
    if (filled)
        object.insert(QStringLiteral("fill"), fill.name(QColor::HexRgb));
    object.insert(QStringLiteral("filled"), filled);
    object.insert(QStringLiteral("width"), width);
    object.insert(QStringLiteral("lineStyle"), penStyleKey(lineStyle));
    object.insert(QStringLiteral("pointSize"), pointSize);
    object.insert(QStringLiteral("opacity"), opacity);
    object.insert(QStringLiteral("visible"), visible);
    return object;
}

StyleSymbol StyleSymbol::fromJson(const QJsonObject &object, const StyleSymbol &fallback)
{
    StyleSymbol symbol = fallback;
    symbol.stroke = colorValue(object, "stroke", fallback.stroke);
    symbol.fill = colorValue(object, "fill", fallback.fill);
    symbol.filled = boolValue(object, "filled", fallback.filled);
    symbol.width = numberValue(object, "width", fallback.width, 0.1, 40.0);
    symbol.lineStyle = penStyleFromKey(object.value(QStringLiteral("lineStyle")).toString(),
                                       fallback.lineStyle);
    symbol.pointSize = numberValue(object, "pointSize", fallback.pointSize, 1.0, 40.0);
    symbol.opacity = numberValue(object, "opacity", fallback.opacity, 0.0, 1.0);
    symbol.visible = boolValue(object, "visible", fallback.visible);
    return symbol;
}

// ---------------------------------------------------------------- LayerStyle

const StyleSymbol &LayerStyle::symbol(int category) const
{
    if (mode == SymbolMode::Single)
        return single;
    return categories[size_t(std::clamp(category, 0, kStyleCategoryCount - 1))];
}

bool LayerStyle::operator==(const LayerStyle &other) const
{
    if (mode != other.mode || presetId != other.presetId || customized != other.customized
        || legendLabel != other.legendLabel || description != other.description
        || !qFuzzyCompare(opacity + 1.0, other.opacity + 1.0)
        || !qFuzzyCompare(minZoom + 1.0, other.minZoom + 1.0)
        || !qFuzzyCompare(maxZoom + 1.0, other.maxZoom + 1.0)
        || single != other.single || point != other.point)
        return false;
    for (int i = 0; i < kStyleCategoryCount; ++i)
        if (categories[size_t(i)] != other.categories[size_t(i)])
            return false;
    return true;
}

QJsonObject LayerStyle::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("version"), 1);
    object.insert(QStringLiteral("mode"),
                  mode == SymbolMode::Single ? QStringLiteral("single")
                                             : QStringLiteral("categorized"));
    if (!presetId.isEmpty())
        object.insert(QStringLiteral("preset"), presetId);
    object.insert(QStringLiteral("customized"), customized);
    if (!legendLabel.isEmpty())
        object.insert(QStringLiteral("legend"), legendLabel);
    if (!description.isEmpty())
        object.insert(QStringLiteral("description"), description);
    object.insert(QStringLiteral("opacity"), opacity);
    object.insert(QStringLiteral("minZoom"), minZoom);
    object.insert(QStringLiteral("maxZoom"), maxZoom);
    object.insert(QStringLiteral("single"), single.toJson());
    object.insert(QStringLiteral("point"), point.toJson());
    QJsonArray categoriesArray;
    for (const auto &symbol : categories)
        categoriesArray.append(symbol.toJson());
    object.insert(QStringLiteral("categories"), categoriesArray);
    return object;
}

LayerStyle LayerStyle::fromJson(const QJsonObject &object)
{
    LayerStyle style = defaultLayerStyle(false);
    if (object.isEmpty())
        return style;
    const auto mode = object.value(QStringLiteral("mode")).toString();
    style.mode = mode == QLatin1String("single") ? SymbolMode::Single : SymbolMode::Categorized;
    style.presetId = object.value(QStringLiteral("preset")).toString();
    style.customized = boolValue(object, "customized", false);
    style.legendLabel = object.value(QStringLiteral("legend")).toString();
    style.description = object.value(QStringLiteral("description")).toString();
    style.opacity = numberValue(object, "opacity", 1.0, 0.0, 1.0);
    style.minZoom = numberValue(object, "minZoom", 0.0, 0.0, 1.0e6);
    style.maxZoom = numberValue(object, "maxZoom", 0.0, 0.0, 1.0e6);
    style.single = StyleSymbol::fromJson(object.value(QStringLiteral("single")).toObject(),
                                         style.single);
    style.point = StyleSymbol::fromJson(object.value(QStringLiteral("point")).toObject(),
                                        style.point);
    const auto categories = object.value(QStringLiteral("categories")).toArray();
    for (int i = 0; i < int(categories.size()) && i < kStyleCategoryCount; ++i)
        if (categories.at(i).isObject())
            style.categories[size_t(i)] = StyleSymbol::fromJson(categories.at(i).toObject(),
                                                                style.categories[size_t(i)]);
    return style;
}

// ---------------------------------------------------------------- 预设与解析

LayerStyle defaultLayerStyle(bool dark)
{
    // 先按浅色构造再覆盖：避免两个分支各写一遍字段清单
    LayerStyle style = fromPalette(dark ? kDefaultDark : kDefaultLight);
    style.presetId.clear();
    style.customized = false;
    style.mode = SymbolMode::Categorized;
    return style;
}

LayerStyle resolveLayerStyle(const LayerStyle &style, bool dark)
{
    // 用户改过具体颜色：原样使用，绝不因为切主题就换掉他挑的颜色
    if (style.customized)
        return style;
    LayerStyle resolved;
    if (style.presetId.isEmpty()) {
        resolved = defaultLayerStyle(dark);
    } else {
        bool found = false;
        resolved = presetStyle(style.presetId, dark, &found);
        if (!found)
            resolved = defaultLayerStyle(dark);
    }
    // 预设有自己的颜色，但口径、图例、透明度、缩放范围仍以使用者为准
    resolved.mode = style.mode;
    resolved.legendLabel = style.legendLabel;
    resolved.description = style.description;
    resolved.opacity = style.opacity;
    resolved.minZoom = style.minZoom;
    resolved.maxZoom = style.maxZoom;
    resolved.presetId = style.presetId;
    return resolved;
}

QString styleCategoryName(int category)
{
    switch (category) {
    case 0: return QStringLiteral("用地");
    case 1: return QStringLiteral("水域");
    case 2: return QStringLiteral("建筑");
    case 3: return QStringLiteral("其他");
    case 4: return QStringLiteral("水道");
    case 5: return QStringLiteral("铁路");
    case 6: return QStringLiteral("道路");
    case 7: return QStringLiteral("主干道");
    default: return QStringLiteral("其他");
    }
}

QString penStyleName(Qt::PenStyle style)
{
    switch (style) {
    case Qt::SolidLine: return QStringLiteral("实线");
    case Qt::DashLine: return QStringLiteral("虚线");
    case Qt::DotLine: return QStringLiteral("点线");
    case Qt::DashDotLine: return QStringLiteral("点划线");
    case Qt::DashDotDotLine: return QStringLiteral("双点划线");
    default: return QStringLiteral("实线");
    }
}

QVector<Qt::PenStyle> penStyles()
{
    return { Qt::SolidLine, Qt::DashLine, Qt::DotLine, Qt::DashDotLine, Qt::DashDotDotLine };
}

QVector<StylePreset> stylePresets(bool dark)
{
    QVector<StylePreset> presets;
    presets.append({ QString(), QStringLiteral("内置默认"),
                     QStringLiteral("本程序原有配色，随界面主题在深/浅色之间切换"),
                     defaultLayerStyle(dark) });
    presets.append({ QStringLiteral("osm-carto"), QStringLiteral("OSM Carto 风格"),
                     QStringLiteral("配色参考 OpenStreetMap Carto（openstreetmap-carto，GPL-2.0）"),
                     fromPalette(kOsmCarto) });
    presets.append({ QStringLiteral("osm-bright"), QStringLiteral("OSM Bright 风格"),
                     QStringLiteral("配色参考 OpenMapTiles OSM Bright（代码 BSD-3，设计 CC BY 4.0）"),
                     fromPalette(kOsmBright) });
    presets.append({ QStringLiteral("positron"), QStringLiteral("Positron 风格（浅灰）"),
                     QStringLiteral("配色参考 CARTO Positron / openmaptiles positron-gl-style（CC BY 4.0）"),
                     fromPalette(kPositron) });
    presets.append({ QStringLiteral("dark-matter"), QStringLiteral("Dark Matter 风格（深色）"),
                     QStringLiteral("配色参考 CARTO Dark Matter / dark-matter-gl-style（CC BY 4.0）"),
                     fromPalette(kDarkMatter) });
    // 样式必须知道自己是哪个预设：不然存进工程就丢了「跟随主题重解析」的
    // 依据，读回来会变成一堆写死的颜色
    for (auto &preset : presets)
        preset.style.presetId = preset.id;
    return presets;
}

LayerStyle presetStyle(const QString &id, bool dark, bool *found)
{
    if (found)
        *found = true;
    for (const auto &preset : stylePresets(dark))
        if (!preset.id.isEmpty() && preset.id == id)
            return preset.style;
    if (found)
        *found = false;
    return defaultLayerStyle(dark);
}

LayerStyle withSymbol(const LayerStyle &style, int category, const StyleSymbol &symbol)
{
    LayerStyle result = style;
    if (category < 0) {
        result.single = symbol;
        return result;
    }
    if (category >= kStyleCategoryCount)
        return result;
    result.categories[size_t(category)] = symbol;
    return result;
}

} // namespace app
