#include "allchecksworker.h"
#include "io/datacache.h"
#include <QElapsedTimer>
#include <exception>

AllChecksWorker::AllChecksWorker(QObject *parent) : QObject(parent)
{ qRegisterMetaType<std::shared_ptr<AllChecksResult>>(); }
void AllChecksWorker::run()
{
    const auto fail = [this](const QString &message) {
        emit failed(m_cancel.load() ? tr("一键检查已取消") : message);
    };
    if (m_cancel.load()) { fail({}); return; }
    try {
        QElapsedTimer total; total.start();
        auto result = std::make_shared<AllChecksResult>();
        result->topology = m_topology; result->attributes = m_attributes;
        int last = -1;
        const auto progress = [this, &last](int value) {
            if (value > last) { last = value; emit progressChanged(value); }
        };
        QString error;
        auto data = m_data ? m_data : osm::io::loadAnalysisData(m_path, &error, [&](double p) { progress(int(p * 20)); },
            &m_cancel, [this](const QString &phase) { emit phaseChanged(phase); });
        if (!data) { fail(error); return; }
        QElapsedTimer timer; timer.start();
        if (!result->topology) {
            emit phaseChanged(tr("检查悬挂边、孤立节点与重复节点"));
            result->topology = std::make_shared<osm::qa::TopologyReport>(osm::qa::checkTopology(*data, {},
                [&](double p) { progress(20 + int(p * 65)); }, &m_cancel));
            result->topologyMs = timer.elapsed();
            if (!result->topology->ok()) { fail(result->topology->error); return; }
        }
        if (!result->attributes) {
            emit phaseChanged(tr("检查名称、道路等级与单行标识")); timer.restart();
            result->attributes = std::make_shared<osm::qa::AttributeReport>(osm::qa::checkAttributes(*data, {},
                [&](double p) { progress(85 + int(p * 9)); }, &m_cancel));
            result->attributesMs = timer.elapsed();
            if (!result->attributes->ok()) { fail(result->attributes->error); return; }
        }
        emit phaseChanged(tr("计算完整性、准确性、一致性与时效性评分"));
        result->quality = osm::qa::scoreQuality(*data, *result->topology, *result->attributes,
            m_qualityOptions, &m_cancel, [&](double p) { progress(95 + int(p * 4)); });
        if (!result->quality.ok()) { fail(result->quality.error); return; }
        if (m_cancel.load()) { fail({}); return; }
        result->totalMs = total.elapsed();
        progress(100); emit finished(std::move(result));
    } catch (const std::exception &e) { fail(tr("一键检查失败：%1").arg(QString::fromUtf8(e.what()))); }
}
