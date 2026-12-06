#include "featureinfodock.h"
#include "ui/widgets/mapcanvaswidget.h"
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTimer>
#include <QVBoxLayout>

namespace app {
FeatureInfoDock::FeatureInfoDock(MapCanvasWidget *canvas, QWidget *parent)
    : QDockWidget(tr("要素信息"), parent), m_canvas(canvas)
{
    setObjectName(QStringLiteral("FeatureInfoDock"));
    setMinimumWidth(300);
    auto *body = new QWidget(this);
    auto *layout = new QVBoxLayout(body);
    m_hint = new QLabel(body);
    m_hint->setWordWrap(true);
    m_hint->setTextFormat(Qt::PlainText);
    layout->addWidget(m_hint);
    auto *splitter = new QSplitter(Qt::Vertical, body);
    m_hits = new QTreeWidget(splitter);
    m_hits->setObjectName(QStringLiteral("PickedFeatures"));
    m_hits->setHeaderLabels({tr("类型"), tr("OSM ID"), tr("文件图层")});
    m_hits->setRootIsDecorated(false);
    m_hits->setSelectionMode(QAbstractItemView::SingleSelection);
    m_hits->setMinimumHeight(90);
    m_hits->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_hits->header()->setStretchLastSection(true);
    m_details = new QTableWidget(0, 2, splitter);
    m_details->setObjectName(QStringLiteral("PickedFeatureDetails"));
    m_details->setHorizontalHeaderLabels({tr("属性 / 标签"), tr("值")});
    m_details->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_details->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_details->verticalHeader()->hide();
    m_details->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_details->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    splitter->setStretchFactor(0, 1); splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter);
    setWidget(body);
    connect(canvas, &MapCanvasWidget::selectionChanged, this, [this] {
        // A tree selection emits synchronously: defer rebuilding its items
        // until currentItemChanged has returned.
        if (m_refreshPending) return;
        m_refreshPending = true;
        QTimer::singleShot(0, this, [this] {
            m_refreshPending = false;
            refresh();
            if (m_autoRaise && m_canvas->selectedElement().valid()) { show(); raise(); }
        });
    });
    connect(m_hits, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (item) m_canvas->selectCandidate(item->data(0, Qt::UserRole).toInt());
    });
    refresh();
}

void FeatureInfoDock::refresh()
{
    const QSignalBlocker blocker(m_hits);
    m_hits->clear(); m_details->setRowCount(0);
    const auto selected = m_canvas->selectedElement();
    const auto &hits = m_canvas->selectionCandidates();
    m_hint->setText(selected.valid()
        ? tr("%1\n%2 · OSM ID %3%4")
              .arg(MapCanvasWidget::featureName(selected), MapCanvasWidget::featureType(selected))
              .arg(selected.id())
              .arg(hits.size() > 1 ? tr(" · %1 个候选").arg(hits.size()) : QString())
        : tr("使用箭头工具点击地图要素查看属性。Esc 清除选择。"));
    for (int i = 0; i < hits.size(); ++i) {
        const auto &hit = hits[i];
        const QString type = hit.layer == 0 ? tr("节点 Node") : hit.layer == 1 ? tr("路径 Way") : tr("关系 Relation");
        auto *item = new QTreeWidgetItem(m_hits, {type, QString::number(hit.id()), QFileInfo(hit.fileId).fileName()});
        item->setData(0, Qt::UserRole, i);
        item->setToolTip(2, hit.fileId);
        if (hit.fileId == selected.fileId && hit.scene == selected.scene &&
            hit.layer == selected.layer && hit.index == selected.index) m_hits->setCurrentItem(item);
    }
    if (!selected.valid()) return;
    const auto add = [this](const QString &key, const QString &value) {
        const int row = m_details->rowCount(); m_details->insertRow(row);
        m_details->setItem(row, 0, new QTableWidgetItem(key));
        auto *item = new QTableWidgetItem(value); item->setToolTip(value);
        m_details->setItem(row, 1, item);
    };
    add(tr("文件图层"), selected.fileId);
    add(tr("要素类型"), selected.layer == 0 ? QStringLiteral("Node") : selected.layer == 1 ? QStringLiteral("Way") : QStringLiteral("Relation"));
    add(QStringLiteral("OSM ID"), QString::number(selected.id()));
    if (selected.layer == 0) {
        const auto point = selected.scene->points[selected.index];
        add(tr("经度"), QString::number(point.x(), 'f', 7));
        add(tr("纬度"), QString::number(point.y(), 'f', 7));
    } else {
        const auto &feature = selected.scene->features[selected.index];
        add(tr("几何类型"), feature.area ? tr("面") : tr("线"));
        add(selected.layer == 1 ? tr("引用节点数") : tr("关系成员数"), QString::number(feature.referenceCount));
        const auto &b = feature.bounds;
        add(tr("经度范围"), QStringLiteral("%1 ~ %2").arg(b.left(), 0, 'f', 7).arg(b.right(), 0, 'f', 7));
        add(tr("纬度范围"), QStringLiteral("%1 ~ %2").arg(b.top(), 0, 'f', 7).arg(b.bottom(), 0, 'f', 7));
    }
    const auto tags = selected.tags();
    add(tr("标签数"), QString::number(tags.size()));
    for (const auto &tag : tags) add(tag.key, tag.value);
    m_details->resizeRowsToContents();
}
}
