#pragma once
#include "FirmwareImage.h"
#include "UdsSession.h"
#include "DownloadSteps.h"
#include "T008Target.h"
#include <QJsonObject>
#include <QSet>
#include <memory>
namespace boot {
class KeyProvider {
public:
    virtual ~KeyProvider()=default;
    virtual QByteArray calculate(quint8 level,const QByteArray &seed,QString &error)=0;
};
// Explicitly a fixture algorithm. It must never be selected for an unconfigured physical ECU.
class SimulationKey final : public KeyProvider {
public: QByteArray calculate(quint8,const QByteArray &,QString &) override;
};
class SeedAsKey final : public KeyProvider {
public: QByteArray calculate(quint8,const QByteArray &seed,QString &error) override {
    error.clear();if(seed.isEmpty()){error="Empty security seed";return {};}
    return seed;
}
};
class ZeroKey final : public KeyProvider {
public: QByteArray calculate(quint8,const QByteArray &,QString &error) override {error.clear();return QByteArray(1,char(0));}
};
struct FlashProfile {
    QString name="Simulated UDS ECU",keyProvider="simulation-xor-v1";
    bool simulationOnly=true;
    QString flow="legacy",keyLibrary,target="generic";
    bool isT008()const{return target==t008::Target;}
    bool isS32kV2()const{return target=="s32k144-t008-t009-v2"||target=="s32k144-t010-v2";}
    bool isT010V2()const{return target=="s32k144-t010-v2";}
    QJsonObject stepEnabled,negativeResponseChecks,timeoutChecks,errorFrameChecks;
    bool enabled(const QString &id)const{
        for(const auto &step:downloadSteps())if(id==step.id)return stepEnabled.value(id).toBool(flow!="boot"||!step.appOnly);
        return false;
    }
    bool checksNegativeResponse(const QString &step)const{return requiresNegativeResponseCheck(step)||negativeResponseChecks.value(step).toBool(isT008()||flow=="legacy");}
    bool checksErrorFrame(const QString &id) const{return errorFrameChecks.value(id).toBool(defaultErrorFrameCheck(id));}
    bool checksTimeout(const QString &step)const{
        return !suppressesPositiveResponse(step)&&!fixedUncheckedTimeout(step)&&timeoutChecks.value(step).toBool(isT008()||flow=="legacy");
    }
    quint8 session=2,appSecurityLevel=0x01,securityLevel=0x11;
    quint16 eraseRoutine=0xff00,verifyRoutine=0xdd02,dependencyRoutine=0xff01,identityDid=0xf180;
    int consecutiveFrameByteLimit=4095,resetWaitMs=10;
    quint32 applicationEraseBase=0,applicationEraseLength=0x4000000;
    quint32 bootEraseBase=0x5000,bootEraseLength=0x14000;
    quint32 applicationBBase=0,bootBBase=0x68000;
    bool applicationHasB=false,bootHasB=true;
    quint32 calibBase=0x7e000,calibLength=0x1000;
    QByteArray fingerprintData;
    static bool fromJson(const QJsonObject &,FlashProfile &,QString &);
    QJsonObject toJson() const;
};
class FlashJob final : public QObject {
    Q_OBJECT
public:
    FlashJob(UdsSession &,FlashProfile,std::unique_ptr<KeyProvider>,QObject *parent=nullptr);
    ~FlashJob() override{cancel();}
    bool start(const FirmwareImage &application,const FirmwareImage &driver,QString &error);
    bool start(const FirmwareImage &application,const FirmwareImage &driver,const FirmwareImage &bootBundle,QString &error);
    bool start(const FirmwareImage &application,const FirmwareImage &driver,const FirmwareImage &bootBundle,const FirmwareImage &calibration,QString &error);
    bool prepare(const FirmwareImage &application,const FirmwareImage &driver,const FirmwareImage &bootBundle,
                 const FirmwareImage &calibration,const QSet<quint32> &singlePackages,QString &error);
    bool startPrepared(QString &error);
    void cancel();
    void confirmRequestStart(const QString &id);
    void stopForLinkFault(const QString &detail);
    void handleWireError(const QString &detail);
    bool stopsOnWireError() const{return ownsWireStep() && m_profile.checksErrorFrame(m_wireStep);}
    bool ownsWireStep() const{return m_running && !m_wireStep.isEmpty();}
    bool running() const{return m_running;}
    bool waitingForCanReset() const{return m_running&&m_canResetWait.isValid();}
    void setCanResetReadiness(std::function<bool()> ready,int recoveryMs);
signals:
    void progress(int,QString);
    void finished(bool,QString);
    void transferPlanned(const QString &message);
    void notice(QString);
    void stepEvent(QString);
private:
    void ask(const QByteArray &,const QByteArray &,std::function<void(const QByteArray &)>);
    void seed();
    void enterProgramming();
    void preSteps(int);
    void postSteps(int);
    void unlock(quint8,const QString &,const QString &,std::function<void()>);
    void identify();
    bool withinDeadline();
    void done();
    void step(const QString &,const QByteArray &,const QByteArray &,std::function<void(const QByteArray &)>,bool requiredData=false,
              std::function<bool(const QByteArray &)> specialNegative={},QByteArray recoverableNegative={});
    void nextImage();
    enum class RomTarget { Boot,Calib,App };
    void eraseTarget(RomTarget,bool useB=false);
    void download();
    void block();
    void verify();
    void finalSteps();
    void resetAfterTransfers();
    void finishResetWait(quint64 epoch);
    void fail(const QString &);
    void report(const QString &);
    QString stepText(const QString &) const;
    UdsSession &m_session;FlashProfile m_profile;std::unique_ptr<KeyProvider> m_key;
    QVector<Segment> m_segments;int m_driverCount=0,m_index=0,m_offset=0,m_blockSize=0,m_blockLength=0;
    int m_bootIndex=-1,m_appIndex=-1;
    int m_calibIndex=-1;
    QVector<Segment> m_bootAlternate,m_appAlternate;
    bool m_bootUsingB=false,m_appUsingB=false;
    quint8 m_sequence=1;quint64 m_epoch=0;qint64 m_total=0,m_acked=0;bool m_running=false;
    int m_ignored=0,m_transferPacket=0;bool m_isV2=false,m_prepared=false;
    QString m_wireStep,m_wireLabel;
    std::function<bool()> m_canReady;
    int m_canRecoveryMs=0;
    QElapsedTimer m_canResetWait;
    QSet<quint8> m_unresolvedSids;
    t008::Plan m_targetPlan,m_alternateTargetPlan;QTimer m_deadline;QElapsedTimer m_wall;QString m_versionObservation;
};
}
