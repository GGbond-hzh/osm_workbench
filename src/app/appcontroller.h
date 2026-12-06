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
#include "io/format/spatialexport.h"

#include "data/osm/osmdata.h"
#include "algo/qa/topologycheck.h"
#include "algo/cleaner/topologyclean.h"
#include "io/provider/DataProviderRegistry.h"
#include "mapscene.h"
#include "reprojectworker.h"
#include "filelayer.h"
#include "editmodel.h"
#include "vectorlayers.h"
#include "issuecounts.h"

#include <QAbstractItemModel>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <memory>
#include <atomic>

QT_BEGIN_NAMESPACE
class QThread;
QT_END_NAMESPACE

class ExportWorker;
class LayerExportWorker;
class AttributeWorker;
class AllChecksWorker;
class ParseWorker;
class TagCountModel;
class TopologyWorker;
class CleanWorker;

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
    bool busy() const { return m_busy || m_batchLoading; }
    bool parsing() const { return m_busy && m_worker; }

    QString filePath() const { return m_filePath; }
    void setFilePath(const QString &path);
    const QVector<app::FileLayer> &fileLayers() const { return m_fileLayers; }

    // ---- 数据源注册表 ----
    // 全程序唯一的一份：控制器拥有它，浏览器面板与 worker 线程只拿指针。
    // 刻意不再走 DataProviderRegistry::instance()——那个函数内静态在多模块
    // 链接（插件 DLL）时会各持一份，插件注册的 Provider 主程序看不见。
    // 线程约定：注册只在启动阶段的主线程做，运行期 worker 只调用 const 方法。
    core::DataProviderRegistry &providerRegistry() { return m_providerRegistry; }
    const core::DataProviderRegistry &providerRegistry() const { return m_providerRegistry; }

    // ---- 数据库图层（只读显示快照，独立于 OSM 文件图层）----
    // 刻意不与 FileLayer 混在一个列表：文件图层承载解析/编辑/导出/拓扑语义，
    // 数据库图层只是「把表里的几何画出来」，混在一起会让导出、编辑、拓扑检查
    // 都要额外分支判断。
    const QVector<app::VectorLayer> &vectorLayers() const { return m_vectorLayers; }
    bool addVectorLayer(const app::VectorLayer &layer);
    /** 插件产出的一层：转成只读派生图层并加入工作区（不进工程文件）。 */
    bool addPluginLayer(const app::VectorLayerResult &result, const QString &displayName);
    void openNavigation(const QString &path);
    bool removeVectorLayer(const QString &id);
    void setVectorLayerVisible(const QString &id, bool visible);
    void moveVectorLayer(const QString &id, int offset);
    bool hasVectorLayer(const QString &id) const;

    // ---- 图层样式（符号系统）----
    // 文件图层与数据库图层共用同一套样式对象：右键「属性…」读它、改它。
    // 返回的是当前生效值（没有设置过就是内置默认样式）。
    app::LayerStyle layerStyle(const QString &id) const;
    /** 应用新样式；样式未变化时返回 false（不触发重绘）。 */
    bool setLayerStyle(const QString &id, const app::LayerStyle &style);
    bool hasLayer(const QString &id) const;
    /** 图层显示名：文件图层用文件名，数据库图层用 schema.table。 */
    QString layerDisplayName(const QString &id) const;
    /** 图层要素数（未解析返回 -1）。 */
    qint64 layerFeatureCount(const QString &id) const;

    QString activeLayerId() const { return m_activeLayerId; }
    bool filesLoading() const { return m_batchLoading; }
    bool addFiles(const QStringList &paths);
    // 返回该路径对应的文件图层 id；图层不存在时返回空字符串。
    // 路径规范与内部 fileId() 完全一致，供拖放确认后设置可见性。
    QString fileLayerId(const QString &path) const;
    bool activateLayer(const QString &id);
    bool removeFileLayer(const QString &id, bool discardChanges = false);
    void setFileLayerVisible(const QString &id, bool visible);
    void setFileLayerElementVisible(const QString &id, int element, bool visible);
    void moveFileLayer(const QString &id, int offset);
    void clearWorkspace(bool discardChanges = false);
    QVector<app::MapSceneLayer> visibleMapLayers() const;
    osm::Bounds workspaceBounds(bool visibleOnly = false) const;
    bool activeLayerVisible() const;
    QStringList checkedExportFiles() const;
    QStringList spatialExportSources() const;
    // layerIds 为空 = 导出左侧勾选/可见图层；非空 = 只导出这些文件图层
    void exportSpatial(const osm::io::SpatialTarget &target, const QStringList &layerIds = {});
    // 含工作区修改（编辑/自动清洗）但没有勾选、因而不会被导出的图层文件名。
    // 「清洗完导出，结果还是原来的」有一半是这里来的：清洗的那个图层没勾上
    QStringList unexportedModifiedLayers() const;
    // 该文件图层是否可以导出（已解析成功、有完整数据）
    bool fileLayerExportable(const QString &layerId) const;

    bool editing() const { return m_editing; }
    std::shared_ptr<const osm::OsmData> editableData() const;
    bool hasUnsavedEdits(const QString &id = {}) const;
    bool beginEditing();
    void stopEditing();
    void submitEdit(const app::EditRequest &request);

    // ---- 编辑剪贴板与撤销历史 ----
    // 剪贴板与历史都只在内存里、以「当前编辑会话」为范围：复制的是坐标与标签，
    // 粘贴一律新建要素与节点，不会改动被复制要素本身。
    bool hasEditClipboard() const { return m_editClipboard.valid; }
    const app::EditClipboard &editClipboard() const { return m_editClipboard; }
    // 复制节点/路径到内部剪贴板；关系暂不支持（成员语义无法靠坐标重建）
    bool copyFeature(int type, qint64 id);
    // 剪切 = 复制 + 删除。删除的确认框由界面层负责（控制器不弹窗）
    bool cutFeature(int type, qint64 id);
    // 粘贴为新建要素：hasAnchor 为真时几何中心落在 (lon, lat)，否则按固定步长错开
    bool pasteFeature(bool hasAnchor, double lon, double lat);
    // 删除 type/id 指定的要素；节点会同步从引用路径中摘掉
    void removeFeature(int type, qint64 id);
    bool canUndo() const { return m_editing && !m_undoSteps.isEmpty(); }
    bool canRedo() const { return m_editing && !m_redoSteps.isEmpty(); }
    int undoDepth() const { return m_undoSteps.size(); }
    int redoDepth() const { return m_redoSteps.size(); }
    void undoEdit();
    void redoEdit();

    QString statsText() const { return m_statsText; }
    QAbstractItemModel *tagModel() const;
    qint64 fileSizeBytes() const { return m_fileSizeBytes; }

    // ---- 结构化统计（界面控件直接取值，不解析 statsText）----
    std::shared_ptr<const app::MapScene> mapScene() const { return m_mapScene; }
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
    // 合并导出左侧勾选的完整文件到目标路径（.osmx / .json / .osmnav）
    Q_INVOKABLE void exportTo(const QUrl &saveUrl);
    // 只导出指定文件图层（图层右键菜单用），不要求左侧勾选；自动带上工作区
    // 编辑/清洗快照，源文件不改。
    Q_INVOKABLE void exportLayerTo(const QString &layerId, const QUrl &saveUrl);
    // 重投影图层（对应 QGIS 的 Reproject Layer）：把 layerId 这一层的全部数据
    // 换算到目标坐标系（core::crsCatalog 的 authId），结果作为一张完整的只读
    // 内存图层加入左侧列表；这一步不写盘。有工作区编辑/清洗结果时转的是那份
    // 数据，源文件始终不动。
    Q_INVOKABLE void reprojectLayer(const QString &layerId, const QString &crsAuthId);
    // 把重投影图层（或其它带 data 的派生图层）导出到磁盘：.csv 点表 / .osmx / .json
    Q_INVOKABLE void exportVectorLayer(const QString &layerId, const QUrl &saveUrl);
    // 该图层是否有可导出/可显示的内存数据（对话框与菜单据此启用动作）
    bool vectorLayerHasData(const QString &layerId) const;
    /**
     * 识别图层的源坐标基准面，返回 core::GeoDatum 的整数值；-1 表示「不是
     * 经纬度坐标，不能按基准面转换」。reason 给出判定依据，直接显示在面板上。
     *
     * 判定口径：OSM 的 lat/lon 在规范上恒为 WGS84，因此默认结论是 WGS84；
     * 唯一例外是图层范围明显不是经纬度（|经度| > 180 或 |纬度| > 90），
     * 那多半是有人把 EPSG:3857 之类的米制值塞进了 .osm。数值上无法区分
     * WGS84 / GCJ02 / BD09（三者只差几百米），所以不做「猜偏移」。
     */
    int detectLayerDatum(const QString &layerId, QString *reason = nullptr) const;
    // 关闭当前文件：清空数据、统计、标签分布与进度（忙碌时不做任何事）
    Q_INVOKABLE void clearFile();

    // ---- 拓扑检查（作业2 第一条）----
    // 起后台任务：完整解析当前文件并跑三项检查。结果缓存到下一次解析/换文件
    // 为止，三个菜单命令共用同一份报告，只有第一个命令会付出解析代价
    Q_INVOKABLE void runTopology();
    Q_INVOKABLE void runAttributes();
    Q_INVOKABLE void runAllChecks();
    // 仪表盘的“重新检查并刷新”必须绕过报告缓存，对当前工作区数据重新执行六项检查。
    Q_INVOKABLE void recheckAllChecks();
    // ---- 一键自动清洗（作业2 第二条）----
    // 起后台任务：检查 → 清洗 → 复检，成功后把清洗结果写进当前图层的工作区
    // 数据（layer.editedData），与原文件互不影响；导出左侧勾选文件即可保存
    Q_INVOKABLE void runAutoClean();
    bool hasCleanReport() const { return m_cleanReport != nullptr; }
    // 最近一次清洗的修复统计（在下次解析/换文件前有效）
    std::shared_ptr<const osm::cleaner::CleanReport> cleanReport() const { return m_cleanReport; }
    QString cleanSummaryText() const { return m_cleanText; }
    double cleanElapsedMs() const { return m_cleanElapsedMs; }
    qint64 cleanPeakMemoryBytes() const { return m_cleanPeakMemoryBytes; }
    double allChecksElapsedMs() const { return m_allChecksElapsedMs; }
    QString taskPhase() const { return m_taskPhase; }
    std::shared_ptr<const osm::qa::AttributeReport> attributeReport() const { return m_attributeReport; }
    double attributesElapsedMs() const { return m_attributesElapsedMs; }
    bool hasTopologyReport() const { return m_topologyReport != nullptr; }
    // 报告所有权在控制器，返回的指针在下一次解析/换文件/清空之前有效
    const osm::qa::TopologyReport *topologyReport() const { return m_topologyReport.get(); }
    // 给人看的多行摘要（面板顶部与事件日志共用）
    QString topologySummaryText() const { return m_topologyText; }
    double topologyElapsedMs() const { return m_topologyElapsedMs; }
    qint64 topologyPeakMemoryBytes() const { return m_topologyPeakMemoryBytes; }
    // 仪表盘快照与四维评分，按文件图层独立保存。
    app::IssueSnapshot issueSnapshot() const;
    app::IssueSnapshot issueBaseline() const;
    const osm::qa::QualityReport &qualityReport() const { return m_qualityReport; }
    osm::qa::QualityReport qualityBaseline() const;
    osm::qa::QualityOptions qualityOptions() const;
    bool setQualityOptions(const osm::qa::QualityOptions &options, QString *error = nullptr);
    bool setLayerQualityOptions(const QString &id, const osm::qa::QualityOptions &options,
                                QString *error = nullptr);

signals:
    void qualityOptionsChanged();
    void editingChanged();
    void editApplied(int type, qint64 id);
    // 撤销/重做完成：label 是那一步的动作描述，undone 区分方向
    void editReverted(const QString &label, bool undone);
    // 撤销/重做栈或剪贴板发生变化（菜单与快捷键据此刷新可用状态）
    void editHistoryChanged();
    void editClipboardChanged();
    void editedFeatureReady(const app::MapSelection &selection);
    void editFailed(const QString &message);
    void progressChanged();
    void busyChanged();
    void filePathChanged();
    void layersChanged();
    // 插件加进来一个图层：窗口据此缩放到它（layersChanged 只负责重绘）
    void pluginLayerAdded(const QString &id);
    void activeLayerChanged();
    void filesLoadFinished();
    // 统计数据（计数/耗时/内存/statsText/标签模型）已更新
    void statsChanged();
    // 数据地理范围已更新或失效，地图画布据此重绘
    void boundsChanged();
    void parseFinished();
    void parseFailed(const QString &message);
    // nodes/ways/relations 是实际写进文件的要素数；workspaceLayers 是其中
    // 取自工作区数据（编辑/自动清洗结果）的图层数——「清洗完导出的到底是哪份
    // 数据」只能靠它说清楚
    void exportFinished(const QString &path, double elapsedMs, qint64 nodes, qint64 ways,
                        qint64 relations, int workspaceLayers);
    void spatialReport(const QString &report);
    void navigationOpened(const QString &layerId, qint64 roads, qint64 pois);
    void navigationOpenFailed(const QString &message);
    void exportFailed(const QString &message);
    // 重投影图层：进度、完成、失败或取消
    void reprojectProgress(int percent);
    void reprojectFinished(const QString &layerId, const QString &name, qint64 nodes,
                           qint64 ways, double elapsedMs, qint64 peakMemoryBytes);
    void reprojectFailed(const QString &message);
    // 内存图层导出：进度、完成、失败或取消
    void vectorLayerExportProgress(int percent);
    void vectorLayerExportFinished(const QString &path, qint64 nodes, qint64 ways,
                                   qint64 relations, double elapsedMs, qint64 peakMemoryBytes);
    void vectorLayerExportFailed(const QString &message);
    // 拓扑检查完成（报告可由 topologyReport() 取得）/ 失败
    void allChecksFinished();
    void allChecksFailed(const QString &message);
    void attributesFinished();
    void attributesFailed(const QString &message);
    void topologyFinished();
    void topologyFailed(const QString &message);
    // 自动清洗完成（统计可由 cleanReport() 取得）/ 失败或取消
    void autoCleanFinished();
    void autoCleanFailed(const QString &message);

private slots:
    void onProgress(int percent);
    void onParseFinished(std::shared_ptr<osm::OsmData> data, std::shared_ptr<const app::MapScene> scene,
                         double elapsedMs, qint64 peakMemoryBytes);
    void onParseFailed(const QString &message);
    void onExportFinished(const QString &path, double elapsedMs, qint64 nodes, qint64 ways,
                          qint64 relations, int workspaceLayers);
    void onExportFailed(const QString &message);
    void onExportProgress(int percent);
    void onReprojectProgress(int percent);
    void onReprojectFinished(const app::ReprojectResult &result);
    void onReprojectFailed(const QString &message);
    void onVectorLayerExportProgress(int percent);
    void onVectorLayerExportFinished(const QString &path, qint64 nodes, qint64 ways,
                                     qint64 relations, double elapsedMs, qint64 peakMemoryBytes);
    void onVectorLayerExportFailed(const QString &message);
    void onTopologyProgress(int percent);
    void onTopologyFinished(std::shared_ptr<osm::qa::TopologyReport> report, double elapsedMs,
                            qint64 peakMemoryBytes);
    void onTopologyFailed(const QString &message);
    void onCleanProgress(int percent);
    void onCleanFinished(std::shared_ptr<osm::OsmData> data,
                         std::shared_ptr<const app::MapScene> scene,
                         std::shared_ptr<osm::qa::TopologyReport> remaining,
                         std::shared_ptr<osm::qa::AttributeReport> remainingAttributes,
                         std::shared_ptr<osm::cleaner::CleanReport> report, double recheckMs,
                         double elapsedMs, qint64 peakMemoryBytes,
                         std::shared_ptr<osm::qa::QualityComparison> quality);
    void onCleanFailed(const QString &message);

private:
    void finishThread();
    void finishExportThread();
    // 公共导出路径：按 layerIds 收集源文件/快照并启动 ExportWorker
    void finishReprojectThread();
    void finishLayerExportThread();
    void finishTopologyThread();
    void finishAttributesThread();
    void finishAllChecksThread();
    void finishCleanThread();
    void setTaskPhase(const QString &phase);
    void updateTopologyText();
    void captureIssueBaseline();
    void updateCleanText();
    void resetClean();
    void resetAttributes();
    void resetStats();
    int layerIndex(const QString &id) const;
    void saveActiveLayer();
    void restoreActiveLayer();
    void refreshStatistics();
    void processNextFile();
    // 抛弃已缓存的拓扑报告。任何让「当前文件」发生变化的操作都必须调用它，
    // 否则界面会拿上一个文件的问题点去标新文件
    void resetTopology();

    // 编辑任务只有四种：准备完整数据、应用一次编辑、撤销、重做。
    // 撤销/重做走同一个后台线程，因为三者都要重建地图几何。
    enum class EditTask { Prepare, Apply, Undo, Redo };
    struct EditStep {
        std::shared_ptr<const app::EditPatch> patch;
        QString label;
    };
    void startEditTask(EditTask task, const app::EditRequest &request = {});
    void finishEditThread();
    void pushEditStep(const std::shared_ptr<const app::EditPatch> &patch, const QString &label);
    void clearEditHistory();
    static constexpr int kMaxEditHistory = 64;
    QVector<EditStep> m_undoSteps;
    QVector<EditStep> m_redoSteps;
    app::EditClipboard m_editClipboard;
    int m_pasteCount = 0;
    QThread *m_editThread = nullptr;
    std::shared_ptr<std::atomic_bool> m_editCancel;
    bool m_editing = false;
    int m_progress = 0;
    bool m_busy = false;
    QString m_filePath;
    QVector<app::FileLayer> m_fileLayers;
    // layerIds 非空 = 只导出这些文件图层（图层右键菜单）；为空 = 按勾选/空间导出规则
    void startExport(const QString &outputPath, const osm::io::SpatialTarget *target,
                     const QStringList &layerIds = {});
    QVector<app::VectorLayer> m_vectorLayers;
    int m_pluginLayerSerial = 0;
    core::DataProviderRegistry m_providerRegistry;
    QString m_activeLayerId;
    QStringList m_pendingFiles;
    bool m_batchLoading = false;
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
    std::shared_ptr<const app::MapScene> m_mapScene;
    TagCountModel *m_tagModel = nullptr;
    QThread *m_thread = nullptr;
    ParseWorker *m_worker = nullptr;
    QThread *m_exportThread = nullptr;
    QThread *m_navigationThread = nullptr;
    std::atomic_bool m_navigationCancel{false};
    ExportWorker *m_exportWorker = nullptr;
    QStringList m_exportLayerIds;
    QThread *m_reprojectThread = nullptr;
    ReprojectWorker *m_reprojectWorker = nullptr;
    QString m_reprojectLayerId;   ///< 触发重投影的源图层（派生图层 id 的前缀）
    QThread *m_layerExportThread = nullptr;
    LayerExportWorker *m_layerExportWorker = nullptr;

    std::shared_ptr<osm::qa::TopologyReport> m_topologyReport;
    osm::qa::QualityReport m_qualityReport;
    QString m_topologyText;
    double m_topologyElapsedMs = 0.0;
    qint64 m_topologyPeakMemoryBytes = -1;
    QString m_taskPhase;
    double m_allChecksElapsedMs = 0;
    QThread *m_allChecksThread = nullptr;
    QPointer<AllChecksWorker> m_allChecksWorker;
    QThread *m_attributesThread = nullptr;
    QPointer<AttributeWorker> m_attributeWorker;
    std::shared_ptr<osm::qa::AttributeReport> m_attributeReport;
    double m_attributesElapsedMs = 0;
    QThread *m_topologyThread = nullptr;
    TopologyWorker *m_topologyWorker = nullptr;
    QThread *m_cleanThread = nullptr;
    CleanWorker *m_cleanWorker = nullptr;
    std::shared_ptr<osm::cleaner::CleanReport> m_cleanReport;
    QString m_cleanText;
    double m_cleanElapsedMs = 0.0;
    qint64 m_cleanPeakMemoryBytes = -1;
};
