#include <QUuid>
#include <QSet>
#include "ChannelPage.h"
#include "infrastructure/DownloadProduct.h"
#include "FixedCaptionButton.h"
#include "localization/Language.h"
#include "SignalTransmitPage.h"
#include "UdsDiagnosticPage.h"
#include "FrameColumnMenu.h"
#include "FrameHeaderView.h"
#include <QMenu>
#include <QAction>
#include <QJsonArray>
#include <QTabWidget>
#include <QTabBar>
#include <QBoxLayout>
#include <QGridLayout>
#include <QFrame>
#include <QComboBox>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QIntValidator>
#include <QGroupBox>
#include <QCheckBox>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>
#include <QProgressBar>
#include <QTableView>
#include <QTableWidget>
#include <QTreeView>
#include <memory>
#include "FrameDataDelegate.h"
#include "FrameTableView.h"
#include <QPlainTextEdit>
#include <QSplitter>
#include <QScrollArea>
#include <QScrollBar>
#include <QHeaderView>
#include <QSortFilterProxyModel>
#include <QFileDialog>
#include <QInputDialog>
#include <QSignalBlocker>
#include <QPersistentModelIndex>
#include <QTimer>
#include <QStyle>
#include <QDialog>
#include <QDialogButtonBox>
#include <QMessageBox>
#include <QSettings>
#include <QFormLayout>
#include <QScopedValueRollback>
#include <QScreen>
#include <QResizeEvent>
#include <QShowEvent>
#include <QtMath>
#include "protocol/FlashJob.h"
namespace host {
namespace {
class DownloadStatusRegion final : public QWidget {
protected:
    bool event(QEvent *event) override {
        const bool handled=QWidget::event(event);
        const bool widthChanged=event->type()==QEvent::Resize &&
            static_cast<QResizeEvent*>(event)->oldSize().width()!=width();
        if(event->type()==QEvent::LayoutRequest||widthChanged){
            if(auto *content=layout()){
                const int height=content->hasHeightForWidth()
                    ?content->totalHeightForWidth(width()):content->totalSizeHint().height();
                const int limit=qMax(height,content->totalMinimumSize().height());
                if(maximumHeight()!=limit)setMaximumHeight(limit);
            }
        }
        return handled;
    }
};
class SignalScrollArea final : public QScrollArea {
public:
    explicit SignalScrollArea(SignalTransmitPage *page){
        setObjectName("signalScrollArea");
        setFrameShape(QFrame::NoFrame);
        setFocusPolicy(Qt::NoFocus);
        setWidget(page);
    }
    QSize minimumSizeHint() const override {
        return widget()?widget()->minimumSizeHint():QScrollArea::minimumSizeHint();
    }
protected:
    void resizeEvent(QResizeEvent *event) override {
        QScrollArea::resizeEvent(event);
        fitPage();
    }
    bool event(QEvent *event) override {
        const bool handled=QScrollArea::event(event);
        if(event->type()==QEvent::LayoutRequest)fitPage();
        return handled;
    }
private:
    void fitPage(){
        // Use the same minimum as the standalone tab. Scroll only when its controls no longer fit.
        if(auto *page=widget())page->resize(viewport()->size().expandedTo(page->minimumSizeHint()));
    }
};
}
static QLabel *label(const QString &text,QWidget *parent=nullptr){auto w=new QLabel(text,parent);w->setTextFormat(Qt::PlainText);return w;}
static QFrame *card(const QString &title,QVBoxLayout *&layout) {
    auto frame=new QFrame;frame->setProperty("card",true);
    layout=new QVBoxLayout(frame);layout->setContentsMargins(12,8,12,8);layout->setSpacing(6);
    auto heading=label(title);heading->setObjectName("sectionTitle");layout->addWidget(heading);return frame;
}
static QLineEdit *edit(const char *name,int maxLength=80){auto w=new QLineEdit;w->setObjectName(name);w->setMaxLength(maxLength);return w;}
static QSpinBox *spin(const char *name,int low,int high) {
    auto s=new QSpinBox;s->setObjectName(name);s->setRange(low,high);s->setButtonSymbols(QAbstractSpinBox::PlusMinus);return s;
}
ChannelPage::ChannelPage(ChannelViewModel *vm,QWidget *parent):QWidget(parent),m_vm(vm) {
    setObjectName(vm->settings().bus==communication::Bus::Lin?"linPage":"canPage");
    build();loadSettings();render();
    connect(vm,&ChannelViewModel::changed,this,&ChannelPage::render);
    connect(vm,&ChannelViewModel::downloadPreflightFailed,this,[this](const QString &detail){
        QMessageBox dialog(QMessageBox::Warning,Language::text(QStringLiteral("下载前核对失败")),
                           detail,QMessageBox::Ok,this);
        dialog.setTextFormat(Qt::PlainText);
        dialog.exec();
    });
    connect(vm,&ChannelViewModel::downloadPreflightConfirmation,this,[this](quint64 token,const QString &detail){
        QMessageBox dialog(QMessageBox::Warning,Language::text(QStringLiteral("导入文件解析失败")),
                           detail,QMessageBox::Ok|QMessageBox::Cancel,this);
        dialog.setTextFormat(Qt::PlainText);
        dialog.setDefaultButton(QMessageBox::Cancel);
        dialog.setEscapeButton(QMessageBox::Cancel);
        m_vm->confirmDownloadPreflight(token,dialog.exec()==QMessageBox::Ok);
    });
    connect(vm,&ChannelViewModel::settingsChanged,this,[this](){if(!m_applying)loadSettings();});
    connect(vm,&ChannelViewModel::logAdded,m_log,[this](const QString &line){m_log->appendPlainText(Language::text(line));});
    connect(&Language::instance(),&Language::changed,this,[this]{const int scroll=m_log->verticalScrollBar()->value();const bool follow=scroll==m_log->verticalScrollBar()->maximum();QStringList lines;for(const auto &line:m_vm->logs())lines.append(Language::text(line));m_log->setPlainText(lines.join('\n'));m_log->verticalScrollBar()->setValue(follow?m_log->verticalScrollBar()->maximum():scroll);});
    connect(vm,&ChannelViewModel::logsCleared,m_log,&QPlainTextEdit::clear);
    auto timer=new QTimer(this);timer->setInterval(ChannelPageInitialValues::elapsedRefreshMs);
    connect(timer,&QTimer::timeout,this,[this](){if(m_vm->taskState()==TaskState::Running && m_elapsed.isValid())
        m_elapsedText->setText(QString("%1 s").arg(m_elapsed.elapsed()/1000.0,0,'f',1));});timer->start();
}
void ChannelPage::build() {
    const bool lin=m_vm->settings().bus==communication::Bus::Lin;
    auto root=new QVBoxLayout(this);root->setContentsMargins(6,0,0,0);root->setSpacing(0);
    m_regions=new QSplitter(Qt::Vertical);m_regions->setObjectName("channelRegions");m_regions->setChildrenCollapsible(false);
    auto hardwareCard=new QFrame;hardwareCard->setProperty("card",true);
    auto hardwareLayout=new QVBoxLayout(hardwareCard);hardwareLayout->setContentsMargins(12,6,12,6);hardwareLayout->setSpacing(6);
    auto status=new QHBoxLayout;
    m_hardwareSummary=label("");m_hardwareSummary->setObjectName("hardwareSummary");m_hardwareSummary->setWordWrap(true);status->addWidget(m_hardwareSummary,1);
    m_connectionStatus=label("");m_connectionStatus->setObjectName("connectionState");m_connectionStatus->setAlignment(Qt::AlignRight|Qt::AlignVCenter);status->addWidget(m_connectionStatus);
    m_connectButton=new QPushButton("连接");m_connectButton->setObjectName("channelConnectButton");
    status->addWidget(m_connectButton);
    hardwareLayout->addLayout(status);
    connect(m_connectButton,&QPushButton::clicked,m_vm,&ChannelViewModel::toggleConnection);
    root->addWidget(hardwareCard);root->addWidget(m_regions,1);

    auto download=new QFrame;download->setObjectName("downloadPanel");download->setProperty("card",true);download->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Minimum);
    auto downloadLayout=new QVBoxLayout(download);downloadLayout->setContentsMargins(12,8,12,8);downloadLayout->setSpacing(6);
    m_images=new QWidget;m_images->setObjectName("imageRegion");
    auto imageGrid=new QGridLayout(m_images);imageGrid->setContentsMargins(0,0,0,0);imageGrid->setHorizontalSpacing(6);imageGrid->setVerticalSpacing(3);
    auto heading=label("下载控制台");heading->setObjectName("sectionTitle");
    m_downloadSettings=new QPushButton("下载设置…");m_downloadSettings->setObjectName("downloadSettings");
    auto imageHeader=new QHBoxLayout;imageHeader->addWidget(heading);imageHeader->addStretch();
    imageHeader->addWidget(m_downloadSettings);imageGrid->addLayout(imageHeader,0,0,1,3);
    connect(m_downloadSettings,&QPushButton::clicked,this,&ChannelPage::editDownload);
    m_flashPath=edit("flashPath",32767);m_flashPath->setPlaceholderText("Flash Driver · BIN / HEX（可选）");
    m_appPath=edit("applicationPath",32767);m_appPath->setPlaceholderText("Application · BIN / HEX");
    m_flashInfo=label("");m_appInfo=label("");m_flashInfo->setObjectName("muted");m_appInfo->setObjectName("muted");
    for(auto info:{m_flashInfo,m_appInfo})info->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    m_imageTable=new QTableWidget(0,2,m_images);m_imageTable->setObjectName("downloadFiles");
    m_imageTable->setHorizontalHeaderLabels({"类型","文件"});m_imageTable->horizontalHeader()->setStretchLastSection(true);
    m_imageTable->setSelectionBehavior(QAbstractItemView::SelectRows);m_imageTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_imageTable->setEditTriggers(QAbstractItemView::NoEditTriggers);m_imageTable->setMinimumHeight(110);
    imageGrid->addWidget(m_imageTable,1,0,1,2);
    auto controls=new QVBoxLayout;auto add=new QPushButton("添加"),remove=new QPushButton("删除"),restore=new QPushButton("默认");
    add->setObjectName("addDownloadFiles");remove->setObjectName("removeDownloadFiles");restore->setObjectName("defaultDownloadFiles");
    controls->addWidget(add);controls->addWidget(remove);controls->addWidget(restore);controls->addStretch();imageGrid->addLayout(controls,1,2);
    connect(m_imageTable,&QTableWidget::cellDoubleClicked,this,[this](int row,int column){if(column==0)changeDownloadRole(row);});
    connect(add,&QPushButton::clicked,this,&ChannelPage::addDownloadFiles);connect(remove,&QPushButton::clicked,this,&ChannelPage::removeDownloadFiles);
    auto deleteFile=new QAction("删除",m_imageTable);
    deleteFile->setObjectName("deleteDownloadFiles");deleteFile->setShortcut(QKeySequence(Qt::Key_Delete));
    deleteFile->setShortcutContext(Qt::WidgetShortcut);deleteFile->setAutoRepeat(false);deleteFile->setEnabled(false);
    m_imageTable->addAction(deleteFile);m_imageTable->setContextMenuPolicy(Qt::ActionsContextMenu);
    connect(deleteFile,&QAction::triggered,this,&ChannelPage::removeDownloadFiles);
    connect(m_imageTable,&QTableWidget::itemSelectionChanged,this,[this,deleteFile]{
        deleteFile->setEnabled(!m_imageTable->selectionModel()->selectedRows().isEmpty());
    });
    connect(restore,&QPushButton::clicked,this,&ChannelPage::restoreDownloadFiles);
    m_flashPath->setParent(this);m_appPath->setParent(this);m_flashPath->hide();m_appPath->hide();
    m_flashInfo->setParent(this);m_appInfo->setParent(this);m_flashInfo->hide();m_appInfo->hide();
    m_browseFlash=new QPushButton(this);m_browseFlash->hide();
    m_flashAddress=edit("flashAddress",10);m_appAddress=edit("applicationAddress",10);
    // Image addresses live in the settings dialog; image selection and task controls stay visible.
    for(auto address:{m_flashAddress,m_appAddress}){address->setParent(this);address->hide();}
    imageGrid->setColumnStretch(1,1);
    auto downloadSplit=new QSplitter(Qt::Vertical);downloadSplit->setObjectName("downloadSplit");downloadSplit->setChildrenCollapsible(false);
    downloadLayout->addWidget(downloadSplit);downloadSplit->addWidget(m_images);
    auto taskRegion=new DownloadStatusRegion;taskRegion->setObjectName("taskRegion");
    auto runLayout=new QVBoxLayout(taskRegion);runLayout->setContentsMargins(8,0,0,0);runLayout->setSpacing(8);
    m_progress=new QProgressBar;m_progress->setObjectName("downloadProgress");m_progress->setRange(0,100);m_progress->setValue(0);m_progress->setMinimumHeight(22);
    auto progressRow=new QHBoxLayout;progressRow->addWidget(m_progress,1);runLayout->addLayout(progressRow);
    auto footer=new QHBoxLayout;footer->setSpacing(8);auto statusLayout=new QVBoxLayout;statusLayout->setSpacing(3);auto statusRow=new QHBoxLayout;statusRow->setSpacing(6);
    auto elapsedLabel=label("总耗时");elapsedLabel->setObjectName("muted");statusRow->addWidget(elapsedLabel);m_elapsedText=label("0.0 s");m_elapsedText->setObjectName("muted");statusRow->addWidget(m_elapsedText);
    m_task=label("等待开始");m_task->setWordWrap(true);m_task->setObjectName("taskText");statusRow->addWidget(m_task,1);statusLayout->addLayout(statusRow);
    m_hint=label("");m_hint->setObjectName("downloadStartHint");m_hint->setWordWrap(true);statusLayout->addWidget(m_hint);
    m_error=label("");m_error->setObjectName("inlineError");m_error->setWordWrap(true);m_error->hide();statusLayout->addWidget(m_error);
    footer->addLayout(statusLayout,1);
    m_start=new FixedCaptionButton("下载",{"下载"});m_start->setObjectName("startButton");m_start->setProperty("primary",true);
    m_cancel=new QPushButton("停止");m_cancel->setObjectName("cancelButton");progressRow->addWidget(m_start);progressRow->addWidget(m_cancel);
    runLayout->addLayout(footer);
    downloadSplit->addWidget(taskRegion);downloadSplit->setSizes({150,110});
    auto tasks=new QTabWidget;m_tasks=tasks;tasks->setObjectName("taskPages");tasks->setDocumentMode(true);
    tasks->tabBar()->setObjectName("taskTabBar");
    tasks->addTab(download,"下载");
    auto diagnosticScroll=new QScrollArea;diagnosticScroll->setObjectName("udsScrollArea");diagnosticScroll->setWidgetResizable(true);
    diagnosticScroll->setFrameShape(QFrame::NoFrame);diagnosticScroll->setWidget(new UdsDiagnosticPage(m_vm));
    tasks->addTab(diagnosticScroll,"UDS 诊断");
    auto *signalScroll=new SignalScrollArea(new SignalTransmitPage(m_vm->signalTransmission()));
    tasks->addTab(signalScroll,"信号发送");m_regions->addWidget(tasks);

    auto outputs=new QSplitter(Qt::Horizontal);m_outputs=outputs;outputs->setObjectName("outputSplit");outputs->setChildrenCollapsible(false);outputs->setMinimumHeight(150);
    QVBoxLayout *frameLayout,*logLayout;auto frameCard=card("报文监视",frameLayout);auto logCard=card("运行日志",logLayout);
    frameLayout->setSpacing(4);
    frameCard->setObjectName("frameMonitorPanel");logCard->setObjectName("eventLogPanel");
    auto frameActions=new QHBoxLayout;
    m_count=label("0 条");m_count->setObjectName("muted");
    auto clear=new QPushButton("清空");clear->setObjectName("clearFrames");
    auto exportButton=new QPushButton("导出");exportButton->setObjectName("exportFrames");m_follow=new QCheckBox("跟随");m_follow->setObjectName("frameFollow");m_follow->setChecked(ChannelPageInitialValues::followFrames);
    // Assign a parent before setVisible(true), which otherwise shows a temporary top-level window.
    m_rxdEnabled=new QCheckBox("RxD使能",frameCard);m_rxdEnabled->setObjectName("rxdEnabled");m_rxdEnabled->setVisible(lin);
    m_rxdEnabled->setToolTip("勾选后显示发送帧在 LIN 硬件接收队列中的 0x3C 回读；不勾选仅隐藏该回读，不影响发送确认。");
    m_scan=new QPushButton("扫描帧头",frameCard);m_scan->setObjectName("scanHeaders");m_scan->setVisible(lin);
    frameActions->addStretch();frameActions->addWidget(m_count);frameActions->addWidget(m_rxdEnabled);frameActions->addWidget(m_follow);
    frameActions->addWidget(m_scan);frameActions->addWidget(clear);frameActions->addWidget(exportButton);frameLayout->addLayout(frameActions);
    m_table=new FrameTableView;m_table->setObjectName("frameTable");m_table->setAlternatingRowColors(true);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setUniformRowHeights(true);m_table->setItemDelegate(new FrameDataDelegate(m_table));m_table->setIndentation(16);
    struct DragAnchor { QPersistentModelIndex index; int top=0; };
    auto dragAnchor=std::make_shared<DragAnchor>();
    connect(m_vm->frames(),&QAbstractItemModel::rowsAboutToBeRemoved,this,[this,dragAnchor](const QModelIndex &parent,int,int){
        dragAnchor->index=QPersistentModelIndex();
        if(parent.isValid()||!m_vm->frames()->hasDisplayFilter()||!m_table->verticalScrollBar()->isSliderDown())return;
        const auto index=m_table->indexAt(QPoint(qMin(50,m_table->viewport()->width()-1),qMin(10,m_table->viewport()->height()-1)));
        if(index.isValid()){dragAnchor->index=index;dragAnchor->top=m_table->visualRect(index).top();}
    });
    auto proxy=new FrameFilterProxy(this);m_frameProxy=proxy;proxy->setIdMaximum(lin?0x3f:0x1fffffff);proxy->setSourceModel(m_vm->frames());
    auto*frameHeader=new FrameHeaderView(m_table);m_table->setHeader(frameHeader);m_table->setModel(proxy);frameHeader->setStretchLastSection(true);
    // Keep the saved logical column numbers stable. Only the visual order changes.
    frameHeader->moveSection(frameHeader->visualIndex(FrameTableModel::NameColumn),6);
    m_table->setSortingEnabled(true);m_table->sortByColumn(0,Qt::AscendingOrder);
    connect(frameHeader,&FrameHeaderView::filterRequested,this,&ChannelPage::configureColumnFilter);
    connect(frameHeader,&QHeaderView::sortIndicatorChanged,this,[this]{saveFrameFilter();});
    connect(proxy, &FrameFilterProxy::filtersChanged, this,
            [this, proxy, frameHeader] {
              QSet<int> active_columns;
              for (int column = 0; column < proxy->columnCount(); ++column) {
                if (proxy->columnActive(column)) {
                  active_columns.insert(column);
                }
              }
              frameHeader->setFilteredColumns(active_columns);
              saveFrameFilter();
            });
    m_table->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_table,&QWidget::customContextMenuRequested,this,[this,proxy](const QPoint &point){
        const auto index=m_table->indexAt(point);if(!index.isValid())return;
        if(!m_table->selectionModel()->isSelected(index))m_table->selectionModel()->setCurrentIndex(index,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
        const auto frames=proxy->selectedFrames(m_table->selectionModel()->selectedRows());if(frames.isEmpty())return;
        QMenu menu(this);menu.setObjectName("frameContextMenu");auto action=menu.addAction(Language::text("导出"));action->setObjectName("exportSelectedFrames");
        if(menu.exec(m_table->viewport()->mapToGlobal(point))==action)exportFrameBatch(frames,"导出选中报文");
    });
    const QList<int> widths={116,96,104,88,78,100,64,186,80,120};for(int i=0;i<widths.size();++i)m_table->setColumnWidth(i,widths[i]);
    auto historyScroll=new QScrollBar(Qt::Vertical);historyScroll->setObjectName("frameHistoryScroll");
    historyScroll->setAccessibleName("历史报文浏览");historyScroll->setVisible(false);
    // The thumb represents the loaded history window, not the tree viewport.
    historyScroll->setStyleSheet("QScrollBar:vertical { width: 12px; margin: 0px; background: #F2F5F9; } QScrollBar::handle:vertical { background: #12889C; min-height: 1px; border-radius: 0px; } QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }");
    auto displayActions=new QHBoxLayout;
    auto t=new QCheckBox("t"),rt=new QCheckBox("rt"),dt=new QCheckBox("dt"),rolling=new QCheckBox("滚动显示"),pause=new QCheckBox("暂停更新");
    pause->setObjectName("framePause");pause->setChecked(false);pause->setToolTip("暂停表格更新，后台继续记录；拖动左侧滚动条浏览历史报文");
    t->setObjectName("frameTimeT");rt->setObjectName("frameTimeRt");dt->setObjectName("frameTimeDt");rolling->setObjectName("frameRolling");
    t->setToolTip("当前系统时间");rt->setToolTip("从记录开始为 0 s 的时刻");dt->setToolTip("相邻记录时间差 / s");
    rolling->setToolTip("同一软件通道、总线类型和 ID 原位更新；半字节连续不变 10 帧后变灰");rt->setChecked(true);
    for(auto box:{t,rt,dt,rolling,pause})displayActions->addWidget(box);displayActions->addStretch();
    exportButton->setToolTip("导出全部缓存，或按照当前各列条件导出筛选后的缓存；不受显示窗口大小影响");
    auto titleItem=frameLayout->takeAt(0);displayActions->insertWidget(0,titleItem->widget());delete titleItem;frameLayout->insertLayout(0,displayActions);
    auto timeColumns=[this,t,rt,dt]{m_table->setColumnHidden(0,!t->isChecked());m_table->setColumnHidden(1,!rt->isChecked());m_table->setColumnHidden(2,!dt->isChecked());m_table->setTreePosition(t->isChecked()?0:rt->isChecked()?1:dt->isChecked()?2:3);};
    for(auto box:{t,rt,dt})connect(box,&QCheckBox::toggled,this,timeColumns);timeColumns();
    connect(rolling,&QCheckBox::toggled,this,[this,pause](bool on){
        m_table->setFrozenStripes(on,FrameTableModel::RowKeyRole);
        m_vm->frames()->setRolling(on);
        m_follow->setEnabled(!on&&!pause->isChecked());
    });
    connect(pause,&QCheckBox::toggled,this,[this,rolling](bool on){
        m_vm->flushMonitorFrames();m_vm->frames()->setPaused(on);rolling->setEnabled(!on);m_follow->setEnabled(!on&&!rolling->isChecked());
        if(!on&&m_follow->isChecked()&&!rolling->isChecked())followLatestFrame();
    });
    auto historyRange=[this,historyScroll]{
        auto *model=m_vm->frames();const qint64 maximum=qMax(qint64(0),model->viewHistoryCount()-FrameTableModel::Capacity);
        historyScroll->setVisible(model->paused()&&maximum>0);
        if(!model->paused())return;
        if(!historyScroll->isSliderDown()){
            QSignalBlocker blocker(historyScroll);const qint64 span=qMax(qint64(0),model->viewHistoryCount()-model->windowSize());
            const int range=int(qMin(span,qint64(1000000000)));
            historyScroll->setRange(0,range);
            historyScroll->setPageStep(span?int(qRound64(double(model->windowSize())*range/span)):model->windowSize());
            historyScroll->setValue(maximum?int(qRound64(double(model->windowStart())*range/maximum)):0);
            historyScroll->setProperty("historyMaximum",maximum);
        }
        const qint64 first=model->windowSize()?model->windowStart()+1:0,last=model->windowStart()+model->windowSize();
        historyScroll->setToolTip(Language::text("缓存第 %1–%2 条 / 共 %3 条").arg(first).arg(last).arg(model->viewHistoryCount()));
    };
    connect(historyScroll,&QScrollBar::valueChanged,this,[this,historyScroll](int value){
        const auto maximum=historyScroll->property("historyMaximum").toLongLong();
        m_vm->frames()->setHistoryStart(historyScroll->maximum()?qRound64(double(value)*maximum/historyScroll->maximum()):0);
        m_table->scrollToTop();
    });
    connect(historyScroll,&QScrollBar::sliderReleased,this,historyRange);
    connect(m_vm->frames(),&FrameTableModel::historyChanged,this,historyRange);
    connect(&Language::instance(),&Language::changed,this,historyRange);historyRange();
    auto savingDisplay=std::make_shared<bool>(false);
    auto saveDisplay=[this,t,rt,dt,rolling,savingDisplay]{if(*savingDisplay)return;auto ui=m_vm->signalTransmission()->working().uiSettings;auto monitor=ui["monitor"].toObject();monitor["t"]=t->isChecked();monitor["rt"]=rt->isChecked();monitor["dt"]=dt->isChecked();monitor["rolling"]=rolling->isChecked();monitor["follow"]=m_follow->isChecked();monitor.remove("filter");ui["monitor"]=monitor;m_vm->signalTransmission()->setUiSettings(ui);};
    for(auto *box:{t,rt,dt,rolling,m_follow})connect(box,&QCheckBox::toggled,this,saveDisplay);
    auto restoreDisplay=[this,t,rt,dt,rolling,timeColumns,savingDisplay]{const auto config=m_vm->signalTransmission()->working().uiSettings.value("monitor").toObject();*savingDisplay=true;
        {QScopedValueRollback<bool>guard(m_restoringMonitor,true);
        t->setChecked(config["t"].toBool());rt->setChecked(config.value("rt").toBool(true));dt->setChecked(config["dt"].toBool());rolling->setChecked(config["rolling"].toBool());m_follow->setChecked(config.value("follow").toBool(true));
        if(config.contains("columnFilters"))m_frameProxy->restoreFilters(config["columnFilters"].toArray());
        else{
            m_frameProxy->restoreFilters(QJsonArray{QJsonObject{{"column",4},{"valuesEnabled",true},{"values",QJsonArray{"Tx","Rx"}}}});
            const auto ids=config["idFilter"].toObject();if(ids["enabled"].toBool()){
                FrameColumnFilter filter;const bool pass=ids.value("pass").toBool(true);filter.all=!pass;bool valid=true;
                for(const auto&v:ids["rules"].toArray()){const auto rule=v.toObject();if(rule["text"].toString().trimmed().isEmpty())continue;FrameCondition c;c.op=pass?FrameFilterOp::Between:FrameFilterOp::NotBetween;c.value=rule["text"].toString();c.base=rule.value("base").toInt(16);filter.conditions.append(c);}
                if(pass&&filter.conditions.isEmpty())filter.valuesEnabled=true;
                QString error;valid=prepareFrameFilter(5,filter,m_vm->settings().bus==communication::Bus::Lin?0x3f:0x1fffffff,error);if(valid)m_frameProxy->setColumnFilter(5,filter);
            }
        }
        m_table->sortByColumn(qBound(0,config.value("sortColumn").toInt(0),FrameTableModel::NameColumn),config.value("sortOrder").toInt()==1?Qt::DescendingOrder:Qt::AscendingOrder);timeColumns();}
        *savingDisplay=false;if(config.contains("filter")||config.contains("idFilter"))saveFrameFilter();};
    connect(m_vm->signalTransmission(),&SignalTransmitViewModel::structureChanged,this,restoreDisplay);restoreDisplay();
    auto expanded=std::make_shared<QSet<QString>>();
    connect(m_table,&QTreeView::expanded,this,[expanded](const QModelIndex &i){expanded->insert(i.data(Qt::UserRole+2).toString());});
    connect(m_table,&QTreeView::collapsed,this,[expanded](const QModelIndex &i){expanded->remove(i.data(Qt::UserRole+2).toString());});
    connect(m_vm->frames(),&QAbstractItemModel::modelReset,this,[this,proxy,expanded]{
        if(expanded->isEmpty()||!m_vm->frames()->rolling())return;
        for(int row=0;row<m_vm->frames()->rowCount();++row){auto source=m_vm->frames()->index(row,0);if(expanded->contains(source.data(Qt::UserRole+2).toString()))m_table->setExpanded(proxy->mapFromSource(source),true);}
    });
    auto historyLayout=new QHBoxLayout;historyLayout->setSpacing(4);historyLayout->addWidget(historyScroll);historyLayout->addWidget(m_table,1);frameLayout->addLayout(historyLayout,1);
    auto logActions=new QHBoxLayout;auto clearLog=new QPushButton("清空");auto exportLog=new QPushButton("导出");
    logActions->addWidget(label(QString("最近 %1 条事件").arg(ChannelPageInitialValues::logCapacity)),1);logActions->addWidget(clearLog);logActions->addWidget(exportLog);logLayout->addLayout(logActions);
    m_log=new QPlainTextEdit;m_log->setObjectName("eventLog");m_log->setReadOnly(true);m_log->setMaximumBlockCount(ChannelPageInitialValues::logCapacity);
    m_log->setPlaceholderText("连接变化、扫描和任务结果将在这里显示。");logLayout->addWidget(m_log);
    frameCard->setMinimumWidth(510);logCard->setMinimumWidth(210);outputs->addWidget(frameCard);outputs->addWidget(logCard);outputs->setSizes({850,330});
    m_regions->addWidget(outputs);m_regions->setStretchFactor(0,0);m_regions->setStretchFactor(1,1);
    connect(tasks,&QTabWidget::currentChanged,this,[this](int index){if(index==0&&isVisible())rememberDownloadFiles();updateRegionSizes();});
    connect(m_regions,&QSplitter::splitterMoved,this,[this]{const auto sizes=m_regions->sizes();const int total=sizes.value(0)+sizes.value(1);if(total>0)(m_tasks->currentIndex()==2?m_signalRatio:m_tasks->currentIndex()==1?m_udsRatio:m_downloadRatio)=double(sizes[0])/total;});
    QTimer::singleShot(0,this,[this]{updateRegionSizes();});
    connect(m_start,&QPushButton::clicked,m_vm,&ChannelViewModel::start);
    connect(m_cancel,&QPushButton::clicked,m_vm,&ChannelViewModel::cancel);
    connect(m_scan,&QPushButton::clicked,m_vm,&ChannelViewModel::scanHeaders);
    connect(clear,&QPushButton::clicked,m_vm->frames(),&FrameTableModel::clear);
    connect(exportButton,&QPushButton::clicked,this,&ChannelPage::exportFrames);
    connect(clearLog,&QPushButton::clicked,m_vm,&ChannelViewModel::clearLogs);
    connect(exportLog,&QPushButton::clicked,this,&ChannelPage::exportLogs);
    const auto count=[this,proxy](){m_count->setText(Language::text("显示 %1 / 缓存 %2 条").arg(proxy->rowCount()).arg(m_vm->frames()->historyCount()));};
    connect(proxy,&QAbstractItemModel::rowsInserted,this,[this,dragAnchor](const QModelIndex &parent,int,int){
        if(!parent.isValid()&&dragAnchor->index.isValid()&&m_table->verticalScrollBar()->isSliderDown()){
            m_table->doItemsLayout();m_table->scrollTo(dragAnchor->index,QAbstractItemView::PositionAtTop);
            if(m_table->verticalScrollMode()==QAbstractItemView::ScrollPerPixel){auto *bar=m_table->verticalScrollBar();bar->setValue(bar->value()+m_table->visualRect(dragAnchor->index).top()-dragAnchor->top);}
        }
        dragAnchor->index=QPersistentModelIndex();
    });
    connect(proxy,&QAbstractItemModel::modelReset,this,[dragAnchor]{dragAnchor->index=QPersistentModelIndex();});
    // Proxy sorting can split one source batch into many insert signals. Scroll only
    // after those signals finish, at most once per display interval; scrollTo forces
    // QTreeView layout and must not run for every partial proxy insertion.
    auto refreshFrames=new QTimer(this);refreshFrames->setSingleShot(true);refreshFrames->setInterval(16);
    refreshFrames->setObjectName("frameRefreshTimer");
    connect(refreshFrames,&QTimer::timeout,this,[this]{
        if(m_follow->isChecked()&&!m_vm->frames()->rolling()&&!m_vm->frames()->paused()&&
           !m_table->verticalScrollBar()->isSliderDown())followLatestFrame();
    });
    // Updating a QLabel's text also invalidates its parent layout in Qt 5.
    // Keep the counter current without relaying out the whole window per batch.
    auto refreshCount=new QTimer(this);refreshCount->setSingleShot(true);refreshCount->setInterval(100);
    refreshCount->setObjectName("frameCountTimer");connect(refreshCount,&QTimer::timeout,this,count);
    const auto scheduleCount=[refreshCount]{if(!refreshCount->isActive())refreshCount->start();};
    const auto scheduleVisibleRefresh=[this,refreshFrames,scheduleCount]{
        scheduleCount();
        if(m_follow->isChecked()&&!m_vm->frames()->rolling()&&!m_vm->frames()->paused()&&!refreshFrames->isActive())refreshFrames->start();
    };
    connect(proxy,&QAbstractItemModel::rowsInserted,this,scheduleVisibleRefresh);
    connect(proxy,&QAbstractItemModel::rowsRemoved,this,scheduleCount);
    connect(proxy,&QAbstractItemModel::modelReset,this,scheduleVisibleRefresh);
    connect(m_vm->frames(),&FrameTableModel::historyChanged,this,scheduleCount);
    connect(&Language::instance(),&Language::changed,this,count);count();
    for(auto e:{m_flashPath,m_appPath,m_flashAddress,m_appAddress})
        connect(e,&QLineEdit::textChanged,this,&ChannelPage::applyForm);
    connect(m_rxdEnabled,&QCheckBox::toggled,this,&ChannelPage::applyForm);
}
void ChannelPage::updateRegionSizes(){
    if(!m_outputs||!m_tasks)return;
    const bool uds=m_tasks->currentIndex()==1;
    m_outputs->setMinimumHeight(uds?qMax(150,qCeil(window()->height()*0.30)):150);
    const int total=qMax(1,m_regions->height()-m_regions->handleWidth());
    const bool signalPage=m_tasks->currentIndex()==2;
    m_tasks->setMinimumHeight(signalPage?qRound(total*0.15):0);
    const int top=qRound(total*(signalPage?m_signalRatio:uds?m_udsRatio:m_downloadRatio));
    m_regions->setSizes({top,total-top});
}
void ChannelPage::resizeEvent(QResizeEvent *event){
    QWidget::resizeEvent(event);
    updateRegionSizes();
}
void ChannelPage::showEvent(QShowEvent *event){
    QWidget::showEvent(event);
    if(!event->spontaneous()&&m_tasks&&m_tasks->currentIndex()==0)rememberDownloadFiles();
}
void ChannelPage::loadSettings() {
    m_loading=true;const auto &s=m_vm->settings();
    m_rxdEnabled->setChecked(s.rxdEnabled);
    m_flashPath->setText(s.flashPath);m_appPath->setText(s.applicationPath);m_flashAddress->setText(s.flashAddress);m_appAddress->setText(s.applicationAddress);
    QJsonArray files;if(!effectiveDownloadFiles(s.downloadFiles,files))files=s.downloadFiles;
    if(files.isEmpty()){
        if(!s.flashPath.isEmpty())files.append(QJsonObject{{"role","driver"},{"path",s.flashPath}});
        if(!s.applicationPath.isEmpty())files.append(QJsonObject{{"role","app"},{"path",s.applicationPath}});
    }
    QSet<QString> selected;QString current;
    for(const auto &index:m_imageTable->selectionModel()->selectedRows())selected.insert(m_imageTable->item(index.row(),0)->data(Qt::UserRole+1).toString());
    if(m_imageTable->currentRow()>=0)current=m_imageTable->item(m_imageTable->currentRow(),0)->data(Qt::UserRole+1).toString();
    m_imageTable->setRowCount(0);
    for(const auto expected:{"driver","boot","calib","app"})for(const auto &value:files){const auto row=value.toObject();if(row.value("role").toString()!=expected)continue;
        appendDownloadFile(expected,row.value("path").toString(),row.value("id").toString());
    }
    for(int i=0;i<m_imageTable->rowCount();++i){const auto identity=m_imageTable->item(i,0)->data(Qt::UserRole+1).toString();
        if(selected.contains(identity))m_imageTable->selectionModel()->select(m_imageTable->model()->index(i,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
        if(identity==current)m_imageTable->setCurrentCell(i,0,QItemSelectionModel::NoUpdate);
    }
    m_loading=false;
}
void ChannelPage::applyForm() {
    if(m_loading || m_applying || m_vm->busy())return;
    auto s=m_vm->settings();s.rxdEnabled=m_rxdEnabled->isChecked();
    s.flashPath=m_flashPath->text();s.applicationPath=m_appPath->text();s.flashAddress=m_flashAddress->text();s.applicationAddress=m_appAddress->text();
    QScopedValueRollback<bool> guard(m_applying,true);m_vm->setSettings(s);
}

void ChannelPage::editDownload() {
    if(m_vm->busy())return;
    const auto original=m_vm->settings();boot::FlashProfile profile;QString message;
    if(!m_vm->flashProfile(profile,message))return;
    QDialog dialog(this);dialog.setObjectName("downloadSettingsDialog");dialog.setWindowTitle(original.softwareId+" · 下载设置");
    dialog.resize(990,520);if(screen())dialog.resize(dialog.size().boundedTo(screen()->availableGeometry().size()-QSize(40,80)));
    auto outer=new QVBoxLayout(&dialog);auto scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto content=new QWidget;auto contentLayout=new QVBoxLayout(content);
    auto repeatGroup=new QGroupBox("重复下载");repeatGroup->setObjectName("repeatDownloadGroup");auto repeatRow=new QHBoxLayout(repeatGroup);contentLayout->addWidget(repeatGroup);
    auto parameterGroup=new QGroupBox("下载参数");parameterGroup->setObjectName("downloadParametersGroup");auto form=new QFormLayout(parameterGroup);form->setContentsMargins(12,10,12,10);form->setSpacing(10);contentLayout->addWidget(parameterGroup);
    scroll->setWidget(content);outer->addWidget(scroll,1);
    auto keyLibrary=edit("keyLibrary",32767);keyLibrary->setText(profile.keyLibrary);
    keyLibrary->setPlaceholderText("未选择 DLL 时，将收到的 seed 原样作为 key 发送");
    keyLibrary->setToolTip("未选择 DLL 时，将收到的 seed 原样作为 key 发送");
    auto keyRow=new QWidget;keyRow->setObjectName("keyLibraryRow");
    auto keyLayout=new QHBoxLayout(keyRow);keyLayout->setContentsMargins(0,0,0,0);
    keyLayout->addWidget(keyLibrary,1);
    auto browseKey=new QPushButton("文件…");browseKey->setObjectName("browseKeyLibrary");keyLayout->addWidget(browseKey);
    connect(browseKey,&QPushButton::clicked,&dialog,[&dialog,keyLibrary]{
        const QDir app(QCoreApplication::applicationDirPath());
        const auto current=keyLibrary->text().trimmed();
        const auto start=current.isEmpty()?app.absolutePath():QFileInfo(app.absoluteFilePath(current)).absolutePath();
        const auto path=QFileDialog::getOpenFileName(&dialog,Language::text("选择 27 DLL"),start,"DLL (*.dll *.DLL)");
        if(!path.isEmpty())keyLibrary->setText(path);
    });
    form->addRow("27 DLL",keyRow);
    auto flow=new QComboBox;flow->setObjectName("downloadFlow");flow->addItem("App起始流程","app");flow->addItem("Boot起始流程","boot");
    flow->setCurrentIndex(profile.flow=="boot"?1:0);
    auto downloadRow=new QWidget;auto downloadRowLayout=new QHBoxLayout(downloadRow);downloadRowLayout->setContentsMargins(0,0,0,0);
    downloadRowLayout->addWidget(label("下载起始流程"));downloadRowLayout->addWidget(flow,1);
    form->addRow(downloadRow);
    auto checksWidget=new QWidget;auto grid=new QGridLayout(checksWidget);grid->setContentsMargins(0,0,0,0);
    QVector<QCheckBox*> stepEnables,negativeChecks,timeoutChecks,errorFrameChecks;
    checksWidget->setStyleSheet("QCheckBox::indicator:disabled { background-color:#D9DDE3;border:1px solid #AAB2BE;border-radius:2px; } QCheckBox:disabled { color:#8993A2; }");
    for(int group=0;group<2;++group){
        const int base=group*6;
        for(int col=0;col<5;++col){auto header=label(QStringList({"步骤","使能","负响应","超时","错误帧"})[col]);header->setObjectName("feedbackHeader");grid->addWidget(header,0,base+col);}
        if(group==0)grid->setColumnMinimumWidth(5,16);
    }
    QVector<QLabel*> stepLabels;
    const int rowsPerColumn=(boot::downloadSteps().size()+1)/2;
    for(int i=0;i<boot::downloadSteps().size();++i){
        const auto &step=boot::downloadSteps()[i];
        const auto id=QString::fromLatin1(step.id);
        const int group=i/rowsPerColumn,base=group*6,row=i%rowsPerColumn+1;
        auto stepLabel=label(QString("%1 · %2").arg(i+1,2,10,QChar('0')).arg(QString::fromUtf8(step.label)));
        stepLabel->setObjectName("step_"+id);stepLabels.append(stepLabel);
        auto stepEnable=new QCheckBox;stepEnable->setObjectName("enable_"+id);
        stepEnable->setChecked(profile.enabled(id));
        stepEnable->setToolTip("勾选：下载时执行该步骤。未勾选：跳过该步骤，负响应、超时和错误帧判定不可用。");
        auto negative=new QCheckBox;negative->setObjectName("negative_"+id);
        negative->setChecked(profile.checksNegativeResponse(id));
        negative->setToolTip("勾选：收到除 78 以外的负响应时停止。未勾选：忽略该负响应并继续流程。");
        auto timeout=new QCheckBox;timeout->setObjectName("timeout_"+id);
        timeout->setChecked(profile.checksTimeout(id));
        timeout->setToolTip(boot::suppressesPositiveResponse(id)?"本步骤开启正响应抑制，超时判定不可用。":"勾选：达到 P2/P2* 或总时限时停止。未勾选：达到时限后忽略该超时并继续下一步。");
        auto errorFrame=new QCheckBox;errorFrame->setObjectName("errorFrame_"+id);
        errorFrame->setChecked(profile.checksErrorFrame(id));
        errorFrame->setToolTip("勾选：本步骤遇到通道错误帧时停止下载。未勾选：记录并丢弃错误帧，继续等待有效响应。");
        grid->addWidget(errorFrame,row,base+4,Qt::AlignHCenter);
        grid->addWidget(stepLabel,row,base);
        grid->addWidget(stepEnable,row,base+1,Qt::AlignHCenter);
        grid->addWidget(negative,row,base+2,Qt::AlignHCenter);
        grid->addWidget(timeout,row,base+3,Qt::AlignHCenter);
        stepEnables.append(stepEnable);negativeChecks.append(negative);timeoutChecks.append(timeout);errorFrameChecks.append(errorFrame);
    }
    grid->setColumnStretch(0,1);grid->setColumnStretch(6,1);
    const auto selectedPolicy=[flow]{
        boot::FlashProfile selected;selected.flow=flow->currentData().toString();return selected;
    };
    auto enableChecks=[stepEnables,negativeChecks,timeoutChecks,errorFrameChecks]{
        for(int i=0;i<negativeChecks.size();++i){
            stepEnables[i]->setEnabled(true);
            const bool active=stepEnables[i]->isChecked();
            const auto id=QString::fromLatin1(boot::downloadSteps()[i].id);
            const bool fixedNegative=boot::requiresNegativeResponseCheck(id);
            if(fixedNegative){QSignalBlocker blocker(negativeChecks[i]);negativeChecks[i]->setChecked(true);}
            negativeChecks[i]->setEnabled(active&&!fixedNegative);
            const bool fixedTimeout=boot::suppressesPositiveResponse(id)||boot::fixedUncheckedTimeout(id);
            if(fixedTimeout){QSignalBlocker blocker(timeoutChecks[i]);timeoutChecks[i]->setChecked(false);}
            timeoutChecks[i]->setEnabled(active&&!fixedTimeout);
            errorFrameChecks[i]->setEnabled(active);
        }
    };
    for(auto stepEnable:stepEnables)connect(stepEnable,&QCheckBox::toggled,&dialog,[enableChecks](bool){enableChecks();});
    connect(flow,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[selectedPolicy,stepEnables,enableChecks](int){
        const auto selected=selectedPolicy();
        for(int i=0;i<stepEnables.size();++i){
            const auto id=QString::fromLatin1(boot::downloadSteps()[i].id);
            stepEnables[i]->setChecked(selected.enabled(id)||(selected.flow=="boot"&&id=="pre1003"));
        }
        enableChecks();
    });
    enableChecks();

    auto policy=label("使能：勾选后执行该步骤；未勾选时跳过，且负响应、超时和错误帧判定不可操作。勾选的判定遇到对应异常时停止。未勾选错误帧时丢弃坏帧并继续等待。App 默认全部使能；Boot 默认启用 10 03，其余 10 02 之前的步骤默认不启用。下载开始后本页不可修改。");policy->setWordWrap(true);policy->setObjectName("muted");
    const auto defaults=ChannelSettings::defaults(original.bus);
    boot::FlashProfile defaultProfile;QString defaultError;boot::FlashProfile::fromJson(defaults.downloadProfile,defaultProfile,defaultError);
    auto enabled=new QCheckBox("重复下载使能（默认关闭）");enabled->setObjectName("repeatDownloadEnabled");enabled->setChecked(original.repeatDownloadEnabled);
    auto decimal=[&](const char *name,int low,int high,int value){auto e=edit(name,10);e->setValidator(new QIntValidator(low,high,e));e->setText(QString::number(value));return e;};
    auto count=decimal("repeatDownloadCount",1,10000,original.repeatDownloadCount),interval=decimal("repeatDownloadIntervalMs",0,86400000,original.repeatDownloadIntervalMs);
    count->setMaximumWidth(90);interval->setMaximumWidth(110);repeatRow->addWidget(enabled);repeatRow->addWidget(label("次数（默认 2）"));repeatRow->addWidget(count);repeatRow->addWidget(label("间隔 / ms（默认 1000）"));repeatRow->addWidget(interval);repeatRow->addStretch();
    count->setEnabled(enabled->isChecked());interval->setEnabled(enabled->isChecked());connect(enabled,&QCheckBox::toggled,count,&QWidget::setEnabled);connect(enabled,&QCheckBox::toggled,interval,&QWidget::setEnabled);
    auto columns=new QWidget;auto columnsLayout=new QHBoxLayout(columns);columnsLayout->setContentsMargins(0,0,0,0);auto lw=new QWidget;auto rw=new QWidget;auto left=new QFormLayout(lw);auto right=new QFormLayout(rw);columnsLayout->addWidget(lw,1);columnsLayout->addWidget(rw,1);form->addRow(columns);
    auto pair=[&](QFormLayout *layout,const QString &title,QLineEdit *field,const QString &baseline){auto row=new QWidget;auto box=new QHBoxLayout(row);box->setContentsMargins(0,0,0,0);auto initial=new QLineEdit(baseline);initial->setReadOnly(true);initial->setCursorPosition(0);initial->setToolTip(baseline);initial->setObjectName("download_default_"+field->objectName());initial->setStyleSheet("QLineEdit { background:#EEF1F4;color:#687582; }");box->addWidget(initial);box->addWidget(field);layout->addRow(title,row);};
    auto header=[&](QFormLayout *layout){auto row=new QWidget;auto box=new QHBoxLayout(row);box->setContentsMargins(0,0,0,0);box->addWidget(label("默认值"),1);box->addWidget(label("使用值"),1);layout->addRow("参数",row);};header(left);header(right);
    QLineEdit *txId=nullptr,*rxId=nullptr,*nad=nullptr;
    if(original.bus==communication::Bus::Can){txId=edit("downloadTxId",10);rxId=edit("downloadRxId",10);txId->setText(original.downloadTxId.isEmpty()?original.requestId:original.downloadTxId);rxId->setText(original.downloadRxId.isEmpty()?original.responseId:original.downloadRxId);pair(right,"Tx ID / hex",txId,original.requestId);pair(right,"Rx ID / hex",rxId,original.responseId);}
    auto hexField=[&](const char *name,int digits,quint32 value){auto e=edit(name,digits);e->setValidator(new QRegularExpressionValidator(QRegularExpression(QString("[0-9A-Fa-f]{1,%1}").arg(digits)),e));e->setText(QString::number(value,16).toUpper());return e;};
    auto h=[](quint32 v){return QString::number(v,16).toUpper();};
    if(original.bus==communication::Bus::Lin){nad=hexField("downloadNad",2,original.nad.toUInt(nullptr,16));pair(right,"NAD / hex",nad,defaults.nad);}
    auto appLevel=hexField("appSecurityLevel",2,profile.appSecurityLevel),bootLevel=hexField("bootSecurityLevel",2,profile.securityLevel);
    appLevel->setText(appLevel->text().rightJustified(2,'0'));bootLevel->setText(bootLevel->text().rightJustified(2,'0'));
    pair(right,"Boot安全等级 / hex",bootLevel,h(defaultProfile.securityLevel).rightJustified(2,'0'));
    pair(right,"App安全等级 / hex",appLevel,h(defaultProfile.appSecurityLevel).rightJustified(2,'0'));
    auto flashAddress=edit("settingsFlashAddress",10),appAddress=edit("settingsApplicationAddress",10),appLength=edit("settingsApplicationLength",10);
    flashAddress->setText(original.flashAddress);appAddress->setText(original.applicationAddress);appLength->setText(original.applicationLength);
    pair(left,"Driver 地址 / hex",flashAddress,defaults.flashAddress);
    auto bootAddress=edit("bootAddress",8),bootLength=edit("bootEraseLength",8);bootAddress->setText(original.bootAddress);bootLength->setText(original.bootEraseLength);
    for(auto field:{bootAddress,bootLength})field->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{1,8}"),field));
    auto bootBAddress=edit("bootBAddress",8),appBAddress=edit("applicationBAddress",8);
    bootBAddress->setText(original.bootBAddress);appBAddress->setText(original.applicationBAddress);
    for(auto field:{bootBAddress,appBAddress}){field->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9A-Fa-f]{0,8}"),field));field->setPlaceholderText("未配置");}
    pair(left,"Boot 地址 / hex",bootAddress,defaults.bootAddress);pair(left,"Boot B 地址 / hex",bootBAddress,defaults.bootBAddress);pair(left,"Boot 长度 / hex",bootLength,defaults.bootEraseLength);
    pair(left,"App 地址 / hex",appAddress,defaults.applicationAddress);pair(left,"App B 地址 / hex",appBAddress,defaults.applicationBAddress);pair(left,"App 长度 / hex",appLength,defaults.applicationLength);
    auto calibAddress=hexField("calibAddress",8,original.calibAddress.toUInt(nullptr,16)),calibLength=hexField("calibLength",8,original.calibLength.toUInt(nullptr,16));
    pair(left,"Calib 地址 / hex",calibAddress,defaults.calibAddress);pair(left,"Calib 长度 / hex",calibLength,defaults.calibLength);
    calibAddress->setToolTip("仅下载显式选择的Calib文件。BIN使用此地址，HEX保留文件绝对地址；目标ECU决定合法范围。");
    calibLength->setToolTip("31 使用填写的擦除长度，34 使用文件实际长度。已识别的 Calib 包会校验 CRC32。");
    for(auto field:{bootLength,appLength})field->setToolTip("31 使用填写的擦除长度，34 使用所选镜像的实际传输长度。HEX 保留源地址，起点与配置不一致时停止下载。");
    auto fingerprint=edit("fingerprintHex",38);fingerprint->setText(original.fingerprintHex);
    QString fpError;const auto defaultFingerprint=boot::t008::fingerprint(QDate::currentDate(),QByteArray("TEST-PLACEHOLDER"),fpError);
    fingerprint->setPlaceholderText("留空使用默认值");pair(left,"F184 / 19 bytes hex",fingerprint,QString::fromLatin1(defaultFingerprint.toHex()).toUpper());
    fingerprint->setToolTip("默认设备号 TEST-PLACEHOLDER 为测试占位；留空时下载使用当天日期。");
    auto erase=hexField("eraseRoutine",4,profile.eraseRoutine),verifyRid=hexField("verifyRoutine",4,profile.verifyRoutine),dependencyRid=hexField("dependencyRoutine",4,profile.dependencyRoutine),did=hexField("identityDid",4,profile.identityDid);
    pair(right,"擦除 RID / hex",erase,h(defaultProfile.eraseRoutine));pair(right,"校验 RID / hex",verifyRid,h(defaultProfile.verifyRoutine));pair(right,"依赖 RID / hex",dependencyRid,h(defaultProfile.dependencyRoutine));pair(right,"身份 DID / hex",did,h(defaultProfile.identityDid));
    auto block=decimal("consecutiveFrameByteLimit",3,4095,profile.consecutiveFrameByteLimit),resetWait=decimal("resetWaitMs",0,60000,profile.resetWaitMs);
    pair(right,"连续帧字节限制",block,QString::number(defaultProfile.consecutiveFrameByteLimit));pair(right,"复位等待 / ms",resetWait,QString::number(defaultProfile.resetWaitMs));
    form->addRow(checksWidget);form->addRow(policy);
    auto error=label("");error->setObjectName("inlineError");error->setWordWrap(true);error->hide();outer->addWidget(error);
    auto buttons=new QDialogButtonBox(QDialogButtonBox::Ok|QDialogButtonBox::Cancel);outer->addWidget(buttons);
    buttons->button(QDialogButtonBox::Ok)->setText("保存");buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    connect(buttons,&QDialogButtonBox::accepted,&dialog,[&](){
        for(auto field:{count,interval,erase,verifyRid,dependencyRid,did,block,resetWait,calibAddress,calibLength})if(!field->hasAcceptableInput()){error->setText("请输入有效范围内的参数");error->show();field->setFocus();return;}
        auto s=m_vm->settings();
        bool appOk=false,bootOk=false;
        const auto appValue=appLevel->text().toUInt(&appOk,16),bootValue=bootLevel->text().toUInt(&bootOk,16);
        if(!appOk||!bootOk||!appLevel->hasAcceptableInput()||!bootLevel->hasAcceptableInput()||
           appValue<1||appValue>0x7d||!(appValue&1)||bootValue<1||bootValue>0x7d||!(bootValue&1)){
            error->setText("解锁等级须为单字节十六进制奇数（01–7D），密钥子功能为该值 + 1。");error->show();return;
        }
        profile.appSecurityLevel=quint8(appValue);profile.securityLevel=quint8(bootValue);
        s.repeatDownloadEnabled=enabled->isChecked();s.repeatDownloadCount=count->text().toInt();s.repeatDownloadIntervalMs=interval->text().toInt();
        s.flashAddress=flashAddress->text();s.applicationAddress=appAddress->text();s.applicationLength=appLength->text();s.fingerprintHex=fingerprint->text().trimmed();
        if(!bootAddress->hasAcceptableInput()||!bootLength->hasAcceptableInput()){error->setText("请输入有效的 Boot 地址和长度");error->show();return;}
        s.bootAddress=bootAddress->text();s.bootEraseLength=bootLength->text();
        s.bootBAddress=bootBAddress->text().trimmed();s.applicationBAddress=appBAddress->text().trimmed();
        s.calibAddress=calibAddress->text().trimmed();s.calibLength=calibLength->text().trimmed();
        if(txId){s.downloadTxId=txId->text();s.downloadRxId=rxId->text();}
        if(nad)s.nad=nad->text().trimmed().toUpper();
        profile.flow=flow->currentData().toString();profile.stepEnabled={};profile.negativeResponseChecks={};profile.timeoutChecks={};profile.errorFrameChecks={};
        for(int i=0;i<stepEnables.size();++i){
            profile.stepEnabled[boot::downloadSteps()[i].id]=stepEnables[i]->isChecked();
            profile.negativeResponseChecks[boot::downloadSteps()[i].id]=negativeChecks[i]->isChecked();
            profile.errorFrameChecks[boot::downloadSteps()[i].id]=errorFrameChecks[i]->isChecked();
            profile.timeoutChecks[boot::downloadSteps()[i].id]=timeoutChecks[i]->isChecked();
        }
        profile.keyLibrary=keyLibrary->text();profile.simulationOnly=false;
        profile.keyProvider=profile.keyLibrary.trimmed().isEmpty()?"seed-as-key":"external-generatekeyex";
        profile.eraseRoutine=quint16(erase->text().toUInt(nullptr,16));profile.verifyRoutine=quint16(verifyRid->text().toUInt(nullptr,16));profile.dependencyRoutine=quint16(dependencyRid->text().toUInt(nullptr,16));profile.identityDid=quint16(did->text().toUInt(nullptr,16));
        profile.consecutiveFrameByteLimit=block->text().toInt();profile.resetWaitMs=resetWait->text().toInt();
        QString message;
        if(!m_vm->updateDownloadSettings(s,profile,message)){error->setText(message);error->show();return;}
        dialog.accept();
    });dialog.exec();
}
void ChannelPage::render() {
    const auto &s=m_vm->settings();
    QString hardware="未选择硬件",port="未选择通道";
    for(const auto&h:m_vm->hardware())if(h.key==s.hardwareKey){hardware=h.label.section(" / SDK channel",0,0).section(" / channel",0,0);port=QString("通道%1").arg(h.controller);break;}
    if(hardware=="未选择硬件"&&!s.hardwareKey.isEmpty())hardware="已选设备未连接";
    if(s.simulation)hardware.replace("模拟 CAN 双通道适配器","模拟CAN双通道适配器").replace("模拟 LIN 双通道适配器","模拟LIN双通道适配器");
    m_hardwareSummary->setText(QString("%1 · %2 · %3 · %4 bit/s").arg(s.simulation?"模拟模式":"在线硬件",hardware,port).arg(s.bitrate));
    m_connectionStatus->setText(connectionText(m_vm->state()));m_connectionStatus->setToolTip(m_vm->healthDetail());
    m_images->setEnabled(!m_vm->busy());m_flashPath->setEnabled(!m_vm->busy());m_browseFlash->setEnabled(!m_vm->busy());
    m_flashInfo->setEnabled(!m_vm->busy());
    const bool connected=m_vm->connected();
    m_connectButton->setText(connected?"断开":"连接");
    m_connectButton->setEnabled(!m_vm->pending()&&(connected?!m_vm->otherTaskBusy():m_vm->canConnect()));
    const bool highlightConnect=!connected;
    if(m_connectButton->property("primary").toBool()!=highlightConnect){
        m_connectButton->setProperty("primary",highlightConnect);
        m_connectButton->style()->unpolish(m_connectButton);
        m_connectButton->style()->polish(m_connectButton);
        m_connectButton->update();
    }
    m_flashAddress->setEnabled(!m_vm->busy());
    m_appAddress->setEnabled(!m_vm->busy());
    m_start->setEnabled(m_vm->canStart());
    const auto hint=m_vm->startHint();
    m_start->setToolTip(hint);m_cancel->setEnabled(m_vm->taskState()==TaskState::Running || m_vm->scanning());
    m_scan->setEnabled(m_vm->canScan());m_scan->setText(m_vm->scanning()?"正在扫描…":"扫描帧头");
    m_scan->setToolTip(m_vm->scanText().isEmpty()?"仅发送 00–3B、3D 帧头，检测从节点响应":m_vm->scanText());
    m_progress->setValue(m_vm->progress());m_task->setText(m_vm->taskText());
    const bool blocked=m_vm->downloadStartBlocked();
    if(m_task->property("downloadStartBlocked").toBool()!=blocked){
        m_task->setProperty("downloadStartBlocked",blocked);
        m_task->style()->unpolish(m_task);m_task->style()->polish(m_task);m_task->update();
    }
    m_flashInfo->setText(imageDescription(s.flashPath));m_appInfo->setText(imageDescription(s.applicationPath));
    m_flashInfo->setToolTip(m_flashInfo->text());m_appInfo->setToolTip(m_appInfo->text());
    m_hint->setText(hint);m_hint->setVisible(!hint.isEmpty());
    m_error->setText(m_vm->error());m_error->setVisible(!m_vm->error().isEmpty());
    if(m_vm->taskState()==TaskState::Running && m_lastTask!=TaskState::Running){
        m_elapsed.restart();m_elapsedText->setText("0.0 s");
    }else if(m_lastTask==TaskState::Running&&m_vm->taskState()!=TaskState::Running&&m_elapsed.isValid()){
        m_elapsedText->setText(QString("%1 s").arg(m_elapsed.elapsed()/1000.0,0,'f',1));
    }
    m_lastTask=m_vm->taskState();

}
void ChannelPage::browseImage(bool flash) {
    const QString current=flash?m_vm->settings().flashPath:m_vm->settings().applicationPath;
    const QString start=current.isEmpty()?QDir::homePath():QFileInfo(current).absolutePath();
    const QString path=QFileDialog::getOpenFileName(this,Language::text("选择镜像"),start,"Firmware (*.bin *.hex *.BIN *.HEX)");
    if(!path.isEmpty())m_vm->chooseImage(flash,path);
}
void ChannelPage::appendDownloadFile(const QString &role,const QString &path,const QString &identity){
    const int row=m_imageTable->rowCount();m_imageTable->insertRow(row);
    const QString title=role=="driver"?"Driver":role=="boot"?"Boot":role=="calib"?"Calib":"App";
    const auto key=role+QChar(0)+path;auto stableId=identity;
    if(stableId.isEmpty())stableId=m_downloadFileIds.value(key);
    if(stableId.isEmpty())stableId=QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_downloadFileIds.insert(key,stableId);
    auto type=new QTableWidgetItem(title);type->setData(Qt::UserRole,role);type->setData(Qt::UserRole+1,stableId);
    type->setToolTip("双击修改类型；同类型最多一个文件，变更后自动排序。");m_imageTable->setItem(row,0,type);m_imageTable->setItem(row,1,new QTableWidgetItem(path));
}
void ChannelPage::changeDownloadRole(int row){
    if(m_vm->busy()||row<0||row>=m_imageTable->rowCount())return;
    const auto original=m_imageTable->item(row,0);const auto oldRole=original->data(Qt::UserRole).toString();
    const auto identity=original->data(Qt::UserRole+1).toString(),path=m_imageTable->item(row,1)->text();
    const QStringList titles={"Driver","Boot","Calib","App"},roles={"driver","boot","calib","app"};
    bool ok=false;const auto chosen=QInputDialog::getItem(this,"修改下载文件类型",path,titles,roles.indexOf(oldRole),false,&ok);
    if(!ok)return;
    if(m_vm->busy()){QMessageBox::warning(this,"文件类型未更改","任务状态已变化，原文件及类型保持不变，请稍后重试。");return;}
    // Settings can reload the table while the modal dialog runs. Re-find the file by its identity.
    row=-1;for(int i=0;i<m_imageTable->rowCount();++i)if(m_imageTable->item(i,0)->data(Qt::UserRole+1).toString()==identity){row=i;break;}
    if(row<0||m_imageTable->item(row,0)->data(Qt::UserRole).toString()!=oldRole||m_imageTable->item(row,1)->text()!=path){
        QMessageBox::warning(this,"文件类型未更改","下载列表已变化，未修改任何其他文件，请重新选择。");return;
    }
    const auto role=roles.value(titles.indexOf(chosen));if(role==oldRole||role.isEmpty())return;
    for(int i=0;i<m_imageTable->rowCount();++i)if(i!=row&&m_imageTable->item(i,0)->data(Qt::UserRole).toString()==role){
        QMessageBox::warning(this,"下载类型冲突",chosen+" 已存在。原文件及类型保持不变，请先处理冲突文件。");return;
    }
    auto item=m_imageTable->item(row,0);item->setData(Qt::UserRole,role);item->setText(chosen);saveDownloadFiles();
}
void ChannelPage::addDownloadFiles(){
    QSettings preferences("Qt-SimpleCN","DownloadFiles");
    const auto saved=(preferences.contains("lastDirectory") ? preferences.value("lastDirectory") : QSettings("Qt-GeneralController","DownloadFiles").value("lastDirectory")).toString();
    const auto initial=QFileInfo(saved).isDir()?saved:QDir::homePath();
    const auto paths=QFileDialog::getOpenFileNames(this,"选择下载文件",initial,"Firmware (*.bin *.hex *.BIN *.HEX)");
    if(!paths.isEmpty())preferences.setValue("lastDirectory",QFileInfo(paths.last()).absolutePath());
    DownloadIssues issues;
    for(const auto &path:paths){
        if(m_vm->busy())break;
        QString suggestedRole,error;
        if(!m_vm->inspectDownloadFile(path,suggestedRole,error,&issues)){
            if(!error.isEmpty())QMessageBox::warning(this,"无法读取下载文件",QFileInfo(path).fileName()+": "+error);
            continue;
        }
        QString choice;
        if(suggestedRole=="driver")choice="Driver";
        else if(suggestedRole=="app")choice="App";
        else if(suggestedRole=="boot")choice="Boot";
        else if(suggestedRole=="calib")choice="Calib";
        else {
            bool ok=false;
            choice=QInputDialog::getItem(this,"导入文件解析失败","无法识别下载包类型："+QFileInfo(path).fileName(),
                                         {"Driver","Boot","Calib","App"},0,false,&ok);
            if(!ok)continue;
        }
        const auto role=choice=="Driver"?QString("driver"):choice=="Boot"?QString("boot"):choice=="Calib"?QString("calib"):QString("app");
        int conflict=-1;for(int row=0;row<m_imageTable->rowCount();++row)if(m_imageTable->item(row,0)->data(Qt::UserRole).toString()==role){conflict=row;break;}
        if(conflict>=0){
            QString existingRole,existingError;
            const bool sameType=!suggestedRole.isEmpty() &&
                m_vm->inspectDownloadFile(m_imageTable->item(conflict,1)->text(),existingRole,existingError) && existingRole==role;
            if(!sameType){QMessageBox::warning(this,"下载类型冲突",choice+" 已有文件，未替换或删除任何已选内容。请先修改/删除冲突项后重新添加。");continue;}
        }
        if(m_vm->busy())break;
        if(conflict>=0)m_imageTable->removeRow(conflict);
        appendDownloadFile(role,path);
        saveDownloadFiles(); // Persist before the next modal prompt can trigger a settings refresh.
    }
    const auto detail=issues.text();
    if(!detail.isEmpty()){
        QMessageBox message(QMessageBox::Warning,Language::text(QStringLiteral("导入文件解析失败")),
                            detail,QMessageBox::Ok,this);
        message.setTextFormat(Qt::PlainText);
        message.exec();
    }
}
void ChannelPage::removeDownloadFiles(){
    if(m_vm->busy())return;
    auto rows=m_imageTable->selectionModel()->selectedRows();std::sort(rows.begin(),rows.end(),[](const QModelIndex &a,const QModelIndex &b){return a.row()>b.row();});
    for(const auto &row:rows)m_imageTable->removeRow(row.row());if(!rows.isEmpty())saveDownloadFiles();
}
void ChannelPage::saveDownloadFiles(){
    QJsonArray files;
    for(const auto role:{"driver","boot","calib","app"})for(int i=0;i<m_imageTable->rowCount();++i){
        if(m_imageTable->item(i,0)->data(Qt::UserRole).toString()!=role)continue;
        const auto path=m_imageTable->item(i,1)->text();files.append(QJsonObject{{"role",role},{"path",path},{"id",m_imageTable->item(i,0)->data(Qt::UserRole+1).toString()}});
    }
    QString error;if(!m_vm->updateDownloadFiles(files,error)){loadSettings();QMessageBox::warning(this,"文件列表未更改",error.isEmpty()?QString("当前任务繁忙，原下载列表保持不变"):error);}
}
void ChannelPage::rememberDownloadFiles(){
    m_entryFiles={};
    for(int i=0;i<m_imageTable->rowCount();++i){
        const auto role=m_imageTable->item(i,0)->data(Qt::UserRole).toString();
        m_entryFiles.append(QJsonObject{{"role",role},{"path",m_imageTable->item(i,1)->text()},{"id",m_imageTable->item(i,0)->data(Qt::UserRole+1).toString()}});
    }
    m_hasEntryFiles=true;
}
void ChannelPage::restoreDownloadFiles(){
    if(!m_hasEntryFiles||m_vm->busy())return;
    QString error;m_vm->updateDownloadFiles(m_entryFiles,error);
}
void ChannelPage::saveFrameFilter() {
  if (m_restoringMonitor || !m_frameProxy) {
    return;
  }
  auto ui = m_vm->signalTransmission()->working().uiSettings;
  auto monitor = ui["monitor"].toObject();
  monitor.remove("filter");
  monitor.remove("idFilter");
  monitor["columnFilters"] = m_frameProxy->saveFilters();
  monitor["sortColumn"] = m_table->header()->sortIndicatorSection();
  monitor["sortOrder"] = int(m_table->header()->sortIndicatorOrder());
  ui["monitor"] = monitor;
  m_vm->signalTransmission()->setUiSettings(ui);
}
void ChannelPage::configureColumnFilter(int column, QPoint position) {
  auto *header = static_cast<FrameHeaderView *>(m_table->header());
  header->setOpenColumn(column);
  FrameColumnMenu menu(m_frameProxy, column, this);
  const auto *action = menu.exec(position);
  if (menu.applied()) {
    m_frameProxy->setColumnFilter(column, menu.result());
  } else if (action && action->property("clearColumnFilter").toBool()) {
    m_frameProxy->setColumnFilter(column, {});
  } else if (action && action->property("frameRuleOperation").isValid()) {
    FrameRuleDialog dialog(
        column, m_frameProxy->headerData(column, Qt::Horizontal).toString(),
        m_frameProxy->columnFilter(column),
        FrameFilterOp(action->property("frameRuleOperation").toInt()),
        m_vm->settings().bus == communication::Bus::Lin ? 0x3f : 0x1fffffff,
        this);
    if (dialog.exec() == QDialog::Accepted) {
      m_frameProxy->setColumnFilter(column, dialog.result());
    }
  }
  header->setOpenColumn(-1);
}
void ChannelPage::followLatestFrame(){
    if(!m_frameProxy||!m_vm->frames()->rowCount())return;
    const auto latest=m_frameProxy->mapFromSource(m_vm->frames()->index(m_vm->frames()->rowCount()-1,0));
    if(latest.isValid())m_table->scrollTo(latest,QAbstractItemView::EnsureVisible);
}
void ChannelPage::exportFrames(){
    const QStringList scopes={Language::text("筛选前全部缓存"),Language::text("筛选后全部缓存")};bool ok=false;
    const auto scope=QInputDialog::getItem(this,Language::text("导出报文"),Language::text("导出范围"),scopes,0,false,&ok);
    if(!ok)return;
    m_vm->flushMonitorFrames();
    const FrameBatch frames=scope==scopes[1]?m_frameProxy->filteredHistory():m_vm->frames()->history();
    exportFrameBatch(frames,"导出当前缓存报文",scope==scopes[0]?m_vm->frames()->peakReads():PeakReadBatch{});
}
void ChannelPage::exportFrameBatch(const FrameBatch &frames,const QString &title,PeakReadBatch raw){
    QString filter="BLF (*.blf)";
    auto user=qEnvironmentVariable("USERNAME");if(user.isEmpty())user=qEnvironmentVariable("USER");if(user.isEmpty())user="user";
    const auto epoch=m_vm->frames()->startedEpochMs();const auto stamp=QDateTime::fromMSecsSinceEpoch(epoch?epoch:QDateTime::currentMSecsSinceEpoch()).toString("yyyyMMdd_HHmmss_zzz");
    QString name="Qt-SimpleCN_"+m_vm->settings().softwareId+"_"+user+"_"+stamp;name.replace(QRegularExpression("[<>:\"/\\\\|?*]"),"_");
    auto file=QFileDialog::getSaveFileName(this,Language::text(title),name,"BLF (*.blf);;ASC (*.asc);;CSV (*.csv)",&filter);
    if(file.isEmpty())return;if(QFileInfo(file).suffix().isEmpty())file+=filter.startsWith("BLF")?".blf":filter.startsWith("CSV")?".csv":".asc";QString error;
    m_vm->log(m_vm->exportFrames(file,frames,error,raw)?"已导出报文："+file:error);
}
void ChannelPage::exportLogs(){
    const auto file=QFileDialog::getSaveFileName(this,Language::text("导出运行日志"),m_vm->settings().softwareId+"-log.txt","Text (*.txt)");
    if(file.isEmpty())return;QString error;m_vm->log(m_vm->exportLogs(file,error)?"已导出日志："+file:error);
}
}
