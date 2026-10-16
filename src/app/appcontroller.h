// ============================================================================
// appcontroller.h —— 界面与 C++ 的唯一桥梁 AppController
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：对外暴露界面需要的全部状态与操作：进度/忙碌/当前文件、结构化统计
//      （节点/路径/关系数、耗时、峰值内存、范围）、标签分布模型，以及
//      打开、解析、取消、导出、清空等动作与对应的完成/失败信号。
// 思路：控制器只做调度——解析与导出各交给 QThread 中的 worker 执行，经信号
//       回主线程更新状态。统计既提供 statsText（给人看的多行文本），也提供
//       结构化 getter（给控件直接取值）——后者是重做后新增的：旧界面靠前缀
//       解析本地化文本取数字，既脆弱又随翻译失效。
// 调用：main.cpp 创建后交给 MainWindow；信号驱动状态栏、面板与日志刷新。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"
#include "algo/qa/topologycheck.h"

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>

QT_BEGIN_NAMESPACE
class QThread;
QT_END_NAMESPACE

class ExportWorker;
class ParseWorker;
class TagCountModel;
class TopologyWorker;

class AppController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString filePath READ filePath WRITE setFilePath NOTIFY filePathChanged)
    Q_PROPERTY(QString statsText READ statsText NOTIFY statsChanged)
    Q_PROPERTY(QAbstractItemModel *tagModel READ tagModel CONSTANT)
    Q_PROPERTY(qint64 fileSizeBytes READ fileSizeBytes NOTIFY filePathChanged)
    Q_PROPERTY(bool hasStats READ hasStats NOTIFY statsChanged)
    Q_PROPERTY(qint64 nodeCount READ nodeCount NOTIFY statsChanged)
    Q_PROPERTY(qint64 wayCount READ wayCount NOTIFY statsChanged)
    Q_PROPERTY(qint64 relationCount READ relationCount NOTIFY statsChanged)
    Q_PROPERTY(double lastElapsedMs READ lastElapsedMs NOTIFY statsChanged)
    Q_PROPERTY(qint64 lastPeakMemoryBytes READ lastPeakMemoryBytes NOTIFY statsChanged)
    Q_PROPERTY(bool boundsValid READ boundsValid NOTIFY boundsChanged)

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    int progress() const { return m_progress; }
    bool busy() const { return m_busy; }

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &path);

    QString statsText() const { return m_statsText; }
    QAbstractItemModel *tagModel() const;
    qint64 fileSizeBytes() const { return m_fileSizeBytes; }

    // ---- 结构化统计（界面控件直接取值，不解析 statsText）----
    bool hasStats() const { return m_hasStats; }
    qint64 nodeCount() const { return m_nodeCount; }
    qint64 wayCount() const { return m_wayCount; }
    qint64 relationCount() const { return m_relationCount; }
    double lastElapsedMs() const { return m_elapsedMs; }
    // 峰值工作集字节数；-1 表示当前平台无法获取
    qint64 lastPeakMemoryBytes() const { return m_peakMemoryBytes; }

    // ---- 数据地理范围（PBF 源不产出 bounds，此时 valid 为 false）----
    const osm::Bounds &bounds() const { return m_bounds; }
    bool boundsValid() const { return m_bounds.valid; }

    // 当前文件的格式描述，由扩展名推断（供「解析信息」面板显示）
    QString sourceFormat() const;
    QString sourceFileName() const;

    Q_INVOKABLE void setFileUrl(const QUrl &url);
    Q_INVOKABLE void parse();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void clearStatistics();
    // 导出当前文件到目标路径（格式由目标扩展名决定：.osmx / .json）
    Q_INVOKABLE void exportTo(const QUrl &saveUrl);
    // 关闭当前文件：清空数据、统计、标签分布与进度（忙碌时不做任何事）
    Q_INVOKABLE void clearFile();

    // ---- 拓扑检查（作业2 第一条）----
    // 起后台任务：完整解析当前文件并跑三项检查。结果缓存到下一次解析/换文件
    // 为止，三个菜单命令共用同一份报告，只有第一个命令会付出解析代价
    Q_INVOKABLE void runTopology();
    bool hasTopologyReport() const { return m_topologyReport != nullptr; }
    // 报告所有权在控制器，返回的指针在下一次解析/换文件/清空之前有效
    const osm::qa::TopologyReport *topologyReport() const { return m_topologyReport.get(); }
    // 给人看的多行摘要（面板顶部与事件日志共用）
    QString topologySummaryText() const { return m_topologyText; }
    double topologyElapsedMs() const { return m_topologyElapsedMs; }
    qint64 topologyPeakMemoryBytes() const { return m_topologyPeakMemoryBytes; }

signals:
    void progressChanged();
    void busyChanged();
    void filePathChanged();
    // 统计数据（计数/耗时/内存/statsText/标签模型）已更新
    void statsChanged();
    // 数据地理范围已更新或失效，地图画布据此重绘
    void boundsChanged();
    void parseFinished();
    void parseFailed(const QString &message);
    void exportFinished(const QString &path, double elapsedMs);
    void exportFailed(const QString &message);
    // 拓扑检查完成（报告可由 topologyReport() 取得）/ 失败
    void topologyFinished();
    void topologyFailed(const QString &message);

private slots:
    void onProgress(int percent);
    void onParseFinished(std::shared_ptr<osm::OsmData> data, double elapsedMs, qint64 peakMemoryBytes);
    void onParseFailed(const QString &message);
    void onExportFinished(const QString &path, double elapsedMs);
    void onExportFailed(const QString &message);
    void onExportProgress(int percent);
    void onTopologyProgress(int percent);
    void onTopologyFinished(std::shared_ptr<osm::qa::TopologyReport> report, double elapsedMs,
                            qint64 peakMemoryBytes);
    void onTopologyFailed(const QString &message);

private:
    void finishThread();
    void finishExportThread();
    void finishTopologyThread();
    void resetStats();
    // 抛弃已缓存的拓扑报告。任何让「当前文件」发生变化的操作都必须调用它，
    // 否则界面会拿上一个文件的问题点去标新文件
    void resetTopology();

    int m_progress = 0;
    bool m_busy = false;
    QString m_filePath;
    QString m_statsText;
    qint64 m_fileSizeBytes = 0;

    bool m_hasStats = false;
    qint64 m_nodeCount = 0;
    qint64 m_wayCount = 0;
    qint64 m_relationCount = 0;
    double m_elapsedMs = 0.0;
    qint64 m_peakMemoryBytes = -1;
    osm::Bounds m_bounds;

    std::shared_ptr<osm::OsmData> m_data;
    TagCountModel *m_tagModel = nullptr;
    QThread *m_thread = nullptr;
    ParseWorker *m_worker = nullptr;
    QThread *m_exportThread = nullptr;
    ExportWorker *m_exportWorker = nullptr;

    std::shared_ptr<osm::qa::TopologyReport> m_topologyReport;
    QString m_topologyText;
    double m_topologyElapsedMs = 0.0;
    qint64 m_topologyPeakMemoryBytes = -1;
    QThread *m_topologyThread = nullptr;
    TopologyWorker *m_topologyWorker = nullptr;
};


