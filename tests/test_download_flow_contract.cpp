#include <QtTest>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QTreeView>
#include <QFontDatabase>
#include <QFile>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QTemporaryDir>
#include "infrastructure/ChannelWorker.h"
#include "infrastructure/DownloadProduct.h"
#include "protocol/FlashJob.h"
#include "views/ChannelPage.h"
#include "TestEventWait.h"
#include "ContractWireFixture.h"
#include "RomMarkerFixture.h"
using namespace boot;
static QByteArray be16(quint16 value){return QByteArray(1,char(value>>8))+char(value);}
static QByteArray currentDriverFixture(){return marker_fixture::driver();}
struct PanelCanState {communication::SoftwareChannelConfiguration opened;QList<TPCANMsg> sent;};
class PanelCan final:public host::CanHardware {
public:
    explicit PanelCan(std::shared_ptr<PanelCanState> state):state(std::move(state)){}
    communication::HardwareChannels scan(QString &error)override{
        error.clear();communication::HardwareChannel h;h.bus=communication::Bus::Can;h.key="panel-test";h.handle=0x51;h.available=true;return {h};
    }
    bool open(const communication::HardwareChannel&,const communication::SoftwareChannelConfiguration &config,QString &error)override{state->opened=config;error.clear();return true;}
    bool close(QString &error)override{error.clear();return true;}
    communication::Health health(QString &error)override{error.clear();return communication::Health::Ready;}
    bool sendRaw(TPCANMsg frame)override{state->sent.append(frame);return true;}
    DWORD recvRaw(DWORD,TPCANMsg*,TPCANTimestamp*)override{return 0;}
    unsigned long lastErrorCode()const override{return PCAN_ERROR_QRCVEMPTY;}
    QString lastErrorText()const override{return {};}
    bool enableEcho()override{return true;}
private:std::shared_ptr<PanelCanState> state;
};

class DownloadFlowContract final:public QObject {
    Q_OBJECT
    static QByteArray linked(quint32 base,int bytes,char fill){QByteArray data(bytes,fill);for(int i=0;i<64;++i)data[i]=0;auto word=[&](int at,quint32 n){for(int i=0;i<4;++i)data[at+i]=char(n>>(8*i));};word(0,0x20001000);word(4,base+0x101);word(8,base+0x105);word(12,base+0x109);return data;}
    static QByteArray nativeApp(int slot,char fill){auto data=QByteArray(4096,char(0xff))+QByteArray(4096,fill);data.replace(0,8,"T010APP1");data[8]=0;data[9]=0x10;data[10]=data[11]=0;data[87]=char(slot);const quint32 base=slot?0x49000:0x15000;data.replace(4096,64,QByteArray(64,0));auto word=[&](int at,quint32 n){for(int i=0;i<4;++i)data[at+i]=char(n>>(8*i));};word(4096,0x20001000);for(int i=1;i<16;++i)word(4096+i*4,base+0x1401);return data;}
private slots:
    void initTestCase(){QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");}
    void fileInspectionIsReadOnlyAndKeepsManualFallback(){
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;host::ChannelViewModel vm(s);
        const auto original=vm.settings().toJson();QSignalSpy changed(&vm,&host::ChannelViewModel::settingsChanged);
        QTemporaryDir temp(QCoreApplication::applicationDirPath()+"/download-inspection-XXXXXX");QVERIFY(temp.isValid());
        const QList<QPair<QByteArray,QString>> samples={{currentDriverFixture(),"driver"},{QByteArray("T008APP2").leftJustified(128,'A'),"app"},
            {QByteArray("T010APP1").leftJustified(128,'A'),"app"},{marker_fixture::boot(),"boot"},{marker_fixture::calib(),"calib"},{QByteArray(4096,'?'),""}};
        int index=0;
        for(const auto &sample:samples){const auto path=temp.filePath(QString::number(index++)+".bin");QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));QCOMPARE(file.write(sample.first),qint64(sample.first.size()));file.close();
            QString role="stale",error="stale";QVERIFY2(vm.inspectDownloadFile(path,role,error),qPrintable(error));QCOMPARE(role,sample.second);QVERIFY(error.isEmpty());}
        QString role="stale",error;QVERIFY(!vm.inspectDownloadFile(temp.filePath("missing.bin"),role,error));QVERIFY(role.isEmpty());QVERIFY(!error.isEmpty());
        QCOMPARE(vm.settings().toJson(),original);QCOMPARE(changed.size(),0);
    }
    void opaqueHexUsesOnlyAnUnambiguousConfiguredAddress(){
        QTemporaryDir dir;QVERIFY(dir.isValid());const auto path=dir.filePath("opaque.hex");
        QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(":01012300AB30\n:00000001FF\n");file.close();
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;
        s.applicationAddress="00000123";s.applicationLength="00000001";
        auto inferred=[&]{
            host::ChannelViewModel vm(s);QString role,error;
            const bool inspected=vm.inspectDownloadFile(path,role,error);
            return inspected?role:QString("error: ")+error;
        };
        s.calibAddress="00000000";QCOMPARE(inferred(),QString("app"));
        s.calibAddress=s.applicationAddress;QCOMPARE(inferred(),QString());
        s.applicationAddress="00000234";s.calibAddress="00000000";QCOMPARE(inferred(),QString());
    }
    void packageIssuesGroupKnownValuesWithoutFalseFailures(){
        host::DownloadProduct product{ROM_MARKER_HARDWARE_CODE};
        host::DownloadIssues issues;
        host::DownloadIdentity identity;
        PackageIssue issue;
        auto check=[&](QByteArray bytes,quint32 role){
            FirmwareImage image;image.binary=true;image.segments.append({0,bytes});
            return product.check(image,"package.bin",role,identity,issues,issue);
        };
        auto driver=marker_fixture::driver();
        driver.replace(0,8,"TST02000");
        driver[16]=char(0xff);
        QVERIFY(!check(driver,ROM_MARKER_DRIVER));
        QCOMPARE(issue,PackageIssue::ProjectConflict);
        auto calib=marker_fixture::calib();
        calib.replace(int(ROM_MARKER_APP_OFFSET),8,"TST02000");
        QVERIFY(!check(calib,ROM_MARKER_CAL));
        QVERIFY(!check(calib,ROM_MARKER_CAL)); // Duplicate values and roles occur in bundles.
        QVERIFY(check(marker_fixture::app(),ROM_MARKER_APP));
        auto boot=marker_fixture::boot();
        boot[int(ROM_MARKER_APP_OFFSET)+16]=char(0xff);
        QVERIFY(!check(boot,ROM_MARKER_BOOT));
        QCOMPARE(issue,PackageIssue::HardwareUnknown);
        QVERIFY(identity.driverStage.isEmpty());
        issues.add(PackageIssue::AddressUnknown,"driver.bin",ROM_MARKER_DRIVER);
        issues.add(PackageIssue::AddressConflict,"app.bin",ROM_MARKER_APP);
        QCOMPARE(issues.text(),QStringLiteral("地址冲突：App；无法识别地址：FlashDriver\n"
            "项目号冲突：App(%1)-FlashDriver,Calib(TST02000)；无法识别硬件版本：FlashDriver,Boot")
            .arg(QString::fromLatin1(ROM_MARKER_PROJECT_KEYWORD)));
        QVERIFY(issues.hasInformationIssue());
    }
    void bmsPreflightMatchesDriverAndRejectsDamagedPackages(){
        constexpr quint32 base=0x08005800;
        const auto check=[](QByteArray bytes,quint32 role,host::DownloadIdentity &identity){
            host::DownloadProduct product{ROM_MARKER_HARDWARE_CODE};
            host::DownloadIssues issues;
            PackageIssue issue;
            FirmwareImage image;
            image.binary=true;
            image.segments={{0,bytes}};
            return product.check(image,"test.bin",role,identity,issues,issue);
        };
        const auto app=marker_fixture::descriptorApp(2048,0,base,true);
        const auto driver=marker_fixture::bmsDriver();
        host::DownloadIdentity matching;
        QVERIFY(check(driver,ROM_MARKER_DRIVER,matching));
        QVERIFY(check(app,ROM_MARKER_APP,matching));
        QCOMPARE(matching.project,QByteArray("GD32MBMS"));
        QVERIFY(check(marker_fixture::bmsCalib(),ROM_MARKER_CAL,matching));
        auto fixedBoot=marker_fixture::boot();
        marker_fixture::seal(fixedBoot,ROM_MARKER_BOOT,"1PT1","20261012",4096,ROM_MARKER_BMS_PROJECT);
        host::DownloadIdentity bootSelection;
        QVERIFY(check(driver,ROM_MARKER_DRIVER,bootSelection));
        QVERIFY(!check(fixedBoot,ROM_MARKER_BOOT,bootSelection));
        host::DownloadIdentity mixed;
        QVERIFY(check(marker_fixture::driver(),ROM_MARKER_DRIVER,mixed));
        QVERIFY(!check(app,ROM_MARKER_APP,mixed));
        QVERIFY(mixed.incompatible);
        auto wrongStage=app;
        marker_fixture::seal(wrongStage,ROM_MARKER_APP,"1PT2","20261010",2048,ROM_MARKER_BMS_PROJECT);
        host::DownloadIdentity stage;
        QVERIFY(!check(wrongStage,ROM_MARKER_APP,stage));
        QVERIFY(stage.incompatible);
        auto damaged=app;
        damaged[2048+32]=0;
        host::DownloadIdentity corrupt;
        QVERIFY(!check(damaged,ROM_MARKER_APP,corrupt));
        QVERIFY(corrupt.incompatible);
    }
    void bmsAppVectorWarningPreservesBothSlots_data(){
        QTest::addColumn<bool>("splitHex");
        QTest::addColumn<bool>("warnA");
        QTest::newRow("BIN warning in A")<<false<<true;
        QTest::newRow("BIN warning in B")<<false<<false;
        QTest::newRow("HEX warning in A")<<true<<true;
        QTest::newRow("HEX warning in B")<<true<<false;
    }
    void bmsAppVectorWarningPreservesBothSlots(){
        QFETCH(bool,splitHex);
        QFETCH(bool,warnA);
        constexpr int prefix=2048;
        auto a=marker_fixture::descriptorApp(prefix,0,0x31000,true);
        auto b=marker_fixture::descriptorApp(prefix,1,0x71000,true);
        auto &warned=warnA?a:b;
        marker_fixture::put32(warned,prefix,0x45123004);
        marker_fixture::seal(warned,ROM_MARKER_APP,"1PT1","20261010",prefix,ROM_MARKER_BMS_PROJECT);
        FirmwareImage image;
        image.binary=!splitHex;
        if(splitHex)image.segments={{0x31000,a},{0x71000,b}};
        else image.segments={{0,a+b}};

        host::DownloadProduct product{ROM_MARKER_HARDWARE_CODE};
        host::DownloadIdentity identity;
        host::DownloadIssues issues;
        PackageIssue issue;
        QVERIFY(product.check(image,"pair",ROM_MARKER_APP,identity,issues,issue));
        QVERIFY(!identity.incompatible);
        QCOMPARE(issues.text(),QStringLiteral("无法识别地址：App"));
        QVector<Segment> primary,alternate;
        QString error;
        QVERIFY2(FirmwareImage::planSlots(image,0x61011,0x91033,true,73,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary.size(),1);
        QCOMPARE(alternate.size(),1);
        QCOMPARE(primary.first().address,quint32(0x61011));
        QCOMPARE(alternate.first().address,quint32(0x91033));
        QCOMPARE(primary.first().data,a);
        QCOMPARE(alternate.first().data,b);
    }
    void bmsCalibAndAppRequireSeparateTransactions(){
        FlashProfile profile;
        ContractWire wire;
        UdsSession session(wire,{});
        FlashJob job(session,profile,std::make_unique<SimulationKey>());
        FirmwareImage app,driver,calib;
        app.segments={{0,marker_fixture::descriptorApp(2048,0,0x08005800,true)}};
        driver.segments={{0,marker_fixture::bmsDriver()}};
        calib.segments={{0,marker_fixture::bmsCalib()}};
        QString error;
        QVERIFY(!job.prepare(app,driver,{},calib,{},error));
        QVERIFY(error.contains("separate download"));
        QVERIFY(wire.requests.isEmpty());
    }
    void warningWaitsForCurrentConfirmation_data(){
        QTest::addColumn<bool>("accept");
        QTest::newRow("cancel")<<false;
        QTest::newRow("accept")<<true;
    }
    void warningWaitsForCurrentConfirmation(){
        QFETCH(bool,accept);
        QTemporaryDir files;
        QVERIFY(files.isValid());
        auto boot=marker_fixture::boot();
        const int crcByte=int(ROM_MARKER_APP_OFFSET)+60;
        boot[crcByte]=char(boot.at(crcByte)^1);
        const auto write=[&](const QString &name,const QByteArray &bytes){
            QFile output(files.filePath(name));
            return output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size();
        };
        QVERIFY(write("driver.bin",marker_fixture::driver()));
        QVERIFY(write("opaque.bin",QByteArray(4096,'X')));
        QVERIFY(write("boot.bin",boot));
        auto settings=host::ChannelSettings::defaults(communication::Bus::Can);
        settings.hardwareKey="panel-test";settings.handle=0x51;
        settings.downloadFiles={
            QJsonObject{{"role","driver"},{"path",files.filePath("driver.bin")}},
            QJsonObject{{"role","app"},{"path",files.filePath("opaque.bin")}},
            QJsonObject{{"role","boot"},{"path",files.filePath("boot.bin")}}
        };
        auto wire=std::make_shared<PanelCanState>();
        host::ChannelWorker worker(settings,[wire]{return std::make_unique<PanelCan>(wire);});
        QSignalSpy warning(&worker,&host::ChannelWorker::downloadPreflightConfirmation);
        QSignalSpy failed(&worker,&host::ChannelWorker::downloadPreflightFailed);
        QSignalSpy task(&worker,&host::ChannelWorker::taskChanged);
        worker.initialize();worker.connectChannel(settings);worker.startPreview(settings);
        QCOMPARE(failed.count(),0);
        QCOMPARE(warning.count(),1);
        const auto token=warning.first()[0].toULongLong();
        const auto text=warning.first()[1].toString();
        QCOMPARE(text,QStringLiteral("无法识别下载包类型：opaque.bin\n配置校验失败：Boot\n\n"
                                    "App以单包解析；Boot以单包解析；信息不匹配，依然下载？"));
        QVERIFY(wire->sent.isEmpty());
        worker.confirmDownloadPreflight(token+1,true);
        QVERIFY(wire->sent.isEmpty());
        worker.confirmDownloadPreflight(token,accept);
        if(accept){
            QTRY_VERIFY_WITH_TIMEOUT(!wire->sent.isEmpty(),500);
            QCOMPARE(warning.count(),1);
            QCOMPARE(failed.count(),0);
        }else{
            QVERIFY(wire->sent.isEmpty());
            QVERIFY(!task.isEmpty());
            QCOMPARE(task.last()[0].value<host::TaskState>(),host::TaskState::Cancelled);
        }
        worker.cancelTask();
    }
    void fileListCommitDerivesPathsAndRejectsAtomically(){
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;host::ChannelViewModel vm(s);QString error;
        auto row=[](const char *role,const char *path,const char *id){return QJsonObject{{"role",role},{"path",path},{"id",id}};};
        const QJsonArray files={row("app","app.bin","a"),row("calib","cal.bin","c"),row("driver","driver.bin","d"),row("boot","boot.bin","b")};
        auto before=vm.settings().toJson();QVERIFY(vm.updateDownloadFiles(files,error));const auto &applied=vm.settings();
        QCOMPARE(applied.flashPath,QString("driver.bin"));QCOMPARE(applied.applicationPath,QString("app.bin"));
        QStringList roles;for(const auto &v:applied.downloadFiles)roles.append(v.toObject()["role"].toString());QCOMPARE(roles,QStringList({"driver","boot","calib","app"}));
        auto after=applied.toJson();for(const auto key:{"downloadFiles","flashPath","applicationPath"}){before.remove(key);after.remove(key);}QCOMPARE(after,before);
        const auto saved=applied.toJson();QSignalSpy commits(&vm,&host::ChannelViewModel::settingsChanged);
        auto duplicate=files;duplicate.append(row("app","replacement.bin","replacement"));QVERIFY(!vm.updateDownloadFiles(duplicate,error));QVERIFY(!error.isEmpty());QCOMPARE(vm.settings().toJson(),saved);QCOMPARE(commits.size(),0);
        auto source=vm.findChild<host::ChannelModel*>();QVERIFY(source);source->taskChanged(host::TaskState::Running,0,{});
        QVERIFY(!vm.updateDownloadFiles({},error));QCOMPARE(vm.settings().toJson(),saved);QCOMPARE(commits.size(),0);
        source->taskChanged(host::TaskState::Completed,100,{});QVERIFY(vm.updateDownloadFiles({},error));
        QVERIFY(vm.settings().downloadFiles.isEmpty());QVERIFY(vm.settings().flashPath.isEmpty());QVERIFY(vm.settings().applicationPath.isEmpty());
    }
    void frontPanelTransportAndRepeatReachWorker_data(){
        QTest::addColumn<QString>("target");
        QTest::newRow("generic")<<QString("generic");QTest::newRow("S32K current")<<QString("s32k144-t008-t009-v2");QTest::newRow("historical T008")<<QString(t008::Target);
    }
    void frontPanelTransportAndRepeatReachWorker(){
        QFETCH(QString,target);QTemporaryDir temp(QCoreApplication::applicationDirPath()+"/panel-worker-XXXXXX");QVERIFY(temp.isValid());
        const auto driver=temp.filePath("driver.bin"),boot=temp.filePath("boot.bin");
        for(const auto &fileData:{qMakePair(driver,currentDriverFixture()),qMakePair(boot,marker_fixture::boot())}){QFile f(fileData.first);QVERIFY(f.open(QIODevice::WriteOnly));QCOMPARE(f.write(fileData.second),qint64(fileData.second.size()));}
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=false;s.hardwareKey="panel-test";s.handle=0x51;s.bitrate=250000;s.autoReconnect=true;
        s.downloadTxId="612";s.downloadRxId="6A2";s.functionalId="6DF";s.canNetwork["padding"]=0xaa;
        s.repeatDownloadEnabled=true;s.repeatDownloadCount=3;s.repeatDownloadIntervalMs=17;s.flashAddress="20001400";s.bootBAddress.clear();
        s.downloadFiles={QJsonObject{{"role","driver"},{"path",driver}},QJsonObject{{"role","boot"},{"path",boot}}};
        FlashProfile p;p.target=target;p.flow="boot";p.simulationOnly=false;p.keyProvider="seed-as-key";p.keyLibrary.clear();p.stepEnabled["pre1003"]=true;s.downloadProfile=p.toJson();
        const auto original=s.toJson();auto state=std::make_shared<PanelCanState>();
        host::ChannelWorker worker(s,[state]{return std::make_unique<PanelCan>(state);});QSignalSpy log(&worker,&host::ChannelWorker::logMessage);
        worker.initialize();worker.connectChannel(s);worker.startPreview(s);
        QVERIFY2(waitForTest([&]{return !state->sent.isEmpty();},500),qPrintable(log.isEmpty()?QString("no transmission"):log.last()[0].toString()));
        QCOMPARE(state->opened.bitrate,250000);QVERIFY(state->opened.autoReconnect);
        QCOMPARE(quint32(state->sent.first().ID),quint32(0x612));QCOMPARE(int(state->sent.first().DATA[3]),0xaa);
        bool countReached=false;for(const auto &entry:log)if(entry[0].toString().contains("1/3"))countReached=true;QVERIFY(countReached);
        QCOMPARE(s.toJson(),original);worker.cancelTask();worker.shutdown();
    }
    void currentDriverHonorsConfiguredRoutines_data(){
        QTest::addColumn<quint16>("verify");QTest::addColumn<quint16>("dependency");
        QTest::newRow("saved-T009")<<quint16(0xff01)<<quint16(0xff02);
        QTest::newRow("current-T008")<<quint16(0xdd02)<<quint16(0xff01);
        QTest::newRow("custom-menu-values")<<quint16(0xa001)<<quint16(0xb001);
    }
    void currentDriverHonorsConfiguredRoutines(){
        QFETCH(quint16,verify);QFETCH(quint16,dependency);
        FirmwareImage driver;driver.segments={{0x20001400,currentDriverFixture()}};QString error;
        QVERIFY2(t008::validateCurrentDriver(driver,false,error),qPrintable(error));
        FirmwareImage boot;boot.binary=true;boot.segments={{0x5000,marker_fixture::boot()}};
        FlashProfile p;p.flow="boot";p.bootHasB=false;p.resetWaitMs=0;p.verifyRoutine=verify;p.dependencyRoutine=dependency;
        p.negativeResponseChecks["driverVerify"]=true;p.negativeResponseChecks["appVerify"]=true;
        const auto saved=p.toJson();
        for(int round=0;round<2;++round){
            ContractWire wire;wire.verifyRid=be16(verify);wire.dependencyRid=be16(dependency);
            UdsSession session(wire,{20,20,1000,0});FlashJob job(session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished);
            QVERIFY2(job.start({},driver,boot,error),qPrintable(error));QVERIFY(waitForTest([&]{return done.size()==1;},1500));
            QVERIFY2(done[0][0].toBool(),qPrintable(done[0][1].toString()));
            QVERIFY(wire.requests.contains(QByteArray::fromHex("3101")+be16(verify)+be32(0x5000)+be32(0xf000)+be32(0)));
            QVERIFY(wire.requests.contains(QByteArray::fromHex("3101")+be16(dependency)));QCOMPARE(p.toJson(),saved);
        }
    }
    void savedRoutinesRemainEditableInExistingMenu(){
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;
        FlashProfile p;QString error;QVERIFY(FlashProfile::fromJson(s.downloadProfile,p,error));p.verifyRoutine=0xff01;p.dependencyRoutine=0xff02;s.downloadProfile=p.toJson();
        p.flow="boot";p.stepEnabled["pre1003"]=false;s.downloadProfile=p.toJson();
        host::ChannelViewModel vm(s);host::ChannelPage page(&vm);bool saved=false;
        QTimer::singleShot(0,&page,[&]{
            auto *d=page.findChild<QDialog*>("downloadSettingsDialog");QVERIFY(d);
            auto *verify=d->findChild<QLineEdit*>("verifyRoutine"),*dependency=d->findChild<QLineEdit*>("dependencyRoutine");
            QVERIFY(verify&&dependency);QVERIFY(!verify->isReadOnly()&&verify->isEnabled());QVERIFY(!dependency->isReadOnly()&&dependency->isEnabled());
            QVERIFY(!d->findChild<QCheckBox*>("enable_pre1003")->isChecked());
            verify->setText("DD02");dependency->setText("FF01");
            d->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();saved=d->result()==QDialog::Accepted;if(!saved)d->reject();
        });page.findChild<QPushButton*>("downloadSettings")->click();QVERIFY(saved);
        QVERIFY(FlashProfile::fromJson(vm.settings().downloadProfile,p,error));QCOMPARE(p.verifyRoutine,quint16(0xdd02));QCOMPARE(p.dependencyRoutine,quint16(0xff01));
        QVERIFY(!p.enabled("pre1003"));
    }
    void identityObservationHonorsCheckboxAndNegativeCheck(){
        for(bool enabled:{false,true}){
            FlashProfile p;p.flow="boot";p.bootHasB=false;p.resetWaitMs=0;p.identityDid=0xf189;
            p.stepEnabled["identity"]=enabled;p.negativeResponseChecks["identity"]=true;
            FirmwareImage boot;boot.binary=true;boot.segments={{0x5000,linked(0x5000,4096,'B')}};
            ContractWire wire;wire.rejectIdentity=true;UdsSession session(wire,{20,20,1000,0});
            FlashJob job(session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished);QString error;
            QVERIFY2(job.start({}, {},boot,error),qPrintable(error));QVERIFY(waitForTest([&]{return done.size()==1;},1500));
            QCOMPARE(wire.requests.contains(QByteArray::fromHex("22f189")),enabled);
            QVERIFY(!done[0][0].toBool()); // Disabled checks keep the existing incomplete-result semantics.
            QVERIFY2(done[0][1].toString().contains(enabled?QString("NRC"):QString::fromUtf8("\u672a\u5b8c\u5168\u786e\u8ba4")),qPrintable(done[0][1].toString()));
        }
    }
    void plotBackfillWindowPreservesNewestFramesAndClearOrigin(){
        host::SignalTransmitViewModel vm(host::signal::Bus::Can);qint64 observed=0;
        connect(&vm,&host::SignalTransmitViewModel::framesObserved,&vm,[&](const host::FrameBatch &batch){observed+=batch.size();});
        for(int i=0;i<30000;++i){host::FrameRecord f;f.captureUs=100000+i*100;f.payload=be32(i);vm.observeFrames({f});}
        const auto history=vm.traceHistory();QCOMPARE(observed,qint64(30000));QCOMPARE(history.size(),10000);
        for(int i=0;i<history.size();++i){QCOMPARE(history[i].payload,be32(20000+i));QCOMPARE(history[i].timeUs,qint64((20000+i)*100));}
        vm.clearTrace();QVERIFY(vm.traceHistory().isEmpty());host::FrameRecord next;next.captureUs=9000000;vm.observeFrames({next});QCOMPARE(vm.traceHistory().first().timeUs,qint64(0));
    }
    void configuredHexDestinationIsIndependentOfPackageRole_data(){
        QTest::addColumn<quint32>("role");
        for(const auto kind:{ROM_MARKER_DRIVER,ROM_MARKER_BOOT,ROM_MARKER_CAL,ROM_MARKER_APP})
            QTest::newRow(qPrintable(QString::number(kind)))<<quint32(kind);
    }
    void configuredHexDestinationIsIndependentOfPackageRole(){
        QFETCH(quint32,role);
        const auto bytes=role==ROM_MARKER_DRIVER?marker_fixture::driver():
            role==ROM_MARKER_BOOT?marker_fixture::boot():
            role==ROM_MARKER_CAL?marker_fixture::calib():marker_fixture::app();
        FirmwareImage image;
        image.binary=false;
        image.segments={{0x12340000,bytes}};
        QVector<Segment> primary,alternate;
        QString error;
        QVERIFY2(FirmwareImage::planSlots(image,0x9abc0011,0,false,0xf015,primary,alternate,error),
                 qPrintable(error));
        QCOMPARE(primary.first().address,quint32(0x9abc0011));
        QCOMPARE(primary.first().data,bytes);
        QVERIFY(alternate.isEmpty());
        QCOMPARE(image.segments.first().address,quint32(0x12340000));
    }
    void actualLengthsAndContinuousHex(){
        QString error;QVector<Segment> a,b;FirmwareImage image;image.binary=true;
        image.segments={{0x15000,QByteArray(8192,'A')}};
        QVERIFY(FirmwareImage::planSlots(image,0x15000,0,false,0x57000,a,b,error));QCOMPARE(a[0].data.size(),8192);
        image.segments[0].data=nativeApp(0,'A')+nativeApp(1,'B');
        QVERIFY(FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error));QCOMPARE(a[0].data.size(),8192);QCOMPARE(b[0].data.size(),8192);QCOMPARE(b[0].data,nativeApp(1,'B'));
        image.segments[0].data.chop(1);QVERIFY(!FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error));
        image.binary=false;image.segments={{0x15000,QByteArray(4096,'A')},{0x16000,QByteArray(4096,'a')},{0x49000,QByteArray(4096,'B')}};
        QVERIFY(FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error));QCOMPARE(a.size(),1);QCOMPARE(a[0].data.size(),8192);QCOMPARE(b[0].data.size(),4096);
        image.segments[1].address=0x17000;QVERIFY(!FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error));
        image.segments={{0x16000,QByteArray(4096,'A')}};
        QVERIFY2(FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error),qPrintable(error));
        QCOMPARE(a.first().address,quint32(0x15000));
        image.segments={{0x15000,QByteArray(0x58000,'A')}};QVERIFY(FirmwareImage::planSlots(image,0x15000,0,false,0x57000,a,b,error));
    }
    void bAddressDoesNotImplyDualBin(){
        FirmwareImage image;image.binary=true;QString error;QVector<Segment> a,b;
        image.segments={{0x15000,nativeApp(0,'A')}};
        QVERIFY(FirmwareImage::planSlots(image,0x15000,0x49000,true,0x33000,a,b,error));QCOMPARE(a[0].data,nativeApp(0,'A'));QVERIFY(b.isEmpty());
        image.segments={{0x5000,linked(0x5000,8192,'A')}};
        QVERIFY(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,a,b,error));QCOMPARE(a[0].data.size(),8192);QVERIFY(b.isEmpty());
        image.segments={{0x5000,QByteArray(8192,'A')}};
        QVERIFY(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,a,b,error));QCOMPARE(a[0].data,image.segments[0].data);QVERIFY(b.isEmpty());
        image.segments={{0x5000,linked(0x5000,8192,'A')+linked(0x6d000,8192,'B')}};
        QVERIFY(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,a,b,error));QCOMPARE(a[0].data.size(),8192);QCOMPARE(b[0].data.size(),8192);
    }
    void compilerNativeBinKeepsActualLength(){
        const auto path=qEnvironmentVariable("DOWNLOAD_CONTRACT_APP_BIN");
        if(path.isEmpty())QSKIP("Set DOWNLOAD_CONTRACT_APP_BIN for read-only validation of an actual compiler artifact");
        QString error;FirmwareImage image;QVector<Segment> a,b;t008::Plan plan;
        QVERIFY2(FirmwareImage::loadTarget(path,0x15000,0,false,0x57000,image,error),qPrintable(error));
        QVERIFY2(FirmwareImage::planSlots(image,0x15000,0,false,0x57000,a,b,error),qPrintable(error));
        FirmwareImage selected;selected.binary=true;selected.segments=a;
        QVERIFY2(t008::completeApplication(selected,0x15000,0x57000,false,0,plan,error,true),qPrintable(error));
        QFile original(path);QVERIFY(original.open(QIODevice::ReadOnly));const auto bytes=original.readAll();
        QCOMPARE(a.size(),1);QCOMPARE(a[0].data,bytes);QCOMPARE(plan.application[0].data,bytes);QVERIFY(bytes.size()<0x57000);
    }
    void compilerBootBinsUseConfiguredDestinations(){
        const auto root=qEnvironmentVariable("DOWNLOAD_CONTRACT_BOOT_ROOT");
        if(root.isEmpty())QSKIP("Set DOWNLOAD_CONTRACT_BOOT_ROOT for native Boot A/B validation");
        auto read=[&](const QString &name){QFile file(root+"/"+name);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();};
        const auto a=read("boot-a.bin"),b=read("boot-b.bin"),ab=read("boot-ab.bin");
        QCOMPARE(a.size(),0xf000);QCOMPARE(b.size(),0xf000);QCOMPARE(ab,a+b);
        FirmwareImage image;image.binary=true;QString error;QVector<Segment> primary,alternate;
        image.segments={{0x5000,a}};
        QVERIFY2(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary[0].data,a);QVERIFY(alternate.isEmpty());
        image.segments[0].data=ab;
        QVERIFY2(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary[0].data,a);QCOMPARE(alternate[0].data,b);QCOMPARE(alternate[0].address,quint32(0x6d000));
        image.segments[0].data=b+a;
        QVERIFY2(FirmwareImage::planSlots(image,0x5000,0x6d000,true,0xf000,primary,alternate,error),
                 qPrintable(error));
        QCOMPARE(primary.first().data,b);
        QCOMPARE(alternate.first().data,a);
    }
    void originalRomLoopAndOneFinalDependency(){
        FlashProfile p;p.flow="boot";p.resetWaitMs=0;p.bootEraseLength=0xf000;p.bootHasB=true;p.bootBBase=0x6d000;
        p.applicationEraseBase=0x15000;p.applicationEraseLength=0x57000;p.applicationHasB=false;
        FirmwareImage boot;boot.binary=true;boot.segments={{0x5000,marker_fixture::boot()+marker_fixture::boot(0x6d000)}};
        FirmwareImage app;app.binary=true;app.segments={{0x15000,marker_fixture::app()}};
        FirmwareImage driver;driver.segments={{0x20001400,marker_fixture::driver()}};
        FirmwareImage cal;const auto page=marker_fixture::calib();cal.segments={{0x7e000,page}};
        ContractWire wire;UdsSession session(wire,{20,20,1000,0});FlashJob job(session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished);QString error;
        QVERIFY2(job.start(app,driver,boot,cal,error),qPrintable(error));QVERIFY(waitForTest([&]{return done.size()==1;},3000));QVERIFY2(done[0][0].toBool(),qPrintable(done[0][1].toString()));
        QList<QByteArray> control;for(const auto &r:wire.requests)if(quint8(r[0])!=0x36)control.append(r);
        QList<QByteArray> loop;for(const auto &r:control)if(quint8(r[0])==0x34||quint8(r[0])==0x37||r.startsWith(QByteArray::fromHex("3101")))loop.append(r);
        const QList<QByteArray> expected={QByteArray::fromHex("3400442000140000000900"),QByteArray::fromHex("37"),QByteArray::fromHex("3101dd02200014000000090000000000"),
            QByteArray::fromHex("3101ff0044000050000000f000"),QByteArray::fromHex("340044000050000000f000"),QByteArray::fromHex("37"),QByteArray::fromHex("3101dd02000050000000f00000000000"),
            QByteArray::fromHex("3101ff00440007e00000001000"),QByteArray::fromHex("3400440007e00000001000"),QByteArray::fromHex("37"),QByteArray::fromHex("3101dd020007e0000000100000000000"),
            QByteArray::fromHex("3101ff00440001500000057000"),QByteArray::fromHex("3400440001500000003000"),QByteArray::fromHex("37"),QByteArray::fromHex("3101dd02000150000000300000000000"),QByteArray::fromHex("3101ff01")};
        QCOMPARE(loop,expected);QCOMPARE(wire.written[0x5000],marker_fixture::boot());QCOMPARE(wire.written[0x15000],marker_fixture::app());QCOMPARE(wire.written[0x7e000],page);
        for(const auto &r:wire.requests)QVERIFY(!r.startsWith(QByteArray::fromHex("3101ff02")));
    }
    void ecuMustActuallyAcknowledgeSecurity(){
        FlashProfile p;p.flow="boot";p.resetWaitMs=0;p.applicationEraseBase=0x15000;p.applicationEraseLength=0x57000;p.negativeResponseChecks["appVerify"]=true;
        FirmwareImage app;app.binary=true;app.segments={{0x15000,QByteArray(4096,'A')}};
        ContractWire wire;wire.rejectSecurity=true;UdsSession session(wire,{20,20,1000,0});FlashJob job(session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished);QString error;
        QVERIFY(job.start(app,{},error));QVERIFY(waitForTest([&]{return done.size()==1;},1500));QVERIFY(!done[0][0].toBool());QVERIFY(!wire.requests.contains(QByteArray::fromHex("3101ff01")));QVERIFY(!wire.requests.contains(QByteArray::fromHex("1101")));
    }
    void thirtyOriginalCheckboxRulesAndNoProtocolSelector(){
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;host::ChannelViewModel vm(s);host::ChannelPage page(&vm);bool checked=false;
        QTimer::singleShot(0,&page,[&]{auto d=page.findChild<QDialog*>("downloadSettingsDialog");QVERIFY(d);struct Close{QDialog *d;~Close(){d->reject();}}close{d};QVERIFY(!d->findChild<QComboBox*>("downloadTarget"));QCOMPARE(downloadSteps().size(),30);
            for(const auto &step:downloadSteps()){const QString id=step.id;auto enable=d->findChild<QCheckBox*>("enable_"+id),negative=d->findChild<QCheckBox*>("negative_"+id),timeout=d->findChild<QCheckBox*>("timeout_"+id);QVERIFY(enable&&negative&&timeout);QVERIFY(enable->isEnabled());QVERIFY(enable->isChecked());QCOMPARE(negative->isEnabled(),!requiresNegativeResponseCheck(id));QCOMPARE(timeout->isEnabled(),!suppressesPositiveResponse(id)&&!fixedUncheckedTimeout(id));}
            for(const auto id:{"app34","app36","app37","appVerify"})QVERIFY(d->findChild<QLabel*>("step_"+QString(id))->text().contains(QString::fromUtf8("\xC2\xB7 ")));
            checked=true;
        });page.findChild<QPushButton*>("downloadSettings")->click();QVERIFY(checked);
    }
    void singleFrameEventsAreBatchedWithoutLossAndClearStaysClear(){
        auto s=host::ChannelSettings::defaults(communication::Bus::Can);s.simulation=true;host::ChannelViewModel vm(s);
        auto source=vm.findChild<host::ChannelModel*>();QVERIFY(source);QSignalSpy recorded(vm.frames(),&host::FrameTableModel::recorded);
        for(int i=0;i<20000;++i){host::FrameRecord frame;frame.captureUs=i*100;frame.channel="CAN1";frame.direction="Rx";frame.typed=true;frame.id=0x715;frame.payload=be32(i);source->framesReceived({frame});}
        QCOMPARE(vm.frames()->historyCount(),qint64(0));
        QTRY_COMPARE(vm.frames()->historyCount(),qint64(20000));QCOMPARE(recorded.size(),1);
        QCOMPARE(vm.frames()->history().first().payload,be32(0));QCOMPARE(vm.frames()->history().last().payload,be32(19999));QCOMPARE(vm.frames()->rowCount(),host::FrameTableModel::Capacity);
        host::FrameRecord next;next.captureUs=2000000;next.channel="CAN1";next.direction="Rx";source->framesReceived({next});
        vm.flushMonitorFrames();QCOMPARE(vm.frames()->historyCount(),qint64(20001)); // Export/pause can take an exact snapshot.
        source->framesReceived({next});
        vm.frames()->clear();QTest::qWait(25);QCOMPARE(vm.frames()->historyCount(),qint64(0));
        source->framesReceived({next});QTRY_COMPARE(vm.frames()->historyCount(),qint64(1));QCOMPARE(vm.frames()->history().first().relativeSeconds,0.0);
    }
};
QTEST_MAIN(DownloadFlowContract)
#include "test_download_flow_contract.moc"
