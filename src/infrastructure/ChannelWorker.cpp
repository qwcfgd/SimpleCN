#include "domain/TraceClock.h"
#include "ChannelWorker.h"
#include "DownloadProduct.h"
#include <atomic>
#include "model/FramePresentation.h"
#include <QScopedValueRollback>
#include <QThread>
#ifdef Q_OS_WIN
#include <QWinEventNotifier>
#endif
#include <algorithm>
#include <cstring>
#include "protocol/PluginKey.h"
namespace host {
using namespace communication;
static CanBusState observedCanState(CanBusState readStatus,CanBusState liveStatus){
    if(readStatus==CanBusState::BusOff||liveStatus==CanBusState::BusOff)return CanBusState::BusOff;
    if(readStatus==CanBusState::Fatal||liveStatus==CanBusState::Fatal)return CanBusState::Fatal;
    return readStatus==CanBusState::Warning?readStatus:liveStatus;
}
static bool pcanBusHeavy(unsigned long status){
    return (status&~PCAN_ERROR_QRCVEMPTY)==PCAN_ERROR_BUSHEAVY;
}
static bool pcanResetWarning(CanBusState observed,unsigned long readStatus,CanBusState live,unsigned long liveStatus){
    return (observed==CanBusState::Warning||live==CanBusState::Warning)
        && (observed!=CanBusState::Warning||pcanBusHeavy(readStatus))
        && (live!=CanBusState::Warning||pcanBusHeavy(liveStatus));
}
static bool downloadInputsReady(const ChannelSettings &s){
    if(s.downloadFiles.isEmpty())return imageReady(s.applicationPath)&&imageReady(s.flashPath);
    QJsonArray files;if(!effectiveDownloadFiles(s.downloadFiles,files))return false;
    bool program=false,driver=false;
    for(const auto &value:files){
        const auto row=value.toObject();const auto role=row.value("role").toString();
        if(!imageReady(row.value("path").toString()))return false;
        driver|=role=="driver";program|=role=="boot"||role=="calib"||role=="app";
    }
    return program&&driver;
}
static quint64 nextPeakClockDomain(){
    static std::atomic<quint64> sequence{0};
    return sequence.fetch_add(1,std::memory_order_relaxed)+1;
}
void ChannelWorker::stampPeakRead(FrameRecord &record){
    if(!m_peakClockDomain)return;
    if(record.hardwareUs<m_lastPeakStamp)m_peakClockDomain=nextPeakClockDomain();
    record.peakClockDomain=m_peakClockDomain;
    m_lastPeakStamp=record.hardwareUs;
}
QSharedPointer<PeakRead> ChannelWorker::peakEvent(){
    auto event=QSharedPointer<PeakRead>::create();
    event->session=m_peakSession;event->sequence=++m_peakSequence;
    event->channel=m_settings.softwareId;event->hardwareKey=m_session->configuration().hardwareKey;
    event->boundHandle=m_session->configuration().preferredHandle;event->hostCaptureUs=captureTimeUs();
    return event;
}
PeakReadBatch ChannelWorker::capturePlin(const TLINRcvMsg *messages,DWORD count,TLINError status,bool monitor){
    PeakReadBatch reads;
    if(!m_peakClockDomain || !count)return reads;
    reads.reserve(int(count));
    for(DWORD i=0;i<count;++i){
        const auto &m=messages[i];auto r=peakEvent();
        r->hardwareHandle=m.hHw;r->timestampUs=m.TimeStamp;r->sdkReadStatus=status;
        r->fields=PlinReadFields{m.Type,m.FrameId,m.Length,m.Direction,m.ChecksumType,m.Checksum,m.ErrorFlags};
        std::copy_n(m.Data,8,r->data.begin());
        if(m.hHw==r->boundHandle){
            if(monitor && m.Type==mstStandard){
                FrameRecord stamp;stamp.hardwareUs=m.TimeStamp;stampPeakRead(stamp);
            }
            r->clockDomain=m_peakClockDomain;
        }
        reads.append(r);
    }
    emit peakReads(reads);return reads;
}
PeakReadBatch ChannelWorker::capturePcan(const TPCANMsg *messages,const TPCANTimestamp *stamps,DWORD count,bool tail,unsigned long status){
    PeakReadBatch reads;
    if(!m_peakClockDomain)return reads;
    for(DWORD i=0;i<count+DWORD(tail);++i){
        const auto &m=messages[i];const auto &t=stamps[i];auto r=peakEvent();
        r->hardwareHandle=r->boundHandle;r->sdkReadStatus=(i<count || status==PCAN_ERROR_ILLDATA)?PCAN_ERROR_OK:status;
        r->timestampUs=(quint64(t.millis_overflow)<<32)*1000+quint64(t.millis)*1000+t.micros;
        if(i<count){FrameRecord stamp;stamp.hardwareUs=r->timestampUs;stampPeakRead(stamp);}
        r->clockDomain=m_peakClockDomain;
        r->fields=PcanReadFields{m.ID,m.MSGTYPE,m.LEN,t.millis,t.millis_overflow,t.micros};
        std::copy_n(m.DATA,8,r->data.begin());reads.append(r);
    }
    if(!reads.isEmpty())emit peakReads(reads);
    return reads;
}
bool ChannelWorker::clearLinQueue(){
    return m_lin->clearMsgObserved([this](const TLINRcvMsg *m,DWORD n,TLINError status){capturePlin(m,n,status,false);});
}
void ChannelWorker::noteLinCancel(const QString &origin){
    if(m_linEvidence){
        auto r=peakEvent();r->fields=LinCancelFields{origin};emit peakReads({r});
    }
}
static void stampFrame(FrameRecord &record){
    const auto now=QDateTime::currentDateTime();record.epochMs=now.toMSecsSinceEpoch();
    record.timestamp=now.toString("HH:mm:ss.zzz");
    record.captureUs=captureTimeUs();
}
class PreviewBackend final : public HardwareBackend {
public:
    explicit PreviewBackend(Bus bus):m_bus(bus){}
    Bus bus() const override{return m_bus;}
    HardwareChannels scan(QString &error) override {
        error.clear();HardwareChannels list;
        for(int port=1;port<=2;++port) {
            HardwareChannel h;h.bus=m_bus;h.handle=(m_bus==Bus::Can?0xf100:0xf200)+port;
            h.key=QString("preview:%1:%2").arg(m_bus==Bus::Can?"CAN":"LIN").arg(port);
            h.label=m_bus==Bus::Can?"模拟 CAN 双通道适配器":"模拟 LIN 双通道适配器";
            h.deviceId=1;h.controller=port;h.persistentIdentity=true;list.append(h);
        }return list;
    }
    bool open(const HardwareChannel &,const SoftwareChannelConfiguration &,QString &error) override{error.clear();return true;}
    bool close(QString &error) override{error.clear();return true;}
    Health health(QString &detail) override{detail="模拟通道已就绪";return Health::Ready;}
private:Bus m_bus;
};
void ChannelWorker::initialize() {
    Q_ASSERT(QThread::currentThread()==thread());
    m_traceEnabled=qEnvironmentVariableIsSet("QTBOOTLOADER_TRACE_DIR");
    if(m_traceEnabled&&!m_safeTrace.open(qEnvironmentVariable("QTBOOTLOADER_TRACE_DIR")))traceFailure();
    m_signal=std::make_unique<SignalTransmitter>();
    m_signal->drainReceived=[this]{receive();return m_receiveDrained;};
    connect(m_signal.get(),&SignalTransmitter::statusChanged,this,[this](signal::RunStatus status){
        if(!signal::active(status.state)&&!status.cleanupPending)m_operations.release(OperationCoordinator::Task::Signal);
        if(m_receive&&m_settings.bus==Bus::Can&&!m_settings.simulation){
            if(signal::active(status.state))m_receive->setInterval(m_canNotifier?20:1);else if(!m_running)m_receive->setInterval(20);
        }
        emit signalStatus(status);
    });
    connect(m_signal.get(),&SignalTransmitter::events,this,[this](signal::BusFrameEvents events){projectSignalEvents(events);emit busEvents(events);});
    connect(m_signal.get(),&SignalTransmitter::notice,this,&ChannelWorker::logMessage);
    connect(m_signal.get(),&SignalTransmitter::canRecoveryNeeded,this,[this](int state,quint64 connection){
        if(m_can&&m_session&&m_session->state()==ConnectionState::Connected&&connection==m_session->generation())handleCanState(static_cast<CanBusState>(state),m_can->lastErrorText());
    },Qt::QueuedConnection);
    m_receive=new QTimer(this);m_receive->setInterval(20);m_receive->setTimerType(Qt::PreciseTimer);connect(m_receive,&QTimer::timeout,this,&ChannelWorker::receive);
    m_receivePump=new QTimer(this);m_receivePump->setSingleShot(true);m_receivePump->setTimerType(Qt::PreciseTimer);
    connect(m_receivePump,&QTimer::timeout,this,&ChannelWorker::receive);
    m_scan=new QTimer(this);connect(m_scan,&QTimer::timeout,this,&ChannelWorker::scanTick);
    m_repeat=new QTimer(this);m_repeat->setSingleShot(true);m_repeat->setTimerType(Qt::PreciseTimer);
    connect(m_repeat,&QTimer::timeout,this,&ChannelWorker::beginPreviewRound);
    createSession();m_receive->start();emit ready();
}
bool ChannelWorker::traceRecord(const QString &direction,quint32 id,int dlc,const QByteArray &data,bool valid,const TraceTiming &timing){
    if(!m_traceEnabled)return true;
    if(m_traceFailed)return false;
    if(m_safeTrace.append(direction,id,dlc,data,QDateTime::currentMSecsSinceEpoch(),captureTimeUs(),valid && m_traceDiagnosticIds.contains(id),timing))return true;
    traceFailure();return false;
}
void ChannelWorker::traceDeadline(const QString &kind,int limit,qint64 elapsed){
    TraceTiming timing;timing.timeoutKind=kind;timing.timeoutLimitMs=limit;timing.timeoutElapsedMs=elapsed;
    if(kind=="CAN_N_AS"||kind=="CAN_N_AR")for(int i=m_canEchoes.size()-1;i>=0;--i)if(m_canEchoes[i].owner==m_canTransport.get()){timing.sendCallUs=m_canEchoes[i].sendCallUs;break;}
    traceRecord("TIMEOUT",0,0,{},false,timing);
}
void ChannelWorker::traceFailure(){
    if(m_traceFailed)return;
    m_traceFailed=true;
    emit logMessage("Trace write failed: evidence incomplete; transmission disabled.");
    QMetaObject::invokeMethod(this,[this]{
        if(m_canTransport)m_canTransport->linkFailed("Trace write failed: evidence incomplete");
        if(m_signal)m_signal->linkFailed("Trace write failed: evidence incomplete");
        if(m_running)failPreview("Trace write failed: evidence incomplete");
    },Qt::QueuedConnection);
}
void ChannelWorker::createSession() {
    m_canBlocked=m_canHealthInitialized=false;
    m_reportedCanState=CanBusState::Unsupported;
    stopReceiveNotifier();
    m_session.reset();m_can.reset();m_lin.reset();m_canEchoes.clear();
    SoftwareChannelConfiguration config;QString error;
    if(!m_settings.toConfiguration(config,error)){emit logMessage(error);return;}
    std::unique_ptr<HardwareBackend> backend;
    if(m_settings.simulation){backend.reset(new PreviewBackend(m_settings.bus));}
    else if(m_settings.bus==Bus::Lin){m_lin=m_linFactory?m_linFactory():createLinHardware();backend=sessionBackend(*m_lin);}
    else {m_can=m_canFactory?m_canFactory():createCanHardware();backend=sessionBackend(*m_can);}
    m_session.reset(new SoftwareChannel(config,std::move(backend)));
    connect(m_session.get(),&SoftwareChannel::enumerationMeasured,this,[this](qint64 elapsedUs){
        if(m_traceEnabled&&m_can){TraceTiming timing;timing.hardwareOperation="CAN_ENUMERATE";timing.hardwareDurationUs=elapsedUs;traceRecord("PROFILE",0,0,{},false,timing);}
    });
    connect(m_session.get(),&SoftwareChannel::hardwareChanged,this,&ChannelWorker::hardwareChanged);
    connect(m_session.get(),&SoftwareChannel::stateChanged,this,[this](ConnectionState s,const QString &detail){
        if(s==ConnectionState::Connected) {
            emit connectionGenerationChanged(m_session->generation());
            const auto c=m_session->configuration();
            m_settings.hardwareKey=c.hardwareKey;m_settings.handle=c.preferredHandle;
            const bool peak=!m_settings.simulation &&
                ((m_lin && c.hardwareKey.startsWith("lin:")) || (m_can && c.hardwareKey.startsWith("can:")));
            m_peakClockDomain=peak?nextPeakClockDomain():0;
            m_lastPeakStamp=0;
            m_peakSession=peak?QUuid::createUuid():QUuid();m_peakSequence=0;m_linSubmission=0;
            m_linEvidence=peak && m_lin && qEnvironmentVariableIntValue("SIMPLECN_PEAK_LIN_EVIDENCE")==1;
            if(m_linEvidence){
                m_lin->setWriteObserver([this](const TLINMsg &msg,const TLINError *result){
                    const auto observedUs=captureTimeUs();
                    if(!result){m_submittedMessage=msg;m_writeBeginUs=observedUs;++m_linSubmission;return;}
                    const auto &sent=m_submittedMessage;
                    auto r=peakEvent();r->hostCaptureUs=observedUs;
                    r->fields=PlinWriteFields{m_linSubmission,m_writeBeginUs,*result,sent.FrameId,sent.Length,sent.Direction,sent.ChecksumType,sent.Checksum};
                    std::copy_n(sent.Data,8,r->data.begin());emit peakReads({r});
                });
            }else if(m_lin)m_lin->setWriteObserver({});
            emit bindingChanged(c.hardwareKey,c.preferredHandle);
            bindCanReceiveNotifier(!m_reconnectingCan);
        }
        if(m_reconnectingCan){
            if(s==ConnectionState::Connected)emit stateChanged(s,detail,true);
            return;
        }
        emit stateChanged(s,detail);
        emit logMessage(connectionText(s)+(detail.isEmpty()?QString():" · "+detail));
    });
    connect(m_session.get(),&SoftwareChannel::healthChanged,this,[this](Health health,const QString &detail){
        if(m_can){
            const auto status=m_can->lastErrorCode();
            const auto observed=m_can->classifyStatus(status);
            const auto live=m_can->busState();
            if(live!=CanBusState::Unsupported){
                const auto state=observedCanState(observed,live);
                handleCanState(state,detail,pcanResetWarning(observed,status,live,m_can->lastErrorCode()));return;
            }
        }
        if(m_lin && m_running && health!=Health::Ready && health!=Health::Sleeping)
            failPreview(detail);
        emit healthChanged(health,detail,m_reconnectingCan);
    });
    connect(m_session.get(),&SoftwareChannel::connectionClosing,this,[this](){
        stopReceiveNotifier();
        if(m_signal){m_signal->stop();m_signal->hardwareClosed();}
        m_canBlocked=m_canHealthInitialized=false;
        m_reportedCanState=CanBusState::Unsupported;
        cancelTask();clearProtocol();m_diagnosticDids.clear();if(m_scanning)stopScan("扫描已停止：连接正在关闭");
    });
    m_session->startMonitoring();
}
void ChannelWorker::bindCanReceiveNotifier(bool pumpImmediately){
#ifdef Q_OS_WIN
    if(m_can && m_can->receiveEventHandle()){
        auto *notifier=new QWinEventNotifier(static_cast<HANDLE>(m_can->receiveEventHandle()),this);
        notifier->setEnabled(true);
        if(notifier->isEnabled()){
            m_canNotifier=notifier;const auto generation=m_session->generation();
            connect(notifier,&QWinEventNotifier::activated,this,[this,generation]{
                if(m_session&&m_session->state()==ConnectionState::Connected&&m_session->generation()==generation)receive();
            });
            if(pumpImmediately&&m_receivePump&&!m_receivePump->isActive())m_receivePump->start(0);
        }else delete notifier;
    }
    if(!m_reconnectingCan&&m_can&&!m_canNotifier&&m_session->configuration().hardwareKey.startsWith("can:"))emit logMessage("PCAN receive event unavailable; using polling.");
#endif
}
void ChannelWorker::stopReceiveNotifier(){
    if(m_receivePump)m_receivePump->stop();
    delete m_canNotifier;m_canNotifier=nullptr;
}
bool ChannelWorker::waitingForCanReset() const{
    return m_job&&m_job->waitingForCanReset();
}
bool ChannelWorker::handleCanState(CanBusState state,const QString &detail,bool resetWarning){
    if(state==CanBusState::Unsupported)return false;
    // A warning alone does not invalidate an explicitly observed Bus-Off on
    // this connection. Ready or closing the binding clears it.
    if(state==CanBusState::Warning && m_reportedCanState==CanBusState::BusOff)state=CanBusState::BusOff;
    const bool changed=!m_canHealthInitialized||m_reportedCanState!=state;
    m_reportedCanState=state;
    m_canHealthInitialized=true;
    if(state==CanBusState::Ready){
        const bool hadFault=m_canBlocked;m_canBlocked=false;
        if(changed)emit healthChanged(Health::Ready,hadFault
            ?QStringLiteral("CAN controller ready; peer communication has not been verified")
            :QStringLiteral("CAN ready"),m_reconnectingCan);
        return false;
    }
    const QString reason=state==CanBusState::BusOff?QStringLiteral("CAN controller is Bus-Off"):
        detail.isEmpty()?QStringLiteral("CAN bus or adapter error; transmission stopped"):detail;
    if(state==CanBusState::Fatal)m_canStartAfterReconnect=false;
    // The reset guard starts only after a confirmed 51 01. No diagnostic
    // request is in flight, and the job will poll readiness before sending.
    const bool deferWarning=resetWarning&&state==CanBusState::Warning&&waitingForCanReset();
    if(!m_canStartAfterReconnect&&!deferWarning){
        const bool firstWarning=!m_canBlocked;
        m_canBlocked=true;
        if(firstWarning){
            if(!m_canEchoes.isEmpty()||(m_uds&&m_uds->hasActiveRequest()&&m_udsWriteAttempted)){m_canUnresolved=true;m_recoveryCloseSucceeded=false;}
            if(m_canTransport)m_canTransport->linkFailed(reason);
            if(m_running)failPreview(reason);
            if(m_signal)m_signal->linkFailed(reason);
        }
    }
    if(changed){
        emit healthChanged(state==CanBusState::BusOff?Health::BusOff:state==CanBusState::Fatal?Health::Error:Health::BusWarning,reason,m_reconnectingCan);
        if(!m_reconnectingCan)emit logMessage(reason);
    }
    return true;
}
void ChannelWorker::withCanStartPermission(bool manualStart,std::function<void()> start,
                                          std::function<void(const QString&)> reject){
    m_canStartAfterReconnect=false;
    if(!m_can){start();return;}
    if(!m_canEchoes.isEmpty()){
        reject("An earlier CAN request is unresolved; no frame submitted");return;
    }
    const auto state=m_can->busState();
    if(state==CanBusState::Ready||(state==CanBusState::Unsupported&&!m_canBlocked)){
        handleCanState(state,{});
        start();
        return;
    }
    if(!manualStart){
        handleCanState(state,m_can->lastErrorText());
        if(state==CanBusState::Fatal)m_session->poll();
        reject("CAN controller or adapter is not ready; no frame submitted");
        return;
    }

    bool connected;
    {
        QScopedValueRollback<bool> quiet(m_reconnectingCan,true);
        // Use the same channel ownership, device close/open and notifier setup
        // as the Connection button. Keep this command on its existing binding.
        connected=m_session->disconnectChannel() && m_session->connectChannel(false);
    }
    if(!connected){
        emit stateChanged(m_session->state(),m_session->error(),true);
        reject("CAN controller or adapter is not ready; no frame submitted");
        return;
    }
    // A queued diagnostic can be preceded by a receive notification. Let its
    // first write reach the driver, even if that notification reports Bus-Off.
    m_canBlocked=false;
    m_canStartAfterReconnect=true;
    start();
}
bool ChannelWorker::apply(const ChannelSettings &settings) {
    SoftwareChannelConfiguration c;QString error;
    if(!settings.toConfiguration(c,error)){emit logMessage(error);return false;}
    if(m_session && m_session->state()==ConnectionState::Connected){emit logMessage("请先断开后修改硬件及协议配置。");return false;}
    const bool recreate=!m_session || m_settings.simulation!=settings.simulation;
    if(recreate&&m_canUnresolved){emit logMessage("Earlier request may have executed; reconnect the original channel before changing its mode.");return false;}
    m_settings=settings;
    if(recreate){
        createSession();
        // Publish the new backend's ports before commandFinished unlocks selection.
        // startMonitoring schedules its first poll, so its old list must not win here.
        if(m_session)m_session->poll();
    }
    else {
        if(!m_session->configure(c)){emit logMessage(m_session->error());return false;}
        m_session->poll();
    }
    return bool(m_session);
}
void ChannelWorker::updateSettings(ChannelSettings s){apply(s);emit commandFinished();}
void ChannelWorker::connectChannel(ChannelSettings s) {
    if(m_traceEnabled&&(m_traceFailed||s.bus!=Bus::Can||s.simulation)){emit logMessage("Trace mode requires a healthy log and physical CAN channel.");emit commandFinished();return;}
    if(apply(s) && m_session && m_session->connectChannel() && m_canUnresolved && m_recoveryCloseSucceeded){
        m_canEchoes.clear();m_canUnresolved=false;m_recoveryCloseSucceeded=false;m_udsWriteAttempted=false;
        emit logMessage("Previous local transaction was discarded after manual reconnect; the ECU may already have executed its request.");
    }
    emit commandFinished();
}
void ChannelWorker::disconnectChannel(){
    const bool connected=m_session&&m_session->state()==ConnectionState::Connected;
    const bool closed=m_session&&m_session->disconnectChannel();
    if(connected&&m_canUnresolved){
        m_recoveryCloseSucceeded=closed;
        emit logMessage(closed?"Previous request may already have executed; reconnect manually to discard its local association.":"Previous request may already have executed; adapter close failed and its local association remains unresolved.");
    }
    if(closed&&connected&&m_signal)m_signal->hardwareClosed();
    emit commandFinished();
}
void ChannelWorker::refresh(){if(m_session)m_session->poll();emit commandFinished();}
void ChannelWorker::startPreview(ChannelSettings s) {
    SoftwareChannelConfiguration config;QString error;
    if(s.bus==Bus::Can&&(m_canUnresolved||!m_canEchoes.isEmpty()||(m_signal&&m_signal->hasUnconfirmedCanFrame()))){
        emit logMessage("An earlier CAN transaction is unresolved; inspect the ECU before starting another download");emit commandFinished();return;
    }
    if(m_traceEnabled&&(m_traceFailed||s.bus!=Bus::Can||s.simulation)){emit logMessage("Trace mode unavailable: evidence incomplete or not physical CAN.");emit commandFinished();return;}
    if(!s.toConfiguration(config,error)){emit logMessage(error);emit commandFinished();return;}
    if(!m_operations.permits(OperationCoordinator::Task::Download) || m_running || m_scanning || m_manualBusy || (m_manualMode && m_uds && m_uds->busy()) || s.bus!=m_settings.bus || s.simulation!=m_settings.simulation || !m_session ||
       m_session->state()!=ConnectionState::Connected || !downloadInputsReady(s)) {
        emit logMessage("无法开始下载：请检查连接和镜像。");emit commandFinished();return;
    }
    if(!diagnosticMaster(error)){emit logMessage(error);emit commandFinished();return;}
    withCanStartPermission(true,[this,s]{
    m_operations.acquire(OperationCoordinator::Task::Download);
    m_settings=s;m_progress=0;m_round=0;m_totalRounds=s.repeatDownloadEnabled?s.repeatDownloadCount:1;m_running=true;
    m_confirmedImages.clear();
    if(s.bus==Bus::Can&&!s.simulation)m_receive->setInterval(m_canNotifier?20:1);
    emit logMessage(s.simulation?QString("开始模拟下载，共 %1 次；不访问物理总线。").arg(m_totalRounds):QString("开始真实 %1 下载，共 %2 次。").arg(s.bus==Bus::Can?"CAN":"LIN").arg(m_totalRounds));
    beginPreviewRound();emit commandFinished();
    },[this](const QString &error){emit logMessage(error);emit commandFinished();});
}
void ChannelWorker::beginPreviewRound() {
    if(!m_running)return;
    if(!m_session || m_session->state()!=ConnectionState::Connected){failPreview("连接已关闭");return;}
    if(!downloadInputsReady(m_settings)){
        failPreview("镜像文件不存在或不可读取");return;
    }
    m_waiting=false;m_progress=0;++m_round;
    emit logMessage(QString("开始第 %1/%2 次下载").arg(m_round).arg(m_totalRounds));
    emit taskChanged(TaskState::Running,0,QString("第 %1/%2 次 · 检查镜像").arg(m_round).arg(m_totalRounds));
    beginDownload();
}
void ChannelWorker::restoreCanErrorReception(){
    if(!m_canDownloadReception)return;
    if(m_can && !m_can->setDownloadErrorReception(false)){
        emit logMessage("恢复 CAN 错误帧接收设置失败 · "+m_can->lastErrorText());
        return;
    }
    m_canDownloadReception=false;
}
void ChannelWorker::failPreview(const QString &reason,const QString &statusDetail) {
    m_pendingImages.clear();
    restoreCanErrorReception();
    m_afterWake={};
    m_operations.release(OperationCoordinator::Task::Download);
    if(m_job)m_job->cancel();
    m_repeat->stop();m_running=m_waiting=false;m_receive->setInterval(20);
    emit taskChanged(TaskState::Failed,m_progress,"下载停止 · "+(statusDetail.isEmpty()?reason:statusDetail));
    emit logMessage((m_totalRounds>1?QString("\u91cd\u590d\u4e0b\u8f7d\u5df2\u505c\u6b62\uff1a"):QString("\u4e0b\u8f7d\u5df2\u505c\u6b62\uff1a"))+reason);
}
void ChannelWorker::completeRound(const QString &result) {
    restoreCanErrorReception();
    if(!m_running)return;
    m_progress=100;
    emit logMessage(QString("第 %1/%2 次下载完成").arg(m_round).arg(m_totalRounds));
    if(m_round<m_totalRounds){
        m_waiting=true;
        emit taskChanged(TaskState::Running,100,QString("第 %1/%2 次完成 · 等待 %3 s").arg(m_round).arg(m_totalRounds).arg(m_settings.repeatDownloadIntervalMs/1000.0,0,'f',1));
        m_repeat->start(m_settings.repeatDownloadIntervalMs);
    }else{
        m_running=false;m_receive->setInterval(20);
        m_operations.release(OperationCoordinator::Task::Download);
        emit taskChanged(TaskState::Completed,100,QString("%1 · 共 %2 次").arg(result).arg(m_totalRounds));
        emit logMessage(result);
    }
}
void ChannelWorker::clearProtocol(){
    m_pendingImages.clear();
    m_firstLinWrite.clear();m_firstLinStep.clear();
    restoreCanErrorReception();
    m_afterWake={};
    m_operations.release(OperationCoordinator::Task::Diagnostic);
    if(m_job)m_job->cancel();
    m_job.reset();m_uds.reset();m_transport.reset();m_ecu.reset();m_canTransport.reset();m_canEcu.reset();m_manualMode=false;
    emit diagnosticActivity(false);
}
void ChannelWorker::beginDownload(){
    clearProtocol();
    if(m_lin && !m_settings.simulation){
        QString detail;
        const auto health=m_lin->hardwareHealth(&detail);
        if(health!=Health::Ready && health!=Health::Sleeping){failPreview(detail);return;}
    }
    boot::FirmwareImage application,driver,bootBundle,calibration;QString error;
    boot::FlashProfile profile;
    if(!boot::FlashProfile::fromJson(m_settings.downloadProfile,profile,error)){failPreview(error);return;}
    const auto rejectPreflight=[this](const QString &detail){
        failPreview(detail,QStringLiteral("下载前核对失败"));
        emit downloadPreflightFailed(detail);
    };
    DownloadProduct product;
    if(!DownloadProduct::load(product,error)){rejectPreflight(error);return;}

    QJsonArray files;
    if(m_settings.downloadFiles.isEmpty()){
        files.append(QJsonObject{{"role","driver"},{"path",m_settings.flashPath}});
        files.append(QJsonObject{{"role","app"},{"path",m_settings.applicationPath}});
    }else if(!effectiveDownloadFiles(m_settings.downloadFiles,files,&error)){
        rejectPreflight(error);
        return;
    }
    // effectiveDownloadFiles orders FlashDriver before the other members.
    DownloadIdentity identity;
    DownloadIssues issues;
    QSet<quint32> singlePackages;
    bool cannotSend=false;
    for(const auto &value:files){
        const auto row=value.toObject();
        const auto role=row.value("role").toString();
        const auto path=row.value("path").toString();
        const quint32 kind=role=="driver"?ROM_MARKER_DRIVER:role=="boot"?ROM_MARKER_BOOT:
            role=="calib"?ROM_MARKER_CAL:ROM_MARKER_APP;
        auto &image=kind==ROM_MARKER_DRIVER?driver:kind==ROM_MARKER_BOOT?bootBundle:
            kind==ROM_MARKER_CAL?calibration:application;
        const auto baseText=kind==ROM_MARKER_DRIVER?m_settings.flashAddress:kind==ROM_MARKER_BOOT?m_settings.bootAddress:
            kind==ROM_MARKER_CAL?m_settings.calibAddress:m_settings.applicationAddress;
        const auto bText=kind==ROM_MARKER_BOOT?m_settings.bootBAddress:
            kind==ROM_MARKER_APP?m_settings.applicationBAddress:QString();
        const auto lengthText=kind==ROM_MARKER_BOOT?m_settings.bootEraseLength:kind==ROM_MARKER_CAL?m_settings.calibLength:
            kind==ROM_MARKER_APP?m_settings.applicationLength:QString();
        const auto base=baseText.toUInt(nullptr,16);
        boot::PackageIssue issue=boot::PackageIssue::None;
        if(!boot::FirmwareImage::load(path,base,image,error,&issue)){
            if(issue==boot::PackageIssue::Io)issues.addReadError(path,error);
            else issues.add(issue,path,issue==boot::PackageIssue::TypeUnknown?0:kind);
            cannotSend=true;
            continue;
        }
        const bool appOrBoot=kind==ROM_MARKER_APP||kind==ROM_MARKER_BOOT;
        const bool recognized=product.check(image,path,kind,identity,issues,issue);
        if(identity.incompatible){
            cannotSend=true;
            continue;
        }
        bool single=!recognized;
        if(single&&!appOrBoot&&!DownloadIssues::isInformationIssue(issue)){
            cannotSend=true;
            continue;
        }
        QVector<boot::Segment> primary,alternate;
        const auto plan=[&](bool singleMember){
            return boot::FirmwareImage::planSlots(image,base,bText.toUInt(nullptr,16),!bText.isEmpty(),
                lengthText.toUInt(nullptr,16),primary,alternate,error,&issue,singleMember);
        };
        bool planned=plan(single);
        if(!planned&&!single&&appOrBoot&&!identity.bmsProduct){
            issues.add(issue,path,kind);
            single=true;
            planned=plan(true);
        }
        if(!planned){
            issues.add(issue,path,kind);
            cannotSend=true;
        }else{
            if(single)singlePackages.insert(kind);
            if(kind==ROM_MARKER_DRIVER)driver.segments=std::move(primary);
        }
    }
    if(identity.bmsProduct && m_settings.bus!=Bus::Can){
        rejectPreflight(QStringLiteral("GD32MBMS requires a CAN download channel"));
        return;
    }
    if(identity.bmsProduct && !singlePackages.isEmpty())cannotSend=true;
    const auto detail=issues.text();
    if(cannotSend){
        rejectPreflight(detail);
        return;
    }
    const auto imageKey=driver.sha256+bootBundle.sha256+calibration.sha256+application.sha256;
    if(!m_confirmedImages.isEmpty()&&m_confirmedImages!=imageKey){
        rejectPreflight(QStringLiteral("下载文件已变更，请重新开始下载。"));
        return;
    }
    if((profile.isT008()||profile.isS32kV2()||boot::t008::looksLikeImage(application)||boot::t008::looksLikeDriver(driver))&&
       ((profile.enabled("driver36")&&!profile.enabled("driver34"))||(profile.enabled("app36")&&!profile.enabled("app34")))){failPreview("TransferData requires RequestDownload");return;}
    // The front-panel transport, bitrate, repeat and reconnect settings are
    // authoritative. Image/range and actual transport checks remain below.
    if(!m_settings.simulation&&!profile.keyLibrary.trimmed().isEmpty()){
        const QDir runtime(QCoreApplication::applicationDirPath());
        const QFileInfo dll(QDir::isRelativePath(profile.keyLibrary)?runtime.absoluteFilePath(profile.keyLibrary):profile.keyLibrary);
        const QFileInfo bridge(runtime.absoluteFilePath("seedkey/SeedkeyBridge32.exe"));
        if(!dll.isFile()||dll.size()==0||!bridge.isFile()||bridge.size()==0){failPreview("Configured 27 DLL or SeedkeyBridge32.exe is missing or empty");return;}
    }
    profile.applicationEraseBase=m_settings.applicationAddress.toUInt(nullptr,16);
    profile.applicationEraseLength=m_settings.applicationLength.toUInt(nullptr,16);
    profile.bootEraseBase=m_settings.bootAddress.toUInt(nullptr,16);
    profile.bootEraseLength=m_settings.bootEraseLength.toUInt(nullptr,16);
    profile.bootBBase=m_settings.bootBAddress.toUInt(nullptr,16);profile.bootHasB=!m_settings.bootBAddress.isEmpty();
    profile.applicationBBase=m_settings.applicationBAddress.toUInt(nullptr,16);profile.applicationHasB=!m_settings.applicationBAddress.isEmpty();
    profile.calibBase=m_settings.calibAddress.toUInt(nullptr,16);profile.calibLength=m_settings.calibLength.toUInt(nullptr,16);
    profile.fingerprintData=QByteArray::fromHex(m_settings.fingerprintHex.toLatin1());
    profile.name=m_settings.profileId;profile.session=quint8(m_settings.programmingSession);
    if(profile.flow=="legacy")profile.securityLevel=quint8(m_settings.securityLevel);
    auto key=boot::makeDownloadKeyProvider(profile,m_settings.simulation);
    if(!m_settings.simulation)emit logMessage(profile.keyLibrary.trimmed().isEmpty()
        ?"未配置 27 DLL：收到的 seed 原样作为 key 发送":"安全访问使用已配置的 27 DLL");
    if(!createProtocol(profile,error,false)){failPreview(error);return;}
    if(m_settings.simulation&&(identity.bmsProduct||profile.isT008()||profile.isS32kV2()||!bootBundle.segments.isEmpty()||boot::t008::looksLikeImage(application)||boot::t008::looksLikeDriver(driver))){
        if(m_canEcu){m_canEcu->uds.maxBlockLength=1026;m_canEcu->uds.t008VerifySkipped=true;m_canEcu->uds.t008BootSelection=!bootBundle.segments.isEmpty();}
        if(m_ecu){m_ecu->maxBlockLength=1026;m_ecu->t008VerifySkipped=true;m_ecu->t008BootSelection=!bootBundle.segments.isEmpty();}
    }
    emit logMessage(QString("镜像快照 %1 B · SHA256 %2 · 配置 %3").arg(application.size).arg(QString::fromLatin1(application.sha256.toHex())).arg(profile.name));
    m_job.reset(new boot::FlashJob(*m_uds,profile,std::move(key)));
    if(m_can&&!m_settings.simulation&&m_session->configuration().hardwareKey.startsWith("can:")){
        m_job->setCanResetReadiness([this]{
            const auto state=m_can->busState();
            const auto status=m_can->lastErrorCode();
            const bool ready=state==CanBusState::Ready||state==CanBusState::Unsupported;
            handleCanState(state,ready?QString():m_can->lastErrorText(),pcanBusHeavy(status));
            return ready&&!m_canBlocked;
        },m_settings.p2Ms);
    }
    connect(m_job.get(),&boot::FlashJob::transferPlanned,this,&ChannelWorker::logMessage);
    connect(m_job.get(),&boot::FlashJob::notice,this,&ChannelWorker::logMessage);
    connect(m_job.get(),&boot::FlashJob::stepEvent,this,&ChannelWorker::logMessage);
    connect(m_job.get(),&boot::FlashJob::progress,this,[this](int value,const QString &step){
        if(!m_running)return;m_progress=value;emit taskChanged(TaskState::Running,value,QString("第 %1/%2 次 · %3").arg(m_round).arg(m_totalRounds).arg(step));
    });
    connect(m_job.get(),&boot::FlashJob::finished,this,[this](bool ok,const QString &why){if(ok)completeRound(why);else failPreview(why);});
    if(!m_job->prepare(application,driver,bootBundle,calibration,singlePackages,error)){
        rejectPreflight(error);
        return;
    }
    if(!detail.isEmpty()&&m_confirmedImages.isEmpty()){
        QStringList choice;
        if(singlePackages.contains(ROM_MARKER_APP))choice.append(QStringLiteral("App以单包解析"));
        if(singlePackages.contains(ROM_MARKER_BOOT))choice.append(QStringLiteral("Boot以单包解析"));
        choice.append(issues.hasInformationIssue()?QStringLiteral("信息不匹配，依然下载？"):
                      QStringLiteral("依然下载？"));
        m_pendingImages=imageKey;
        emit downloadPreflightConfirmation(++m_preflightToken,detail+QStringLiteral("\n\n")+choice.join(QStringLiteral("；")));
        return;
    }
    beginPreparedDownload();
}

void ChannelWorker::confirmDownloadPreflight(quint64 token,bool accepted){
    if(!m_running||m_pendingImages.isEmpty()||token!=m_preflightToken)return;
    if(!accepted){cancelTask();return;}
    m_confirmedImages=std::move(m_pendingImages);
    m_pendingImages.clear();
    emit logMessage(QStringLiteral("已确认本次下载文件预检提示。"));
    beginPreparedDownload();
}

void ChannelWorker::beginPreparedDownload(){
    // Keep the first business request out of the wake-up interval. The job
    // identity also invalidates this continuation after cancel/restart/close.
    const QPointer<boot::FlashJob> job(m_job.get());
    auto start=[this,job]{
        if(!m_running||!job||job.data()!=m_job.get()||!m_session||m_session->state()!=ConnectionState::Connected)return;
        if(m_can && !m_settings.simulation){
            if(!m_can->setDownloadErrorReception(true)){
                failPreview("开启 CAN 错误帧接收失败 · "+m_can->lastErrorText());return;
            }
            m_canDownloadReception=true;
        }
        QString why;if(!job->startPrepared(why))failPreview(why);
    };
    if(m_settings.bus==Bus::Lin&&!m_settings.simulation){
        const auto wake=m_lin->wakeUp(&m_wakeEarliestHeaderUs);
        if(wake==LinWakeResult::Unsupported){failPreview("该 LIN 适配器不支持可确认的下载唤醒");return;}
        if(wake==LinWakeResult::Failed){failPreview("LIN 唤醒失败："+m_lin->lastErrorText());return;}
        m_wakeRequest=wake;
        m_afterWake=std::move(start);
        emit logMessage("已提交 LIN 唤醒，等待适配器回读。");
        // Missing confirmation is a preparation failure, independent of UDS P2 and LIN N_As.
        QTimer::singleShot(1000,Qt::PreciseTimer,this,[this,job]{
            if(job && job.data()==m_job.get() && m_afterWake)failPreview("LIN 唤醒回读超时");
        });
        return;
    }
    start();
}
bool ChannelWorker::createProtocol(const boot::FlashProfile &profile,QString &error,bool manual){
    if(!diagnosticMaster(error))return false;
    if(!m_settings.simulation && m_lin && !clearLinQueue() && !manual){
        error="LIN 接收队列清理失败："+m_lin->lastErrorText();return false;
    }
    if(m_settings.bus==Bus::Lin){
        const auto nad=quint8(m_settings.nad.toUInt(nullptr,16));
        if(m_settings.simulation)m_ecu.reset(new boot::SimulatedLinEcu(nad,profile));
        const int slotMs=m_settings.linSlotMs>0?m_settings.linSlotMs:(m_settings.simulation?1:qMax(20,(150000+m_settings.bitrate-1)/m_settings.bitrate));
        const int downloadSlotMs = (!manual && !m_settings.simulation)
            ? boot::LinTransport::physicalDownloadSlotMs(m_settings.bitrate)
            : 0;
        m_transport.reset(new boot::LinTransport(nad,slotMs,m_settings.linCrMs,[this,downloadSlotMs](quint8 id,const QByteArray &data,QString &error){
            if(m_ecu){
                if(!m_ecu->write(id,data,error))return false;
                if(id==0x3d){const auto frame=m_ecu->takeResponseFrame();if(!frame.isEmpty())m_transport->receiveFrame(id,frame);}
                return true;
            }
            if(!m_lin){error="LIN hardware unavailable";return false;}
            TLINMsg message={};message.FrameId=id;message.Length=8;message.ChecksumType=cstClassic;
            message.Direction=id==0x3c?dirPublisher:dirSubscriber;
            for(int i=0;i<8;++i)message.Data[i]=i<data.size()?BYTE(data[i]):BYTE(0xff);
            if(!m_lin->sendRaw(message)){error=m_lin->lastErrorText();return false;}
            if(m_job && m_job->running() && id==0x3c && data.size()==8 && (quint8(data[1])>>4)<=1){
                m_firstLinWrite=data;
                m_firstLinStep=m_uds->activeDownloadStep();
            }
            // Read TX confirmation and RX results before the next shared bus slot when possible.
            if(downloadSlotMs > 0 && !m_receivePump->isActive()){
                const int bitrate=m_settings.bitrate;
                m_receivePump->start((boot::LinTransport::diagnosticFrameBits*1000+bitrate-1)/bitrate);
            }
            return true;
        }));
        if(downloadSlotMs > 0) m_transport->setDownloadSlot(downloadSlotMs);
        m_transport->requireTransmitConfirmation(!m_settings.simulation,m_settings.linAsMs);
        connect(m_transport.get(),&boot::DiagnosticTransport::cancelled,this,[this]{noteLinCancel("transportCancelled");if(m_ecu)m_ecu->clearWire();});
        connect(m_transport.get(),&boot::LinTransport::trace,this,[this](bool tx,quint8 id,const QByteArray &bytes){
            // A 0x3D header opens one receive event. Its eventual response or
            // no-response timeout is the only row shown for that event.
            if(tx&&bytes.isEmpty())return;
            if(!m_settings.simulation){
                // Record every requested bus transmission immediately. The later
                // PLIN 0x3C queue event is a separate RxD readback.
                if(!tx)return;
                FrameRecord f;stampFrame(f);f.channel=m_settings.softwareId;
                f.direction="TX";f.identifier=QString("0x%1").arg(id,2,16,QChar('0')).toUpper();
                f.data=QString::fromLatin1(bytes.toHex(' ')).toUpper();f.length=bytes.size();
                f.bus=signal::Bus::Lin;f.request=true;f.classicChecksum=true;
                f.status="发送";publishFrames({f});return;
            }
            FrameRecord f;stampFrame(f);f.channel=m_settings.softwareId;
            f.direction="SIM "+QString(tx?(bytes.isEmpty()?"HEADER":"TX"):"RX");
            f.identifier=QString("0x%1").arg(id,2,16,QChar('0')).toUpper();f.data=QString::fromLatin1(bytes.toHex(' ')).toUpper();f.length=bytes.size();
            f.bus=signal::Bus::Lin;f.simulated=true;f.classicChecksum=true;
            f.status="LIN UDS · Classic checksum";publishFrames({f});
        });
    }else{
        boot::CanOptions options;options.txId=(manual||m_settings.downloadTxId.isEmpty()?m_settings.requestId:m_settings.downloadTxId).toUInt(nullptr,16);
        options.rxId=(manual||m_settings.downloadRxId.isEmpty()?m_settings.responseId:m_settings.downloadRxId).toUInt(nullptr,16);
        if(!m_settings.functionalId.trimmed().isEmpty()){
            bool ok=false;quint32 fid=m_settings.functionalId.trimmed().toUInt(&ok,16);
            if(ok)options.functionalTxId=fid;
        }
        options.extended=m_settings.extendedId;
        if(!boot::CanOptions::fromJson(m_settings.canNetwork,options,error))return false;
        options.bitrate=m_settings.bitrate;
        // Download CFs may use a bounded window only after peer CTS with STmin=0.
        options.boundedFastSend=!manual;
        m_traceDiagnosticIds={options.txId,options.rxId,options.functionalTxId};
        if(!m_settings.simulation){
            if(!m_can||!m_can->enableEcho()){
                error="当前 CAN 驱动未能开启发送回显，无法确认诊断请求已上总线";return false;
            }
            if(!manual)emit logMessage("真实 CAN 下载：硬件回显与 ISO-TP 传输层已激活");
        }else m_canEcu.reset(new boot::SimulatedCanEcu(options,profile));
        m_canTransport.reset(new boot::CanTransport(options,[this,manual](const boot::CanFrame &frame,quint64 token,QString &error){
            if(m_traceEnabled&&m_traceFailed){error="Trace failed: evidence incomplete";return false;}
            m_canStartAfterReconnect=false;
            if(m_canBlocked){error="CAN bus fault: diagnostic request was not queued";return false;}
            if(m_canEcu)return m_canEcu->writeFromHost(frame,token,error);
            const bool downloadCf=!manual&&!frame.data.isEmpty()&&(quint8(frame.data[0])>>4)==2;
            const auto generation=m_session?m_session->generation():0;
            bool sameOwner=true;for(const auto &pending:m_canEchoes)if(pending.owner!=m_canTransport.get()||pending.generation!=generation)sameOwner=false;
            if(!m_can||(!m_canEchoes.isEmpty()&&(!downloadCf||!sameOwner||m_canEchoes.size()>=4))){error="CAN transmit confirmation window unavailable";return false;}
            TPCANMsg message={};message.ID=frame.id;message.MSGTYPE=frame.extended?PCAN_MESSAGE_EXTENDED:PCAN_MESSAGE_STANDARD;
            message.LEN=BYTE(frame.data.size());for(int i=0;i<frame.data.size();++i)message.DATA[i]=BYTE(frame.data[i]);
            const qint64 sendStart=m_traceEnabled?captureTimeUs():-1;
            const bool earlierWrite=m_udsWriteAttempted;
            m_udsWriteAttempted=true;
            const bool sent=m_traceEnabled?m_safeTrace.sendIfHealthy([&]{return m_can->sendRaw(message);}):m_can->sendRaw(message);
            const qint64 sendCallUs=m_traceEnabled?captureTimeUs()-sendStart:-1;
            if(!sent){
                error=m_traceFailed?"Trace failed: evidence incomplete":m_can->lastErrorText();
                const auto writeStatus=m_can->lastErrorCode();
                const auto state=m_can->classifyStatus(writeStatus);
                // A first Write rejected with Bus-Off did not queue a frame.
                // Preserve the unresolved guard if any earlier frame was submitted.
                if(state==CanBusState::BusOff&&!earlierWrite&&m_canEchoes.isEmpty())m_udsWriteAttempted=false;
                else{m_canUnresolved=true;m_recoveryCloseSucceeded=false;}
                if(m_traceEnabled){TraceTiming timing;timing.hardwareOperation=QString("CAN_WRITE_STATUS_0x%1").arg(writeStatus,0,16);timing.hardwareDurationUs=sendCallUs;if(!traceRecord("PROFILE",0,0,{},false,timing)){error="Trace failed: evidence incomplete";return false;}}
                const auto generation=m_session?m_session->generation():0;
                if(state!=CanBusState::Ready&&state!=CanBusState::Unsupported)QTimer::singleShot(0,this,[this,state,generation,error]{
                    if(m_session&&m_session->state()==ConnectionState::Connected&&m_session->generation()==generation)handleCanState(state,error);
                });
                return false;
            }
            m_canEchoes.enqueue({m_canTransport.get(),token,frame,sendCallUs,generation});
            if(!m_receivePump->isActive())m_receivePump->start(0);
            return true;
        }));
        connect(m_canTransport.get(),&boot::DiagnosticTransport::failed,this,[this](const QString &){
            if(!m_canEchoes.isEmpty()||(m_uds&&m_uds->hasActiveRequest()&&m_udsWriteAttempted)){m_canUnresolved=true;m_recoveryCloseSucceeded=false;}
        });
        connect(m_canTransport.get(),&boot::CanTransport::deadlineObserved,this,&ChannelWorker::traceDeadline);
        if(m_canEcu){m_canEcu->attach(*m_canTransport);
            connect(m_canEcu.get(),&boot::SimulatedCanEcu::failed,m_canTransport.get(),&boot::CanTransport::linkFailed);
        }
        connect(m_canTransport.get(),&boot::CanTransport::trace,this,[this](bool tx,const boot::CanFrame &frame){
            if(!m_settings.simulation&&!tx)return;
            TraceTiming traceTiming;traceTiming.frameFormat=frame.extended?"EXT":"STD";
            if(tx&&!traceRecord("TX request",frame.id,frame.data.size(),frame.data,true,traceTiming))return;
            FrameRecord f;stampFrame(f);f.channel=m_settings.softwareId;
            f.direction=(m_settings.simulation?QString("SIM "):QString())+(tx?"TX":"RX");f.identifier=QString("0x%1").arg(frame.id,frame.extended?8:3,16,QChar('0')).toUpper();
            f.data=QString::fromLatin1(frame.data.toHex(' ')).toUpper();f.length=frame.data.size();
            f.extended=frame.extended;f.simulated=m_settings.simulation;f.request=tx&&!m_settings.simulation;
            f.status=frame.extended?"CAN ISO-TP · 29 bit":"CAN ISO-TP · 11 bit";publishFrames({f});
        });
    }
    boot::DiagnosticTransport *network=m_settings.bus==Bus::Lin?static_cast<boot::DiagnosticTransport*>(m_transport.get()):m_canTransport.get();
    boot::SessionOptions timing{m_settings.p2Ms,m_settings.p2StarMs,m_settings.maxPendingMs,m_settings.testerPresentEnabled?m_settings.testerPresentMs:0};
    timing.p3Ms=m_settings.p3Ms;timing.testerPresentRequest=QByteArray::fromHex(m_settings.testerPresentRequest.toLatin1());
    timing.p2MarginMs=m_settings.p2ServerMs>0?qMax(0,m_settings.p2Ms-m_settings.p2ServerMs):0;
    timing.p2StarMarginMs=m_settings.p2StarServerMs>0?qMax(0,m_settings.p2StarMs-m_settings.p2StarServerMs):0;
    m_uds.reset(new boot::UdsSession(*network,timing));
    connect(m_uds.get(),&boot::UdsSession::trace,this,[this](bool tx,const QByteArray &pdu){
        if(tx)m_udsWriteAttempted=false;
        else if(m_traceEnabled){
            const auto observation=SafeTraceRecorder::securitySeedObservation(pdu);
            if(!observation.isEmpty()){TraceTiming timing;timing.hardwareOperation=observation;traceRecord("PROFILE",0,0,{},false,timing);}
        }
    });
    connect(m_uds.get(),&boot::UdsSession::deadlineObserved,this,&ChannelWorker::traceDeadline);
    if(manual)connect(m_uds.get(),&boot::UdsSession::activityChanged,this,[this](bool active){
        if(active)m_operations.acquire(OperationCoordinator::Task::Diagnostic);else m_operations.release(OperationCoordinator::Task::Diagnostic);
        emit diagnosticActivity(active);
    });
    connect(m_uds.get(),&boot::UdsSession::notice,this,&ChannelWorker::logMessage);
    m_manualMode=manual;
    if(manual){
        auto handler=[this](const QByteArray &bytes){
            if(bytes==QByteArray::fromHex("3e80"))return QList<QByteArray>{};
            if(bytes==QByteArray::fromHex("3e00"))return QList<QByteArray>{QByteArray::fromHex("7e00")};
            if(bytes!=m_manualRequest.bytes)return QList<QByteArray>{QByteArray::fromHex("7f")+bytes.left(1)+char(0x11)};
            auto response=diag::Codec::simulationResponse(m_manualRequest.service,bytes,m_diagnosticDids);
            bool suppressed=false;for(const auto &f:m_manualRequest.service.request.fields)if(f.suppressible&&bytes.size()>1&&(quint8(bytes[1])&0x80))suppressed=true;
            return suppressed&&!response.isEmpty()&&quint8(response[0])!=0x7f?QList<QByteArray>{}:QList<QByteArray>{response};
        };
        if(m_ecu)m_ecu->diagnosticHandler=handler;
        if(m_canEcu)m_canEcu->uds.diagnosticHandler=handler;
        connect(m_uds.get(),&boot::UdsSession::trace,this,[this](bool tx,const QByteArray &pdu){
            emit logMessage(QString(tx?"UDS TX  ":"UDS RX  ")+QString::fromLatin1(pdu.toHex(' ')).toUpper());
        });
    }
    return true;
}
void ChannelWorker::resetDiagnostic(){
    if(!m_running&&!m_manualBusy){clearProtocol();m_diagnosticDids.clear();}
}
bool ChannelWorker::diagnosticMaster(QString &error){
    if(!m_settings.simulation&&m_lin&&m_lin->getDevMode()!=modMaster){
        if(!m_lin->signalConfigureMode(true)){error="恢复诊断 LIN 主模式失败："+m_lin->lastErrorText();return false;}
        emit logMessage("已恢复下载/UDS/扫描所需 LIN 主模式");
    }return true;
}
void ChannelWorker::startSignals(signal::TxPlan plan){
    if(m_signal)m_signal->setCanEchoTimeout(m_settings.canNetwork.value("nAsMs").toInt(1000));
    auto reject=[&](const QString&why){signal::RunStatus s;s.run=plan.run;s.state=signal::RunState::Faulted;s.detail=why;emit signalStatus(s);emit logMessage(why);};
    if(m_traceEnabled&&(m_traceFailed||plan.bus!=signal::Bus::Can||m_settings.simulation||plan.replay)){reject("Trace mode permits only physical CAN signal transmission with a healthy log; replay remains disabled.");return;}
    // Queued commands from a stopped run must never restart it, even if the
    // connection generation has not changed. Do not disturb a newer run's UI.
    if(!plan.run||plan.run<=m_lastSignalRun){emit logMessage("忽略已失效的信号启动命令");return;}
    m_lastSignalRun=plan.run;
    if(!m_session||m_session->state()!=ConnectionState::Connected||plan.connection!=m_session->generation()||
       (plan.bus==signal::Bus::Can)!=(m_settings.bus==Bus::Can)||m_running||m_scanning||m_manualBusy||
       !m_operations.permits(OperationCoordinator::Task::Signal)||(m_signal&&m_signal->running())){
        reject("信号任务被拒绝：通道未连接、代次已变化或任务冲突");return;
    }
    const bool manualTransmit=!plan.replay&&std::any_of(plan.items.cbegin(),plan.items.cend(),[](const auto &item){return item.enabled;});
    withCanStartPermission(manualTransmit,[this,plan]{beginSignalRun(plan);},reject);
}
void ChannelWorker::beginSignalRun(const signal::TxPlan &input){
    auto plan=input;
    m_canStartAfterReconnect=false;
    plan.connection=m_session->generation();
    clearProtocol(); // Also destroys idle TesterPresent timers; outstanding frames must be confirmed first.
    if(!m_operations.acquire(OperationCoordinator::Task::Signal)){signal::RunStatus status;status.run=plan.run;status.state=signal::RunState::Faulted;emit signalStatus(status);emit logMessage("通道正在执行其他任务");return;}
    if(plan.replay)plan.replayStampOffsetUs=m_traceOffsetUs;
    m_signal->guardedCanSend={};
    if(m_traceEnabled)m_signal->guardedCanSend=[this](const signal::TxItem &item,QString &error){
        if(m_traceFailed||!m_can){error="Trace failed: evidence incomplete";return false;}
        TPCANMsg message={};message.ID=item.id;message.MSGTYPE=item.extended?PCAN_MESSAGE_EXTENDED:PCAN_MESSAGE_STANDARD;message.LEN=BYTE(item.payload.size());
        std::memcpy(message.DATA,item.payload.constData(),size_t(item.payload.size()));
        const bool sent=m_safeTrace.sendSignal(item.id,item.payload,item.extended,QDateTime::currentMSecsSinceEpoch(),captureTimeUs(),[this,&message]{return m_can->sendRaw(message);});
        if(!sent){if(!m_safeTrace.healthy()){traceFailure();error="Trace failed: evidence incomplete";}else error=m_can->lastErrorText();return false;}
        return true;
    };
    m_signal->start(plan,m_settings.bitrate,m_settings.simulation,m_can.get(),m_lin.get());
}
void ChannelWorker::stopSignals(quint64 run){if(m_signal)m_signal->stop(run);}
void ChannelWorker::updateSignalPayload(signal::PayloadUpdate update){if(m_session&&update.connection==m_session->generation()&&m_signal)m_signal->update(update);}
void ChannelWorker::switchSignalSchedule(quint64 run,QString name){if(m_signal)m_signal->switchSchedule(run,name);}
void ChannelWorker::publishFrames(FrameBatch batch){
    for(auto&r:batch)normalizeFramePresentation(r);
    for(auto &r:batch){if(!r.replay)r.captureUs+=m_traceOffsetUs;r.captureUs=qMax(m_lastCaptureUs,r.captureUs);m_lastCaptureUs=r.captureUs;if(r.replay)m_traceOffsetUs=qMax(m_traceOffsetUs,r.captureUs-captureTimeUs());if(!r.typed){r.id=r.identifier.toUInt(nullptr,16);r.payload=QByteArray::fromHex(r.data.toLatin1());r.typed=true;}}
    emit observedFrames(batch);
    for(int i=batch.size()-1;i>=0;--i)if(batch[i].monitorHidden)batch.removeAt(i);
    if(!batch.isEmpty())emit framesReceived(batch);
}
void ChannelWorker::projectSignalEvents(const signal::BusFrameEvents &events){
    FrameBatch batch;for(const auto&e:events){FrameRecord f;stampFrame(f);f.channel=m_settings.softwareId;
        f.bus=e.bus;f.id=e.id;f.extended=e.extended;f.payload=e.bytes;f.typed=true;f.hardwareUs=e.hardwareUs;f.classicChecksum=e.classicChecksum;
        f.replay=e.replay;f.fd=e.fd;f.brs=e.brs;f.esi=e.esi;f.rtr=e.rtr;
        f.echo=e.source==signal::EventSource::HardwareEcho;f.request=e.source==signal::EventSource::RequestAccepted;
        f.simulated=m_settings.simulation||e.source==signal::EventSource::Simulated;f.noResponse=e.source==signal::EventSource::NoResponse;
        if(e.arrivalUs>0)f.captureUs=e.arrivalUs;
        const bool simulation=m_settings.simulation;f.direction=(simulation?"SIM ":"")+QString(e.source==signal::EventSource::NoResponse?"HEADER":e.source==signal::EventSource::HardwareEcho?"TX ECHO":e.source==signal::EventSource::Received?"RX":"TX");
        f.identifier=QString("0x%1").arg(e.id,e.bus==signal::Bus::Lin?2:(e.extended?8:3),16,QChar('0')).toUpper();
        f.data=QString::fromLatin1(e.bytes.toHex(' ')).toUpper();f.length=e.length<0?e.bytes.size():e.length;f.status=e.detail;f.error=!e.valid&&e.source!=signal::EventSource::NoResponse;f.warning=e.source==signal::EventSource::NoResponse;batch.append(f);
    }if(!batch.isEmpty())publishFrames(batch);
}
void ChannelWorker::sendDiagnostic(ChannelSettings settings,diag::Request request,bool manualStart){
    auto reject=[this](const QString &error){emit diagnosticFinished(false,{},error);};
    if(settings.bus==Bus::Can&&(m_canUnresolved||!m_canEchoes.isEmpty()||(m_signal&&m_signal->hasUnconfirmedCanFrame()))){
        reject("An earlier CAN transaction is unresolved; diagnostic not submitted");return;
    }
    QString error;
    if(m_traceEnabled&&(m_traceFailed||settings.bus!=Bus::Can||settings.simulation)){reject("Trace mode unavailable: evidence incomplete or not physical CAN.");return;}
    if(!m_operations.permits(OperationCoordinator::Task::Diagnostic)||m_running||m_scanning||m_manualBusy||!m_session||m_session->state()!=ConnectionState::Connected){reject("通道未连接或正在执行操作");return;}
    if(settings.bus!=m_settings.bus||settings.simulation!=m_settings.simulation||(!request.raw&&!diag::Codec::validate(request.service,request.bytes,error))){reject(error.isEmpty()?"通道设置已变化":error);return;}
    withCanStartPermission(manualStart,[this,settings,request]{beginManualDiagnostic(settings,request);},reject);
}
void ChannelWorker::beginManualDiagnostic(ChannelSettings settings,diag::Request request){
    auto reject=[this](const QString &error){emit diagnosticFinished(false,{},error);};
    QString error;
    m_settings=settings;
    if(!m_manualMode){
        clearProtocol();boot::FlashProfile profile;
        if(!boot::FlashProfile::fromJson(settings.downloadProfile,profile,error)||!createProtocol(profile,error,true)){clearProtocol();reject(error);return;}
    }
    if(!m_uds){reject("UDS 会话不可用");return;}
    m_manualRequest=std::move(request);m_manualBusy=true;
    bool suppressed=false;for(const auto &f:m_manualRequest.service.request.fields)if(f.suppressible&&m_manualRequest.bytes.size()>1&&(quint8(m_manualRequest.bytes[1])&0x80))suppressed=true;
    bool functional=!m_manualRequest.service.physical&&m_manualRequest.service.functional;
    QByteArray expected=(m_manualRequest.raw||m_manualRequest.service.sid<0)?(m_manualRequest.bytes.isEmpty()?QByteArray{}:QByteArray(1,char(quint8(m_manualRequest.bytes[0])+0x40))):diag::Codec::expected(m_manualRequest.service,m_manualRequest.bytes);
    if(!m_uds->request(m_manualRequest.bytes,expected,
        [this](bool ok,const QByteArray &pdu,const QString &why){
            m_manualBusy=false;emit diagnosticFinished(ok,pdu,why.isEmpty()?(pdu.isEmpty()?"抑制正响应请求已完成":"收到正响应"):why);
        },suppressed,functional)){
        m_manualBusy=false;reject("UDS 请求队列拒绝请求");
    }
}

void ChannelWorker::cancelTask() {
    m_pendingImages.clear();
    restoreCanErrorReception();
    if(m_running || m_manualBusy || m_scanning)noteLinCancel("cancelTask");
    m_afterWake={};
    m_canStartAfterReconnect=false;
    if(m_settings.bus==Bus::Can&&(!m_canEchoes.isEmpty()||(m_uds&&m_uds->hasActiveRequest()&&m_udsWriteAttempted))){m_canUnresolved=true;m_recoveryCloseSucceeded=false;}
    if(m_signal)m_signal->stop();
    if(m_manualMode&&!m_manualBusy&&m_uds)m_uds->cancel();
    if(m_manualBusy){if(m_uds)m_uds->cancel();m_manualBusy=false;emit diagnosticFinished(false,{},"诊断请求已取消或连接关闭");}
    if(m_scanning)stopScan("扫描已取消");
    if(!m_running)return;
    if(m_job)m_job->cancel();
    m_repeat->stop();m_running=m_waiting=false;m_receive->setInterval(20);
    m_operations.release(OperationCoordinator::Task::Download);
    emit taskChanged(TaskState::Cancelled,m_progress,"下载已取消");
    emit logMessage("用户取消或连接关闭，下载任务已停止。");
}
bool ChannelWorker::observeDownloadWake(const TLINRcvMsg &message){
    if(!m_afterWake)return false;
    int readyMs=100;
    if(m_wakeRequest==LinWakeResult::HeaderQueued){
        if(message.Type!=mstStandard || message.TimeStamp<=m_wakeEarliestHeaderUs ||
           message.hHw!=m_session->configuration().preferredHandle ||
           message.FrameId!=0x7d || message.Direction!=dirSubscriber || message.Length!=8 ||
           message.ChecksumType!=cstClassic)return false;
        const auto flags=message.ErrorFlags;
        const bool empty=flags==MSG_ERR_SLAVE_NOT_RESPONDING ||
            (flags==(MSG_ERR_SLAVE_NOT_RESPONDING|MSG_ERR_TIMEOUT) && message.Checksum==0);
        if(flags && !empty){failPreview("LIN 唤醒帧头回读错误");return false;}
        // PLIN delivers the subscriber slot result after the break, sync and PID.
    }else{
        if(message.Type!=mstBusWakeUp)return false;
        if(message.ErrorFlags){failPreview("LIN 唤醒事件错误");return false;}
        // A local Vector wake event may timestamp the beginning of the pulse.
        readyMs+=5;
    }
    auto start=std::move(m_afterWake);
    m_afterWake={};
    QTimer::singleShot(readyMs,Qt::PreciseTimer,this,std::move(start));
    return true;
}
void ChannelWorker::receive() {
    m_receiveDrained=true;
    if(!m_session || m_session->state()!=ConnectionState::Connected || m_settings.simulation)return;
    FrameBatch batch;
    signal::BusFrameEvents events;QElapsedTimer budget;budget.start();
    if(m_lin) {
      do {
        TLINRcvMsg messages[64]={};const auto n=m_lin->recvRaw(64,messages);
        const auto error=m_lin->lastErrorCode();
        const auto reads=capturePlin(messages,n,TLINError(error),true);
        if(error!=errOK && error!=errRcvQueueEmpty) {
            const auto text=m_lin->lastErrorText();if(m_signal)m_signal->linkFailed(text);if(m_manualBusy){m_uds->cancel();m_manualBusy=false;emit diagnosticFinished(false,{},text);}if(m_running)failPreview(text);if(text!=m_receiveError){emit logMessage(text);m_receiveError=text;}break;
        }
        m_receiveError.clear();
        for(DWORD i=0;i<n;++i) {
            const auto &m=messages[i];
            const bool wakeReceipt=observeDownloadWake(m);
            if(m.Type!=mstStandard){
                if(m.Type>=mstOverrun){++m_scanErrors;emit logMessage("LIN 接收队列溢出。");if(m_signal)m_signal->linkFailed("LIN 接收队列溢出");if(m_running)failPreview("LIN 接收队列溢出");}continue;
            }
            const bool timeout=m.ErrorFlags&MSG_ERR_TIMEOUT;
            const bool noData=m.ErrorFlags&MSG_ERR_SLAVE_NOT_RESPONDING;
            const bool subscriber=m.Direction==dirSubscriber||m.Direction==dirSubscriberAutoLength;
            const auto frameId=quint8(m.FrameId&0x3f);
            // Fixed-length PLIN subscribers report the received byte count in Checksum on TIMEOUT.
            const bool peakResponseHeader = m.Direction == dirSubscriber && frameId == 0x3d && m.Length == 8
                && m.ChecksumType == cstClassic && m.Checksum == 0
                && m_session->configuration().hardwareKey.startsWith(QLatin1String("lin:"));
            const bool emptyPeakSlot = peakResponseHeader && m.ErrorFlags==(MSG_ERR_SLAVE_NOT_RESPONDING | MSG_ERR_TIMEOUT);
            const bool publisherReadback=frameId==0x3c && m.Direction==dirPublisher && m.Length==8;
            if(publisherReadback && !m_firstLinWrite.isEmpty() &&
               QByteArray(reinterpret_cast<const char*>(m.Data),8)==m_firstLinWrite &&
               (!timeout || m.Checksum>=8)){
                if(m_job)m_job->confirmRequestStart(m_firstLinStep);
                m_firstLinWrite.clear();
            }
            const bool inDownload=m_job && m_job->running();
            const bool hasStep=inDownload && m_job->ownsWireStep();
            const bool emptyVendorSlot=hasStep && m_lin->isEmptySlot(int(i));
            // In an owned 0x3D slot PLIN TIMEOUT reports how many bytes arrived.
            const bool zeroByteTimeout=hasStep && m_peakClockDomain && m.Direction==dirSubscriber && m.Checksum==0
                && (m.ErrorFlags==MSG_ERR_TIMEOUT || m.ErrorFlags==(MSG_ERR_TIMEOUT|MSG_ERR_SLAVE_NOT_RESPONDING));
            const bool absent = zeroByteTimeout || emptyVendorSlot || (subscriber && m.ErrorFlags == MSG_ERR_SLAVE_NOT_RESPONDING)
                || (emptyPeakSlot && (wakeReceipt || hasStep || (m_uds && m_uds->hasActiveRequest())));
            // Length remains the expected size when TIMEOUT is set.
            const int dataLength=timeout?qMin(int(m.Checksum),8):noData?0:qMin(int(m.Length),8);
            const bool malformedLength=m.Length<1||m.Length>8||((frameId==0x3c || (hasStep && frameId==0x3d)) && m.Length!=8);
            const bool bad=(m.ErrorFlags!=0&&!absent)||(!m.ErrorFlags&&malformedLength);
            const bool valid=!m.ErrorFlags&&!malformedLength;
            // Only a publisher's full diagnostic frame can confirm our write.
            const bool discard=inDownload && bad;
            QString frameDetail;
            if(discard){
                frameDetail=QString("LIN ID 0x%1 · ErrorFlags 0x%2 · length %3").arg(frameId,2,16,QChar('0')).arg(m.ErrorFlags,0,16).arg(dataLength);
                if(m_peakClockDomain && (m.ErrorFlags & MSG_ERR_GND_SHORT))frameDetail+=QStringLiteral(" · PEAK 逐帧报告对 GND 短路");
                if(m_peakClockDomain && (m.ErrorFlags & MSG_ERR_VBAT_SHORT))frameDetail+=QStringLiteral(" · PEAK 逐帧报告对 VBAT 短路");
                if(m_lin->isWireError(int(i),m))m_job->handleWireError(frameDetail);
                else m_job->stopForLinkFault(frameDetail+QStringLiteral(" · 通道或适配器事件"));
            }
            if(!discard && m_transport && publisherReadback)
                m_transport->confirmTransmitted(QByteArray(reinterpret_cast<const char*>(m.Data),8),valid);
            if(!discard && m_transport && !wakeReceipt)m_transport->receiveFrame(m.FrameId&0x3f,QByteArray(reinterpret_cast<const char*>(m.Data),dataLength),absent,bad);
            FrameRecord record;stampFrame(record);record.channel=m_settings.softwareId;
            record.bus=signal::Bus::Lin;record.id=m.FrameId&0x3f;record.typed=true;
            record.payload=QByteArray(reinterpret_cast<const char*>(m.Data),dataLength);
            record.hardwareUs=m.TimeStamp;record.checksum=(timeout||noData)?-1:m.Checksum;record.classicChecksum=m.ChecksumType==cstClassic;
            if(!reads.isEmpty()){record.peakRead=reads.at(int(i));record.peakClockDomain=record.peakRead->clockDomain;}
            // A queued slot may be read after its UDS request finished. Its monitor
            // result depends on the wire record, not on the current transport state.
            record.errorFlags=m.ErrorFlags;record.noResponse=absent || (emptyPeakSlot && record.peakClockDomain);
            const bool diagnosticTransmitFrame=frameId==0x3c&&!(m_signal&&m_signal->running());
            const bool transmitReadback=valid&&m.Direction==dirPublisher&&((m_signal&&m_signal->running())?m_signal->publishesLin(frameId):frameId==0x3c);
            signal::BusFrameEvent event;event.bus=signal::Bus::Lin;event.id=frameId;event.bytes=QByteArray(reinterpret_cast<const char*>(m.Data),dataLength);
            event.hardwareUs=m.TimeStamp;event.arrivalUs=captureTimeUs();event.valid=valid;
            event.source=absent?signal::EventSource::NoResponse:transmitReadback?signal::EventSource::HardwareEcho:signal::EventSource::Received;
            event.detail=absent?"无从节点响应":bad?QString("LIN 错误 0x%1").arg(m.ErrorFlags,0,16):"有效总线帧";events.append(event);
            record.direction="RX";record.identifier=QString("0x%1").arg(frameId,2,16,QChar('0')).toUpper();
            record.echo=transmitReadback;
            record.length=dataLength;
            if(valid||timeout)record.data=QString::fromLatin1(record.payload.toHex(' ')).toUpper();
            record.status=transmitReadback&&valid?"发送回读":(record.noResponse?"无从节点响应":(bad?QString("LIN 错误 0x%1").arg(m.ErrorFlags,0,16):"有效响应"));
            if(!frameDetail.isEmpty())record.status=frameDetail;
            record.error=bad && !record.noResponse;record.warning=record.noResponse;
            // A scheduled publisher has no separate software TX record. Its
            // hardware echo is the transmission record, not a duplicate RxD.
            // Diagnostic requests remain TxPending events; the actual valid bus
            // readback must remain visible as Tx even with optional RxD off.
            record.monitorHidden=transmitReadback&&!diagnosticTransmitFrame&&!m_settings.rxdEnabled&&!(m_signal&&m_signal->linScheduleRunning());batch.append(record);
            if(m_scanning){++m_scanEvents;if(valid)++m_scanResponses;if(bad)++m_scanErrors;}
        }
        m_receiveDrained=n<64;if(m_receiveDrained)break;
      }while(budget.nsecsElapsed()<2000000);
    } else if(m_can) {
      {
        TPCANMsg messages[64]={};TPCANTimestamp stamps[64]={};QElapsedTimer readTimer;if(m_traceEnabled)readTimer.start();bool tail=false;const auto n=m_can->recvRawWithTail(64,messages,stamps,tail);
        const qint64 readDurationUs=m_traceEnabled?readTimer.nsecsElapsed()/1000:-1;
        const qint64 readEndUs=m_traceEnabled?captureTimeUs():-1;
        const auto reads=capturePcan(messages,stamps,n,tail,m_can->lastErrorCode());
        // Avoid synchronous trace writes for routine empty polls while retaining
        // slow empty reads that can explain gaps before the next received frame.
        if(m_traceEnabled&&n==0&&readDurationUs>=10000){TraceTiming timing;timing.hardwareOperation="CAN_READ_EMPTY_SLOW";timing.hardwareDurationUs=readDurationUs;if(!traceRecord("PROFILE",0,0,{},false,timing))return;}
        const auto status=m_can->lastErrorCode();const auto statusText=m_can->lastErrorText();
        // PCAN Read discards an invalid incoming message. During confirmed
        // reset settling it is not a controller fault; GetStatus still is.
        const bool resetTail=waitingForCanReset()&&status==PCAN_ERROR_ILLDATA;
        const auto observed=resetTail?CanBusState::Ready:m_can->classifyStatus(status);
        QElapsedTimer statusTimer;if(m_traceEnabled)statusTimer.start();
        const auto polled=m_can->busState();
        const auto liveStatus=m_can->lastErrorCode();
        const qint64 statusDurationUs=m_traceEnabled?statusTimer.nsecsElapsed()/1000:-1;
        const bool supported=polled!=CanBusState::Unsupported;
        bool batchFault=false;
        if(supported){
            const auto state=observedCanState(observed,polled);
            if((state!=CanBusState::Ready||resetTail)&&!m_canBlocked&&m_traceEnabled){
                TraceTiming readTiming;readTiming.hardwareOperation=QString("CAN_READ_STATUS_0x%1").arg(status,0,16);readTiming.hardwareDurationUs=readDurationUs;
                TraceTiming liveTiming;liveTiming.hardwareOperation=QString("CAN_GET_STATUS_0x%1").arg(liveStatus,0,16);liveTiming.hardwareDurationUs=statusDurationUs;
                if(!traceRecord("PROFILE",0,0,{},false,readTiming)||!traceRecord("PROFILE",0,0,{},false,liveTiming))return;
            }
            batchFault=handleCanState(state,statusText,pcanResetWarning(observed,status,polled,liveStatus))||resetTail;
        }else{
            batchFault=status!=PCAN_ERROR_OK&&status!=PCAN_ERROR_QRCVEMPTY;
            if(m_canTransport&&batchFault)m_canTransport->linkFailed(statusText);
            if(m_signal&&batchFault)m_signal->linkFailed(statusText);
        }
        // A status frame can follow data in the same hardware batch. Stop the
        // transaction before delivering any part of a faulted batch.
        for(DWORD i=0;i<n;++i){
            const auto reported=m_can->statusFrame(messages[i]);
            if(reported!=CanBusState::Unsupported&&reported!=CanBusState::Ready){
                const auto &m=messages[i];
                const quint32 raw=(quint32(m.DATA[0])<<24)|(quint32(m.DATA[1])<<16)|(quint32(m.DATA[2])<<8)|quint32(m.DATA[3]);
                if(!m_canBlocked&&m_traceEnabled){
                    TraceTiming timing;timing.hardwareOperation=QString("CAN_STATUS_FRAME_0x%1").arg(raw,0,16);timing.hardwareDurationUs=readDurationUs;
                    if(!traceRecord("PROFILE",0,0,{},false,timing))return;
                }
                batchFault=handleCanState(reported,"PCAN status frame",pcanBusHeavy(raw))||batchFault;
            }
        }
        for(DWORD i=0;i<n;++i) {
            const auto &m=messages[i];
            boot::CanFrame frame{m.ID,bool(m.MSGTYPE&PCAN_MESSAGE_EXTENDED),bool(m.MSGTYPE&PCAN_MESSAGE_RTR),bool(m.MSGTYPE&(PCAN_MESSAGE_ERRFRAME|PCAN_MESSAGE_STATUS)),bool(m.MSGTYPE&PCAN_MESSAGE_FD),QByteArray(reinterpret_cast<const char*>(m.DATA),qMin(int(m.LEN),8))};
            const bool echo=m.MSGTYPE&PCAN_MESSAGE_ECHO;
            signal::BusFrameEvent event;event.bus=signal::Bus::Can;event.id=m.ID;event.extended=frame.extended;event.bytes=frame.data;
            event.rtr=frame.rtr;event.length=m.LEN;event.valid=!frame.error&&!frame.fd&&m.LEN<=8;event.source=echo?signal::EventSource::HardwareEcho:signal::EventSource::Received;
            event.hardwareUs=(quint64(stamps[i].millis_overflow)<<32)*1000+quint64(stamps[i].millis)*1000+stamps[i].micros;
            event.arrivalUs=captureTimeUs();event.detail=event.valid?"CAN 总线帧":"CAN 状态/错误/非经典数据帧";events.append(event);
            int echoIndex=-1;
            const bool downloadWireError=!batchFault && m_job && m_job->running()
                && frame.error && m_can->isWireError(int(i),m);
            if(echo && !downloadWireError)for(int k=0;k<m_canEchoes.size();++k){const auto &pending=m_canEchoes[k];
                if(pending.frame.id==frame.id&&pending.frame.extended==frame.extended&&pending.frame.data==frame.data){echoIndex=k;break;}
            }
            if(echoIndex>=0&&(echoIndex>0||!m_session||m_canEchoes[echoIndex].generation!=m_session->generation())){
                m_canUnresolved=true;m_recoveryCloseSucceeded=false;batchFault=true;echoIndex=-1;
                if(m_canTransport)m_canTransport->linkFailed("CAN transmit echoes arrived out of order");
            }
            TraceTiming timing;timing.driverTimestampUs=qint64(event.hardwareUs);timing.hostReadEndUs=readEndUs;timing.hardwareOperation="CAN_READ_BATCH";timing.hardwareDurationUs=readDurationUs;
            timing.frameFormat=frame.extended?"EXT":"STD";if(frame.rtr)timing.frameFormat+="|RTR";if(frame.error)timing.frameFormat+="|ERR";if(frame.fd)timing.frameFormat+="|FD";
            if(echoIndex>=0)timing.sendCallUs=m_canEchoes[echoIndex].sendCallUs;
            if(!traceRecord(echo?"TX echo":"RX",m.ID,m.LEN,frame.data,event.valid,timing))return;
            if(frame.error&&!supported&&m_signal)m_signal->linkFailed(event.detail);
            if(downloadWireError){
                if(m_job->stopsOnWireError() && (!m_canEchoes.isEmpty() || (m_uds->hasActiveRequest() && m_udsWriteAttempted))){
                    m_canUnresolved=true;m_recoveryCloseSucceeded=false;
                }
                m_job->handleWireError(QString("CAN · ID 0x%1 · type 0x%2").arg(m.ID,0,16).arg(m.MSGTYPE,0,16));
            }else if(echo){
                if(echoIndex>=0 && !event.valid && m_job && m_job->running()){
                    m_canTransport->linkFailed("CAN transmit confirmation contained invalid controller or frame metadata");
                }else if(echoIndex>=0){
                    const auto pending=m_canEchoes.takeAt(echoIndex);
                    if(!batchFault && pending.owner){
                        if(event.valid && m_job && m_job->running() && !frame.data.isEmpty() && (quint8(frame.data[0])>>4)<=1)
                            m_job->confirmRequestStart(m_uds->activeDownloadStep());
                        pending.owner->confirmTransmitted(pending.token);
                    }
                }
            }else if(!batchFault&&m_canTransport){
                if(frame.error)m_canTransport->linkFailed("CAN 总线错误或状态帧");
                else m_canTransport->receiveFrame(frame);
            }
            FrameRecord r;stampFrame(r);
            r.typed=true;r.id=m.ID;r.extended=frame.extended;r.fd=frame.fd;r.rtr=frame.rtr;r.payload=frame.data;
            r.echo=echo;r.hardwareUs=event.hardwareUs;r.error=frame.error||frame.fd||m.LEN>8;r.errorFlags=m.MSGTYPE;
            if(!reads.isEmpty()){r.peakRead=reads.at(int(i));r.peakClockDomain=r.peakRead->clockDomain;}
            r.channel=m_settings.softwareId;r.direction=echo?"TX ECHO":"RX";r.identifier=QString("0x%1").arg(m.ID,0,16).toUpper();
            r.length=m.LEN;r.data=QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(m.DATA),qMin(int(m.LEN),8)).toHex(' ')).toUpper();
            r.status=frame.fd?"当前经典 CAN 接口无法完整采集 CAN FD":(m.MSGTYPE&PCAN_MESSAGE_STATUS)?"硬件状态":"CAN";r.hardwareStatus=bool(m.MSGTYPE&PCAN_MESSAGE_STATUS);r.warning=m.MSGTYPE&PCAN_MESSAGE_STATUS;batch.append(r);
        }
        // Yield after at most 64 CAN frames; a full batch schedules an
        // immediate continuation below even if no further event arrives.
        m_receiveDrained=n<64;
      }
    }
    if(!batch.isEmpty())publishFrames(batch);
    if(!events.isEmpty()){if(m_signal&&!m_canBlocked)m_signal->observe(events);emit busEvents(events);}
    if(!m_receiveDrained){if(!m_receivePump->isActive())m_receivePump->start(0);}
    else if(m_running&&m_lin&&m_transport&&m_transport->awaitingDownloadTransmit()){
        if(!m_receivePump->isActive())m_receivePump->start(1);
    }
    else if(!m_canNotifier&&!m_canEchoes.isEmpty()&&m_canTransport&&m_canTransport->busy()){
        if(!m_receivePump->isActive())m_receivePump->start(1);
    }
}
void ChannelWorker::startHeaderScan() {
    QString detail;const auto health=m_lin?m_lin->hardwareHealth(&detail):Health::Removed;
    if(!m_operations.permits(OperationCoordinator::Task::Scan) || m_scanning || m_running || m_manualBusy || !m_lin || !m_session || m_session->state()!=ConnectionState::Connected ||
       (health!=Health::Ready && health!=Health::Sleeping)) {
        emit logMessage("扫描需要处于活动状态的真实 LIN 主机连接。"+detail);emit commandFinished();return;
    }
    QString error;if(!diagnosticMaster(error)){emit logMessage(error);emit commandFinished();return;}
    clearProtocol();m_operations.acquire(OperationCoordinator::Task::Scan);clearLinQueue();m_scanning=true;m_scanId=0;m_scanSent=m_scanEvents=m_scanResponses=m_scanErrors=0;
    m_scan->setInterval(qMax(100,2000000/m_settings.bitrate));
    emit scanChanged(true,"扫描 00–3B、3D · 仅帧头");emit logMessage("开始帧头扫描；不发送控制数据或 UDS 请求。");
    m_scan->start();scanTick();emit commandFinished();
}
void ChannelWorker::scanTick() {
    if(!m_scanning)return;
    if(m_scanId==0x3c)++m_scanId;
    if(m_scanId>0x3d) {
        receive();
        m_scanErrors+=qAbs(m_scanSent-m_scanEvents);
        stopScan(QString("扫描完成 · %1 个帧头 / %2 个事件 / %3 个有效响应 / %4 个错误")
                 .arg(m_scanSent).arg(m_scanEvents).arg(m_scanResponses).arg(m_scanErrors));
        return;
    }
    TLINMsg message={};message.FrameId=BYTE(m_scanId++);message.Length=8;
    message.Direction=dirSubscriberAutoLength;message.ChecksumType=message.FrameId==0x3d?cstClassic:cstAuto;
    if(!m_lin->sendRaw(message)){stopScan("扫描失败："+m_lin->lastErrorText());return;}
    ++m_scanSent;
}
void ChannelWorker::stopScan(const QString &text){m_scan->stop();m_scanning=false;m_operations.release(OperationCoordinator::Task::Scan);emit scanChanged(false,text);emit logMessage(text);}
void ChannelWorker::shutdown() {
    stopReceiveNotifier();
    if(m_signal){m_signal->stop();m_signal.reset();}
    clearProtocol();
    if(m_receive)m_receive->stop();
    if(m_scan)m_scan->stop();
    if(m_repeat)m_repeat->stop();
    m_running=m_scanning=m_waiting=false;
    m_session.reset();m_can.reset();m_lin.reset();m_canEchoes.clear();
}
}
