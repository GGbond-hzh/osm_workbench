// ============================================================================
// qualitycharts.h —— 仪表盘自绘图表
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：提供总分环占位、四维雷达占位、问题分布条形图和修复前后问题数量对比。
// 思路：当前需求不实现质量评价，因此评分图表只保留结构并显示“待接入”；
//       问题分布与前后对比直接消费 IssueSnapshot 的原始检测计数。
// ============================================================================

#pragma once

#include "issuecounts.h"

#include <QWidget>

namespace app {

class QualityScoreRing : public QWidget
{
public:
    explicit QualityScoreRing(QWidget *parent = nullptr);
    void setPlaceholder(const QString &message = {});
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_message;
};

class QualityRadarChart : public QWidget
{
public:
    explicit QualityRadarChart(QWidget *parent = nullptr);
    void setPlaceholder(const QString &message = {});
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_message;
};

class IssueDistributionChart : public QWidget
{
public:
    explicit IssueDistributionChart(QWidget *parent = nullptr);
    void setIssues(const IssueSnapshot &issues);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    IssueSnapshot m_issues;
};

class BeforeAfterChart : public QWidget
{
public:
    explicit BeforeAfterChart(QWidget *parent = nullptr);
    void setCounts(const IssueSnapshot &before, const IssueSnapshot &after,
                   bool hasBefore, bool hasAfter);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    IssueSnapshot m_before;
    IssueSnapshot m_after;
    bool m_hasBefore = false;
    bool m_hasAfter = false;
};

} // namespace app
