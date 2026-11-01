// ============================================================================
// qualitycharts.h —— 仪表盘自绘图表
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：提供评分环、四维雷达、问题分布和修复前后问题数量对比。
// ============================================================================

#pragma once

#include "issuecounts.h"
#include "algo/qa/qualityscore.h"

#include <QWidget>

namespace app {

class QualityScoreRing : public QWidget
{
public:
    explicit QualityScoreRing(QWidget *parent = nullptr);
    void setPlaceholder(const QString &message = {});
    void setReport(const osm::qa::QualityReport &report);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_message;
    osm::qa::QualityReport m_report;
};

class QualityRadarChart : public QWidget
{
public:
    explicit QualityRadarChart(QWidget *parent = nullptr);
    void setPlaceholder(const QString &message = {});
    void setReport(const osm::qa::QualityReport &report);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QString m_message;
    osm::qa::QualityReport m_report;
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
