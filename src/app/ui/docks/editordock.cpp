#include "editordock.h"
#include "appcontroller.h"
#include "ui/widgets/mapcanvaswidget.h"
#include <QAction>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace app {
EditorDock::EditorDock(AppController *ctrl, MapCanvasWidget *canvas, QWidget *parent)
    : QDockWidget(tr("编辑属性"), parent), m_ctrl(ctrl), m_canvas(canvas)
{
    setObjectName(QStringLiteral("EditorDock")); setMinimumWidth(340);
    auto *body = new QWidget(this); auto *layout = new QVBoxLayout(body);
    m_hint = new QLabel(body); m_hint->setWordWrap(true); layout->addWidget(m_hint);
    auto *scroll = new QScrollArea(body); scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
    m_form = new QWidget(scroll); auto *form = new QVBoxLayout(m_form); form->setContentsMargins(0,0,0,0);
    auto *lookup = new QHBoxLayout;
    m_type = new QComboBox(m_form); m_type->addItems({tr("节点"), tr("路径 / 区域"), tr("关系 / 多面区域")});
    m_lookup = new QLineEdit(m_form); m_lookup->setObjectName("EditFeatureId"); m_lookup->setPlaceholderText(tr("输入 OSM ID"));
    auto *find = new QPushButton(tr("读取"), m_form);
    lookup->addWidget(m_type); lookup->addWidget(m_lookup,1); lookup->addWidget(find); form->addLayout(lookup);
    connect(find, &QPushButton::clicked, this, [this] {
        bool ok; const qint64 id = m_lookup->text().toLongLong(&ok);
        if (!ok || !id) { m_hint->setText(tr("请输入有效的非零整数 ID。")); return; }
        openFeature(m_type->currentIndex(), id);
    });
    // 「新建地物」：一个按钮取代原来的新增节点/路线/区域三连。主按钮按属性栏里
    // 选好的地物决定几何（水体就是面、河流就是线），点完直接进绘制状态；但属性栏
    // 是「无」时没有地物可依据，原来会默默退回「一般线」——面根本没入口，这就是
    // 「点新建地物只能画点或线」的原因。现在右侧小箭头常驻「点 / 线 / 区域」三项，
    // 没地物时点主按钮也直接弹这个菜单。
    auto *create = new QToolButton(m_form);
    create->setObjectName(QStringLiteral("CreateFeature"));
    create->setText(tr("新建地物"));
    create->setToolButtonStyle(Qt::ToolButtonTextOnly);
    create->setPopupMode(QToolButton::MenuButtonPopup);
    create->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    create->setToolTip(tr("按属性栏当前地物开始画下一条；点右侧小箭头可直接选点、线、区域。"));
    auto *geometryMenu = new QMenu(create);
    const struct { QString text; int kind; bool area; } geometryEntries[] = {
        { tr("新建点…"), 0, false },
        { tr("新建线…"), 1, false },
        { tr("新建区域…"), 1, true },
    };
    for (const auto &entry : geometryEntries) {
        QAction *action = geometryMenu->addAction(entry.text);
        action->setData(QVariantList{entry.kind, entry.area});
        connect(action, &QAction::triggered, this, [this, entry] {
            beginNewFeature(entry.kind, entry.area);
        });
    }
    create->setMenu(geometryMenu);
    form->addWidget(create);
    connect(create, &QToolButton::clicked, this, [this] { beginNewFeature(-1, false); });
    m_geometry = new QStackedWidget(m_form);
    auto *node = new QWidget(m_geometry); auto *nodeForm = new QFormLayout(node); nodeForm->setContentsMargins(0,0,0,0);
    m_lon = new QDoubleSpinBox(node); m_lat = new QDoubleSpinBox(node);
    m_lon->setObjectName("EditLongitude"); m_lat->setObjectName("EditLatitude");
    m_lon->setRange(-180,180); m_lat->setRange(-90,90);
    for (auto *spin : {m_lon,m_lat}) { spin->setDecimals(7); spin->setSingleStep(.00001); }
    nodeForm->addRow(tr("经度"),m_lon); nodeForm->addRow(tr("纬度"),m_lat); m_geometry->addWidget(node);
    auto *way = new QWidget(m_geometry); auto *wayLayout = new QVBoxLayout(way); wayLayout->setContentsMargins(0,0,0,0);
    m_geometryMode = new QComboBox(way); m_geometryMode->addItems({tr("引用现有节点 ID（空格或换行分隔）"),tr("新建坐标节点（每行：经度,纬度）")});
    wayLayout->addWidget(m_geometryMode);
    m_refs = new QPlainTextEdit(way); m_refs->setObjectName("EditWayReferences"); m_refs->setMaximumHeight(110);
    m_refs->setPlaceholderText(tr("例如：123 456 789；节点必须属于当前文件。"));
    m_coordinates = new QPlainTextEdit(way); m_coordinates->setObjectName("EditWayCoordinates"); m_coordinates->setMaximumHeight(110);
    m_coordinates->setPlaceholderText(tr("114.30,30.60\n114.31,30.61\n区域会自动闭合。"));
    wayLayout->addWidget(m_refs); wayLayout->addWidget(m_coordinates); m_geometry->addWidget(way); form->addWidget(m_geometry);
    auto *relation=new QWidget(m_geometry);auto *relationLayout=new QVBoxLayout(relation);relationLayout->setContentsMargins(0,0,0,0);
    auto *memberHint=new QLabel(tr("关系成员：类型用 node / way / relation；角色可为 outer、inner 或留空。"),relation);memberHint->setWordWrap(true);relationLayout->addWidget(memberHint);
    m_members=new QTableWidget(0,3,relation);m_members->setObjectName("EditRelationMembers");m_members->setHorizontalHeaderLabels({tr("类型"),tr("ID"),tr("角色")});
    m_members->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);m_members->verticalHeader()->hide();m_members->setMinimumHeight(130);m_members->setMaximumHeight(180);relationLayout->addWidget(m_members);
    auto *memberButtons=new QHBoxLayout;auto *addMember=new QPushButton(tr("添加成员"),relation);auto *removeMember=new QPushButton(tr("删除成员行"),relation);
    memberButtons->addWidget(addMember);memberButtons->addWidget(removeMember);relationLayout->addLayout(memberButtons);
    connect(addMember,&QPushButton::clicked,this,[this] {
        const int row=m_members->rowCount();m_members->insertRow(row);
        m_members->setItem(row,0,new QTableWidgetItem(QStringLiteral("way")));m_members->setItem(row,1,new QTableWidgetItem);m_members->setItem(row,2,new QTableWidgetItem);m_dirty=true;updateValidationAction();
    });
    connect(removeMember,&QPushButton::clicked,this,[this] {if(m_members->currentRow()>=0){m_members->removeRow(m_members->currentRow());m_dirty=true;updateValidationAction();}});
    m_geometry->addWidget(relation);
    auto *draw = new QPushButton(tr("在地图上绘制当前新要素"),m_form); draw->setObjectName("DrawNewFeature"); form->addWidget(draw);
    connect(draw,&QPushButton::clicked,this,[this] {
        if (!m_hasFeature || m_id) { m_hint->setText(tr("请先点「新建地物」开始一条新要素。已有要素请直接修改坐标或引用节点。")); return; }
        emit drawRequested(m_kind,m_area);
        m_hint->setText(tr("在地图点击放点；路线/区域按 Enter 或右键完成，Backspace 撤回一点，Esc 取消草稿。"));
    });
    connect(m_geometryMode,&QComboBox::currentIndexChanged,this,[this](int index) {
        m_refs->setVisible(index==0); m_coordinates->setVisible(index==1); if (!m_loading) { m_dirty=true; updateValidationAction(); }
    });
    form->addWidget(new QLabel(tr("原始标签（高级：键值对，双击编辑；上面的属性栏会同步）"),m_form));
    m_tags = new QTableWidget(0,2,m_form); m_tags->setObjectName("EditFeatureTags");
    m_tags->setHorizontalHeaderLabels({tr("标签键"),tr("值")}); m_tags->verticalHeader()->hide();
    m_tags->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch); m_tags->setMinimumHeight(140); form->addWidget(m_tags);
    auto *tagButtons = new QHBoxLayout; auto *add = new QPushButton(tr("添加标签"),m_form); auto *remove = new QPushButton(tr("删除标签行"),m_form);
    tagButtons->addWidget(add);tagButtons->addWidget(remove);form->addLayout(tagButtons);
    connect(add,&QPushButton::clicked,this,[this] { const int row=m_tags->rowCount();m_tags->insertRow(row);
        m_tags->setItem(row,0,new QTableWidgetItem);m_tags->setItem(row,1,new QTableWidgetItem);m_tags->setCurrentCell(row,0);m_tags->editItem(m_tags->item(row,0));m_dirty=true; });
    connect(remove,&QPushButton::clicked,this,[this] { if (m_tags->currentRow()>=0) {m_tags->removeRow(m_tags->currentRow());m_dirty=true;updateValidationAction();} });
    form->addStretch();scroll->setWidget(m_form);layout->addWidget(scroll,1);
    m_apply = new QPushButton(tr("应用到工作区"),body); m_apply->setObjectName("ApplyFeatureEdit"); layout->addWidget(m_apply);
    connect(m_apply,&QPushButton::clicked,this,&EditorDock::apply);
    m_delete = new QPushButton(tr("删除当前节点…"),body);
    m_delete->setObjectName("DeleteFeatureNode");
    m_delete->setToolTip(tr("删除已读取的节点，并从引用路线中移除它；不允许产生无效路径或悬空的关系成员。"));
    layout->addWidget(m_delete);
    connect(m_delete,&QPushButton::clicked,this,&EditorDock::deleteCurrentNode);
    m_validationHint = new QLabel(body);
    m_validationHint->setObjectName(QStringLiteral("EditValidationHint"));
    m_validationHint->setWordWrap(true); layout->addWidget(m_validationHint);
    m_recheck = new QPushButton(tr("复检当前图层"), body);
    m_recheck->setObjectName(QStringLiteral("RecheckEditedLayer")); layout->addWidget(m_recheck);
    connect(m_recheck, &QPushButton::clicked, this, [this] {
        if (!m_dirty && !m_ctrl->busy()) emit recheckRequested();
    });
    auto *footer = new QLabel(tr("修改保留在内存；导出左侧勾选文件时包含编辑内容。源文件不会被覆盖。"),body);
    footer->setWordWrap(true);layout->addWidget(footer);setWidget(body);
    const auto changed=[this] {if (!m_loading) { m_dirty=true; updateValidationAction(); }};
    const auto coordinateChanged=[this] {if(!m_loading){m_dirty=true;m_coordinateDirty=true;updateValidationAction();}};
    connect(m_lon,&QDoubleSpinBox::valueChanged,this,coordinateChanged); connect(m_lat,&QDoubleSpinBox::valueChanged,this,coordinateChanged);
    connect(m_members,&QTableWidget::cellChanged,this,changed);connect(m_refs,&QPlainTextEdit::textChanged,this,changed);connect(m_coordinates,&QPlainTextEdit::textChanged,this,changed);
    connect(m_tags,&QTableWidget::cellChanged,this,[this] {
        if (m_loading) return;
        m_dirty=true; updateValidationAction();
        emit tagsEdited();   // 让属性栏的字段跟着「原始标签」表走，两边不打架
    });
    connect(ctrl,&AppController::busyChanged,this,&EditorDock::refreshState);
    connect(ctrl,&AppController::editingChanged,this,[this] {
        refreshState();
        if (m_ctrl->editing() && m_pendingType>=0) {int type=m_pendingType;auto id=m_pendingId;m_pendingType=-1;load(type,id);}
    });
    connect(ctrl,&AppController::activeLayerChanged,this,[this] {if(m_formLayer!=m_ctrl->activeLayerId()){m_pendingType=-1;m_hasFeature=false;m_dirty=false;}refreshState();});
    connect(ctrl, &AppController::allChecksFinished, this, &EditorDock::updateValidationAction);
    connect(ctrl, &AppController::editApplied, this, &EditorDock::updateValidationAction);
    connect(ctrl, &AppController::editReverted, this, &EditorDock::updateValidationAction);
    connect(ctrl,&AppController::editApplied,this,[this](int type,qint64 id) {
        m_dirty=false;
        const auto data=m_ctrl->editableData();
        const bool exists = data && (type==0?data->nodes.contains(id):type==1?data->ways.contains(id):data->relations.contains(id));
        if (!exists) {
            m_hasFeature=false;m_id=0;m_lookup->clear();fillTagTable({});
            m_canvas->clearSelection();refreshState();
            m_hint->setText(tr("要素 %1 已从工作区删除；引用它的路径已更新。请导出左侧勾选文件保存修改。").arg(id));
            emit featureLoaded();
            show();raise();return;
        }
        load(type,id);
        show();raise();
    });
    connect(ctrl,&AppController::editReverted,this,[this](const QString &label,bool undone) {
        // 撤销/重做换掉的是整份数据，表单里缓存的旧值已经不可信：能重新读到就
        // 重新加载，读不到（这一步把它删了）就清空表单，让用户重新选。
        m_dirty=false;
        const auto data=m_ctrl->editableData();
        const bool exists = m_hasFeature && m_id && data &&
            (m_kind==0?data->nodes.contains(m_id):m_kind==1?data->ways.contains(m_id):data->relations.contains(m_id));
        if (exists) load(m_kind,m_id);
        else if (m_hasFeature && m_id) {m_hasFeature=false;m_id=0;m_lookup->clear();fillTagTable({});m_canvas->clearSelection();emit featureLoaded();}
        refreshState();
        m_hint->setText(undone?tr("已撤销：%1。表单已按当前工作区数据刷新。").arg(label)
                               :tr("已重做：%1。表单已按当前工作区数据刷新。").arg(label));
        show();raise();
    });
    connect(canvas,&MapCanvasWidget::selectionChanged,this,[this] {
        const auto selected=m_canvas->selectedElement();
        if (!m_ctrl->editing() || !selected.valid() || selected.layer>2 || m_ctrl->busy()) return;
        if (selected.fileId!=m_ctrl->activeLayerId()) {m_hint->setText(tr("选中的是其他文件，请停止编辑后切换到对应文件图层。"));return;}
        if (m_dirty) {m_hint->setText(tr("当前表单尚未应用，请先应用或重新读取，再编辑其他要素。"));return;}
        load(selected.layer,selected.id());show();raise();
    });
    m_geometryMode->setCurrentIndex(0);m_coordinates->hide();refreshState();
}
bool EditorDock::currentFeature(int *type, qint64 *id) const
{
    if (!m_ctrl->editing() || !m_hasFeature || m_id <= 0) return false;
    if (m_formLayer != m_ctrl->activeLayerId()) return false;
    if (type) *type = m_kind;
    if (id) *id = m_id;
    return true;
}
bool EditorDock::canLeave()
{
    if (!m_dirty) return true;
    QMessageBox box(QMessageBox::Question,tr("尚未应用的属性"),tr("当前表单尚未应用到工作区，是否放弃这些表单内容？"),QMessageBox::NoButton,this);
    auto *discard=box.addButton(tr("放弃表单内容"),QMessageBox::DestructiveRole);
    box.addButton(tr("返回编辑"),QMessageBox::RejectRole);box.exec();
    if (box.clickedButton()!=discard) return false;
    m_dirty=false;updateValidationAction();return true;
}
void EditorDock::finishSession() {m_canvas->clearDraftGeometry();m_hasFeature=false;m_dirty=false;refreshState();emit featureLoaded();}
void EditorDock::refreshState()
{
    updateValidationAction();
    const bool enabled=m_ctrl->editing()&&!m_ctrl->busy();m_form->setEnabled(enabled);m_apply->setEnabled(enabled&&m_hasFeature);
    m_delete->setEnabled(enabled&&m_hasFeature&&m_kind==0&&m_id!=0);
    findChild<QPushButton*>(QStringLiteral("DrawNewFeature"))->setEnabled(enabled&&m_hasFeature&&!m_id);
    if (!m_ctrl->editing()) m_hint->setText(tr("在“编辑”菜单选择“开始编辑”，编辑左侧当前选中的文件图层。"));
    else if (m_ctrl->busy()) m_hint->setText(tr("正在准备或应用编辑，可使用“取消任务”。"));
    else m_hint->setText(tr("编辑文件：%1\n箭头选择要素，或输入 ID 读取；新增要素可输入数据或在地图绘制。\n"
                            "快捷键：Ctrl+Z 撤销、Ctrl+Y 重做、Ctrl+C / Ctrl+V 复制粘贴、Delete 删除；"
                            "在地图上右键也能调出这些操作。%2")
        .arg(m_ctrl->sourceFileName(),m_ctrl->hasUnsavedEdits(m_ctrl->activeLayerId())?tr("已有修改尚未导出。"):QString()));
}
void EditorDock::updateValidationAction()
{
    if (!m_recheck) return;
    m_recheck->setEnabled(m_ctrl->hasStats() && !m_ctrl->busy() && !m_dirty);
    m_validationHint->setText(m_dirty ? tr("表单尚未应用，请先应用修改，再复检。")
        : m_ctrl->issueSnapshot().complete() ? tr("当前工作区检查已完成，可在结果区查看问题。")
        : m_ctrl->hasStats() ? tr("当前检查结果尚未生成或已失效，可复检当前工作区。")
        : tr("加载数据后可检查；修改应用后请复检。"));
}
void EditorDock::fillTagTable(const QVector<osm::Tag> &tags)
{
    m_tags->setRowCount(tags.size());for (int i=0;i<tags.size();++i) {
        m_tags->setItem(i,0,new QTableWidgetItem(tags[i].key));m_tags->setItem(i,1,new QTableWidgetItem(tags[i].value));
    }
}

// ---------------------------------------------------------------- PresetTarget

QVector<osm::Tag> EditorDock::tags() const
{
    QVector<osm::Tag> out;
    out.reserve(m_tags->rowCount());
    for (int row = 0; row < m_tags->rowCount(); ++row) {
        const auto *key = m_tags->item(row, 0);
        const auto *value = m_tags->item(row, 1);
        const QString text = key ? key->text().trimmed() : QString();
        if (text.isEmpty())
            continue; // 空行不参与合并：用户加了一半标签不该变成空键
        out.append(osm::Tag{text, value ? value->text() : QString()});
    }
    return out;
}

void EditorDock::setTags(const QVector<osm::Tag> &tags)
{
    if (!m_hasFeature)
        return;
    m_loading = true;   // 程序写入不触发 cellChanged 的「用户改动」判定
    fillTagTable(tags);
    m_loading = false;
    m_dirty = true;
    updateValidationAction();
    emit tagsEdited();
}

void EditorDock::setTagValue(const QString &key, const QString &value)
{
    if (!m_hasFeature || key.isEmpty())
        return;
    int row = -1;
    for (int i = 0; i < m_tags->rowCount(); ++i) {
        const auto *item = m_tags->item(i, 0);
        if (item && item->text() == key) { row = i; break; }
    }
    m_loading = true;
    if (value.isEmpty()) {
        if (row >= 0)
            m_tags->removeRow(row);
    } else if (row >= 0) {
        if (m_tags->item(row, 1))
            m_tags->item(row, 1)->setText(value);
        else
            m_tags->setItem(row, 1, new QTableWidgetItem(value));
    } else {
        row = m_tags->rowCount();
        m_tags->insertRow(row);
        m_tags->setItem(row, 0, new QTableWidgetItem(key));
        m_tags->setItem(row, 1, new QTableWidgetItem(value));
    }
    m_loading = false;
    m_dirty = true;
    updateValidationAction();
    emit tagsEdited();
}

bool EditorDock::isNewFeature() const
{
    return m_hasFeature && m_id == 0;
}
void EditorDock::openFeature(int type,qint64 id)
{
    if (m_ctrl->busy()||!canLeave())return;
    show();raise();
    if (!m_ctrl->editing()) {m_pendingType=type;m_pendingId=id;if (!m_ctrl->beginEditing())m_pendingType=-1;return;}
    load(type,id);
}
void EditorDock::load(int type,qint64 id)
{
    const auto data=m_ctrl->editableData();if (!data)return;
    if (type<0||type>2||(type==0?!data->nodes.contains(id):type==1?!data->ways.contains(id):!data->relations.contains(id))) {
        m_hint->setText(tr("当前文件找不到该节点、路径或关系，请检查类型和 ID。"));return;
    }
    // 换成已有要素：画布上那条「已画完、没应用」的草稿就没有主人了
    m_canvas->clearDraftGeometry();
    m_loading=true;m_kind=type;m_id=id;m_formLayer=m_ctrl->activeLayerId();m_area=false;m_hasFeature=true;
    m_type->setCurrentIndex(type);m_lookup->setText(QString::number(id));m_geometry->setCurrentIndex(type);
    if (type==0) {const auto &n=data->nodes[id];m_originalLon=n.lon;m_originalLat=n.lat;m_coordinateDirty=false;m_lon->setValue(n.lon);m_lat->setValue(n.lat);fillTagTable(n.tags);}
    else if(type==1) {const auto &way=data->ways[id];QStringList ids;for(auto node:way.nodeIds)ids.append(QString::number(node));m_refs->setPlainText(ids.join(' '));
        m_area=false;
        if (const auto scene=m_ctrl->mapScene()) for (const auto &f:scene->features)
            if(f.layer==1&&f.id==id){m_area=f.area;break;}
        fillTagTable(way.tags);}
    if(type==2) {
        const auto &relation=data->relations[id];m_members->setRowCount(relation.members.size());
        for(int i=0;i<relation.members.size();++i) {
            const auto &member=relation.members[i];
            m_members->setItem(i,0,new QTableWidgetItem(member.type==osm::RelationMember::Type::Node?QStringLiteral("node"):member.type==osm::RelationMember::Type::Way?QStringLiteral("way"):QStringLiteral("relation")));
            m_members->setItem(i,1,new QTableWidgetItem(QString::number(member.ref)));m_members->setItem(i,2,new QTableWidgetItem(member.role));
        }
        fillTagTable(relation.tags);
    }
    m_geometryMode->setCurrentIndex(0);m_geometryMode->setEnabled(false);m_refs->setVisible(true);m_coordinates->hide();
    m_loading=false;m_dirty=false;refreshState();emit featureLoaded();
}
void EditorDock::beginNewFeature(int kind,bool area)
{
    if (!m_ctrl->editing()) { m_hint->setText(tr("先在「编辑」菜单选择「开始编辑」，再新建地物。")); return; }
    if (m_ctrl->busy()) { m_hint->setText(tr("正在准备或应用编辑，请稍候再新建。")); return; }
    if (!canLeave()) return;
    if (kind < 0) {
        // 主按钮：属性栏有地物就按它的几何；「无」时几何无从推断（原来在这里
        // 默默退回一般线，面就永远画不出来），改为弹菜单让用户自己挑。
        if (!m_preset) {
            if (auto *button = findChild<QToolButton *>(QStringLiteral("CreateFeature")))
                button->showMenu();
            return;
        }
        emit createRequested();
        return;
    }
    emit createRequestedFor(kind, area);
    m_hint->setText(kind == 0
        ? tr("在地图上单击放置节点；画完点「应用」写入工作区。")
        : area ? tr("在地图上连续点击放点形成区域（至少三点），右键或 Enter 完成后点「应用」。")
               : tr("在地图上连续点击放点形成线，右键或 Enter 完成后点「应用」。"));
}
void EditorDock::newFeature(int type,bool area,const QVector<QPointF> &coordinates)
{
    if (!m_ctrl->editing()||m_ctrl->busy()||(!coordinates.isEmpty()?false:!canLeave()))return;
    // 新一轮绘制开始：上一条「已画完、没应用」的草稿先下画布，免得两条叠在一起。
    // setDraftGeometry() 拿到坐标后会由主窗口把新的那条重新推上来。
    m_canvas->clearDraftGeometry();
    m_loading=true;m_kind=type;m_id=0;m_area=area;m_formLayer=m_ctrl->activeLayerId();m_hasFeature=true;
    m_type->setCurrentIndex(type);m_lookup->clear();m_lookup->setPlaceholderText(tr("新要素，ID 自动分配"));
    m_geometry->setCurrentIndex(type);m_refs->clear();m_coordinates->clear();
    // 新建要素直接按当前地物播种标签：画完再手打 natural=water 的时代结束了。
    // 字段默认值（如 motorway 的 oneway=yes）也只在这里套——给已有要素补默认值
    // 等于凭空改数据，那条路径在 PresetBar 里被 isNewFeature() 拦着。
    QVector<osm::Tag> seed;
    if (m_preset && m_preset->supports(type, area)) {
        preset::MergeResult merged = preset::mergePreset(m_preset, nullptr, {});
        for (const preset::Field &field : m_preset->fields) {
            if (!field.defaultValue.isEmpty()
                && preset::tagValue(merged.tags, field.key).isEmpty())
                preset::setTagValue(merged.tags, field.key, field.defaultValue);
        }
        seed = merged.tags;
    }
    fillTagTable(seed);
    m_geometryMode->setEnabled(true);m_geometryMode->setCurrentIndex(1);m_refs->hide();m_coordinates->show();
    if(type==0) {m_lon->setValue(coordinates.isEmpty()?0:coordinates.first().x());m_lat->setValue(coordinates.isEmpty()?0:coordinates.first().y());}
    else {QStringList rows;for(const auto &c:coordinates)rows.append(QStringLiteral("%1,%2").arg(c.x(),0,'f',7).arg(c.y(),0,'f',7));m_coordinates->setPlainText(rows.join('\n'));}
    m_loading=false;m_dirty=!coordinates.isEmpty();refreshState();emit featureLoaded();show();raise();
}
void EditorDock::setDraftGeometry(int type,bool area,const QVector<QPointF> &coordinates)
{
    if (!m_ctrl->editing()||m_ctrl->busy()||coordinates.isEmpty())return;
    if (!m_hasFeature||m_id||m_kind!=type||m_area!=area) newFeature(type,area);
    m_loading=true;
    if (type==0) {m_lon->setValue(coordinates.first().x());m_lat->setValue(coordinates.first().y());}
    else {m_geometryMode->setCurrentIndex(1);QStringList rows;
        for(const auto &c:coordinates) rows.append(QStringLiteral("%1,%2").arg(c.x(),0,'f',7).arg(c.y(),0,'f',7));
        m_coordinates->setPlainText(rows.join('\n'));}
    m_loading=false;m_dirty=true;updateValidationAction();show();raise();
    m_hint->setText(tr("草稿已画在画布上并填入表单；可补充标签后点「应用」写入工作区，点「取消」放弃。"));
}
void EditorDock::apply()
{
    m_apply->setFocus(); // commit an active table cell editor before reading it
    if (m_kind!=m_type->currentIndex() || (m_id && m_lookup->text().toLongLong()!=m_id) ||
        (!m_id && !m_lookup->text().trimmed().isEmpty())) {
        m_hint->setText(tr("类型或 ID 已改变，请先点击“读取”，再修改该要素。"));return;
    }
    if (m_id&&!m_dirty) {m_hint->setText(tr("当前属性没有修改。"));return;}
    if (!m_hasFeature||m_formLayer!=m_ctrl->activeLayerId())return;
    // 新建要素按预设的必填字段把关：缺名称的学校、缺类型的道路先拦住，
    // 免得写进工作区再被属性检查挨个报一遍。已有要素不拦（历史数据本来就可能缺）。
    if (isNewFeature() && m_preset) {
        for (const preset::Field &field : m_preset->fields) {
            if (!field.required) continue;
            bool found = false;
            for (int row = 0; row < m_tags->rowCount() && !found; ++row) {
                const auto *key = m_tags->item(row, 0);
                const auto *value = m_tags->item(row, 1);
                found = key && key->text() == field.key && value && !value->text().isEmpty();
            }
            if (!found) { m_hint->setText(tr("「%1」是必填项，请先在属性栏填写。").arg(field.label)); return; }
        }
    }
    EditRequest r;r.type=m_kind;r.id=m_id;r.area=m_area;r.lon=(m_id&&!m_coordinateDirty)?m_originalLon:m_lon->value();r.lat=(m_id&&!m_coordinateDirty)?m_originalLat:m_lat->value();
    const auto fail=[this](const QString &s){m_hint->setText(s);};
    for(int row=0;row<m_tags->rowCount();++row) {
        const auto key=m_tags->item(row,0)?m_tags->item(row,0)->text().trimmed():QString();
        const auto value=m_tags->item(row,1)?m_tags->item(row,1)->text():QString();
        if (key.isEmpty()) continue;   // 半行的空标签不该变成空键写进数据
        if (!preset::validTagKey(key)) { fail(tr("标签键不能包含空格或 = ：%1").arg(key)); return; }
        r.tags.append({key,value});
    }
    if(r.type==1) {
        if(m_id||m_geometryMode->currentIndex()==0) {
            for(const auto &s:m_refs->toPlainText().split(QRegularExpression(QStringLiteral("[\\s,;]+")),Qt::SkipEmptyParts)) {
                bool ok;auto id=s.toLongLong(&ok);if(!ok||!id){fail(tr("引用节点 ID 必须是非零整数。"));return;}r.nodeIds.append(id);
            }
        } else {
            for(const auto &line:m_coordinates->toPlainText().split('\n',Qt::SkipEmptyParts)) {
                const auto xy=line.trimmed().split(QRegularExpression(QStringLiteral("[\\s,;]+")),Qt::SkipEmptyParts);
                bool a=false,b=false;if(xy.size()!=2){fail(tr("坐标每行需为：经度,纬度。"));return;}
                const double lon=xy[0].toDouble(&a),lat=xy[1].toDouble(&b);
                if(!a||!b){fail(tr("坐标必须为有效数字。"));return;}r.coordinates.append({lon,lat});
            }
        }
    }
    if(r.type==2) {
        for(int row=0;row<m_members->rowCount();++row) {
            const auto text=[&](int column){auto *item=m_members->item(row,column);return item?item->text():QString();};
            osm::RelationMember member;
            if(text(0)==QLatin1String("node"))member.type=osm::RelationMember::Type::Node;
            else if(text(0)==QLatin1String("way"))member.type=osm::RelationMember::Type::Way;
            else if(text(0)==QLatin1String("relation"))member.type=osm::RelationMember::Type::Relation;
            else {fail(tr("成员类型只能是 node、way 或 relation。"));return;}
            bool ok;member.ref=text(1).toLongLong(&ok);if(!ok||!member.ref){fail(tr("成员 ID 必须为非零整数。"));return;}
            member.role=text(2);r.members.append(member);
        }
    }
    m_ctrl->submitEdit(r);
}

void EditorDock::deleteCurrentNode()
{
    if (!m_ctrl->editing() || m_ctrl->busy()) return;
    if (!m_hasFeature || m_kind!=0 || !m_id || m_formLayer!=m_ctrl->activeLayerId()) {
        show();raise();m_hint->setText(tr("请先用箭头选择当前文件的节点，或输入节点 ID 并点击“读取”。"));return;
    }
    if (m_type->currentIndex()!=0 || m_lookup->text().toLongLong()!=m_id) {
        m_hint->setText(tr("类型或 ID 已改变，请先点击“读取”，再删除该节点。"));return;
    }
    QMessageBox box(QMessageBox::Warning,tr("删除节点"),
        tr("确定删除当前文件中的节点 %1？\n\n该节点会从所有引用路线中移除，前后节点直接连接；闭合区域保持闭合。"
           "若路径会失效，或节点仍是关系成员，将拒绝删除。\n\n删除只应用到工作区，导出左侧勾选文件后保存；源文件不会被覆盖。%2")
            .arg(m_id).arg(m_dirty?tr("\n当前节点尚未应用的表单内容将一并放弃。"):QString()),
        QMessageBox::NoButton,this);
    auto *confirm=box.addButton(tr("删除节点"),QMessageBox::DestructiveRole);
    auto *cancel=box.addButton(tr("取消"),QMessageBox::RejectRole);box.setDefaultButton(cancel);box.exec();
    if (box.clickedButton()!=confirm) return;
    EditRequest request;request.type=0;request.id=m_id;request.remove=true;
    m_ctrl->submitEdit(request);
}
}
