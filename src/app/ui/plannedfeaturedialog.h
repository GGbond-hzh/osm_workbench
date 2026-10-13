// ============================================================================
// plannedfeaturedialog.h —— 「规划中」功能的说明对话框
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：展示某个尚未实现的功能的完整规划：所属作业、状态、计划算法、预期
//       输出、依赖模块。
// 思路：纯展示、无副作用——按钮点击后只弹这个框，不会修改任何数据。内容
//       全部来自 FeatureCatalog 的 FeatureSpec，因此目录一改，本框自动跟随。
// 调用：MainWindow::triggerFeature()（规划项）与 RoadmapDock 双击。
// ============================================================================

#pragma once

#include <QDialog>

namespace app {

struct FeatureSpec;

class PlannedFeatureDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PlannedFeatureDialog(const FeatureSpec &spec, QWidget *parent = nullptr);
};

} // namespace app
