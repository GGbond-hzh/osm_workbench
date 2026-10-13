// ============================================================================
// icons.h —— 纯代码绘制的矢量图标工厂
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：按字符串 key 现画一枚 QIcon，供菜单与工具栏使用。
// 思路：工程不含任何 .qrc 图标资源，也不依赖平台标准图标（QStyle 的标准
//       图标在不同平台/主题下观感不一致，且深色主题下多为黑色不可见）。
//       改为在 24x24 逻辑坐标系里用 QPainter 画描边/填充路径，再按需缩放，
//       颜色由调用方传入，因此主题切换时重新生成即可换色。
// 调用：MainWindow::refreshIcons() 遍历功能目录，按 FeatureSpec::iconKey
//       调用 makeIcon()；key 为空或未知时返回空 QIcon（不显示图标）。
// ============================================================================

#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

namespace app {

// 按 key 生成图标；未识别的 key 返回空 QIcon。
// color 为描边/填充主色，size 为像素边长（逻辑像素，自动按 DPR 放大）。
QIcon makeIcon(const QString &key, const QColor &color, int size = 20);

} // namespace app
