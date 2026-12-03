#include <QtTest>
#include <QMessageBox>
#include "TestEventWait.h"
#include "infrastructure/SettingsStore.h"
#include <algorithm>
#include <QApplication>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QPushButton>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QGroupBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QSpinBox>
#include "views/MainWindow.h"
#include "views/ChannelHardwareEditor.h"
#include "protocol/PluginKey.h"
#include "protocol/SimulatedLinEcu.h"
#include "protocol/LinTransport.h"
#include "localization/Language.h"
#include "views/MainWindowDefaults.h"
using namespace boot;
using namespace host;
static QByteArray hex(const char *s){return QByteArray::fromHex(s);}
struct WireBench {
    SimulatedLinEcu ecu;LinTransport transport;UdsSession session;
    explicit WireBench(FlashProfile profile):
        ecu(1,profile),transport(1,1,100,[this](quint8 id,const QByteArray &bytes,QString &error){
            if(!ecu.write(id,bytes,error))return false;
            if(id==0x3c){
                // Exercise the exact confirmation-driven path used by online PLIN.
                const auto copy=bytes;
                QTimer::singleShot(0,&transport,[this,copy]{transport.confirmTransmitted(copy,true);});
            }else{const auto f=ecu.takeResponseFrame();if(!f.isEmpty())transport.receiveFrame(id,f);}
            return true;
        }),session(transport,{60,5500,6000,0}){
        transport.requireTransmitConfirmation(true);
        QObject::connect(&transport,&DiagnosticTransport::cancelled,&transport,[this]{ecu.clearWire();});
    }
};
class DownloadRevisionTest : public QObject {
    Q_OBJECT
    QTemporaryDir temp;
    static FlashProfile profile(const QString &flow,bool checked=false){
        FlashProfile p;p.applicationEraseBase=0x10000;p.flow=flow;p.resetWaitMs=1;
        for(const auto &step:downloadSteps()){
            p.negativeResponseChecks[step.id]=checked;
            p.timeoutChecks[step.id]=checked;
        }
        return p;
    }
    static FirmwareImage image(quint32 address,int n){
        if(address==0xff00)address=0x10000;if(address<0x10000000)n=(n+4095)&~4095;
        FirmwareImage result;result.segments.append({address,QByteArray(n,char(0x5a))});result.size=n;return result;
    }
private slots:
    void bootSelectionChecksExtendedSession_data(){
        QTest::addColumn<bool>("lin");QTest::addColumn<bool>("loadedBoot");
        for(bool lin:{false,true})for(bool boot:{false,true})QTest::newRow(qPrintable(QString("%1-%2").arg(lin).arg(boot)))<<lin<<boot;
    }
    void bootSelectionChecksExtendedSession(){
        QFETCH(bool,lin);QFETCH(bool,loadedBoot);
        auto settings=ChannelSettings::defaults(lin?communication::Bus::Lin:communication::Bus::Can);
        settings.softwareId=lin?"LIN01":"CAN01";
        auto enabled=settings.downloadProfile.value("stepEnabled").toObject();enabled["pre1003"]=false;
        settings.downloadProfile["stepEnabled"]=enabled;settings.downloadProfile["flow"]=loadedBoot?"boot":"app";
        QString error;ChannelSettings loaded;auto saved=settings.toJson();saved["downloadProfile"]=settings.downloadProfile;
        QVERIFY2(ChannelSettings::fromJson(saved,loaded,error),qPrintable(error));
        ChannelViewModel vm(loaded);
        auto *model=vm.findChild<ChannelModel*>();QVERIFY(model);
        QSignalSpy ready(model,&ChannelModel::ready);
        QTRY_VERIFY_WITH_TIMEOUT(!ready.isEmpty(),5000);
        ChannelPage page(&vm);QStringList errors;bool inspected=false;
        QTimer::singleShot(0,&page,[&]{auto d=page.findChild<QDialog*>("downloadSettingsDialog");
            if(!d){errors<<"missing dialog";return;}auto flow=d->findChild<QComboBox*>("downloadFlow");auto check=d->findChild<QCheckBox*>("enable_pre1003");
            if(!flow||!check){errors<<"missing controls";d->reject();return;}
            if(loadedBoot&&check->isChecked())errors<<"saved unchecked boot option changed";
            if(!loadedBoot){if(check->isChecked())errors<<"app changed";flow->setCurrentIndex(flow->findData("boot"));}
            if(!loadedBoot&&!check->isChecked())errors<<"boot selection did not check";
            check->setChecked(false);if(check->isChecked())errors<<"manual uncheck blocked";
            flow->setCurrentIndex(flow->findData("app"));flow->setCurrentIndex(flow->findData("boot"));
            if(!check->isChecked())errors<<"reselection did not check";inspected=true;d->reject();});
        QTimer::singleShot(10000,&page,[&]{if(auto d=page.findChild<QDialog*>("downloadSettingsDialog"))d->reject();});
        auto button=page.findChild<QPushButton*>("downloadSettings");QVERIFY(button);button->click();QVERIFY(inspected);QVERIFY2(errors.isEmpty(),qPrintable(errors.join(", ")));
    }
    void fixedFeedbackPolicy(){
        ChannelSettings constructed;QVERIFY(constructed.downloadProfile["negativeResponseChecks"].toObject()["app36"].toBool());
        QVERIFY(!constructed.downloadProfile["timeoutChecks"].toObject()["bootSeed"].toBool());
        for(const auto target:{QString("generic"),QString(boot::t008::Target)}){
            FlashProfile p;p.target=target;p.flow="app";if(p.isT008()){p.simulationOnly=false;p.keyProvider="external-generatekeyex";p.keyLibrary="fixture.dll";}
            for(const auto id:{"pre2701","pre2702","bootSeed","bootKey","driver34","app34"})p.timeoutChecks[id]=true;
            for(const auto id:{"pre2701","bootSeed","driver34","driver36","driver37","app34","app36","app37"})p.negativeResponseChecks[id]=false;
            for(const auto id:{"pre2701","pre2702","bootSeed","bootKey","driver34","app34"})QVERIFY(!p.checksTimeout(id));
            for(const auto id:{"pre2701","bootSeed","driver34","driver36","driver37","app34","app36","app37"})QVERIFY(p.checksNegativeResponse(id));
            QString error;FlashProfile restored;QVERIFY2(FlashProfile::fromJson(p.toJson(),restored,error),qPrintable(error));
            for(const auto id:{"pre2701","pre2702","bootSeed","bootKey","driver34","app34"}){QVERIFY(!restored.checksTimeout(id));QVERIFY(!restored.toJson()["timeoutChecks"].toObject()[id].toBool());}
            for(const auto id:{"pre2701","bootSeed","driver34","driver36","driver37","app34","app36","app37"}){QVERIFY(restored.checksNegativeResponse(id));QVERIFY(restored.toJson()["negativeResponseChecks"].toObject()[id].toBool());}
            p.negativeResponseChecks["pre2702"]=false;p.negativeResponseChecks["bootKey"]=false;QVERIFY(!p.checksNegativeResponse("pre2702"));QVERIFY(!p.checksNegativeResponse("bootKey"));
        }
        for(const auto bus:{communication::Bus::Can,communication::Bus::Lin}){
            auto s=ChannelSettings::defaults(bus);auto n=s.downloadProfile["negativeResponseChecks"].toObject(),t=s.downloadProfile["timeoutChecks"].toObject();
            n["app36"]=false;t["bootSeed"]=true;s.downloadProfile["negativeResponseChecks"]=n;s.downloadProfile["timeoutChecks"]=t;
            QString error;QTemporaryDir dir;QVERIFY(dir.isValid());SettingsStore store(dir.filePath("channels.json"));QVERIFY2(store.save({s},error),qPrintable(error));
            QVector<ChannelSettings> loaded;QVERIFY2(store.load(loaded,error),qPrintable(error));QCOMPARE(loaded.size(),1);
            QVERIFY(loaded[0].downloadProfile["negativeResponseChecks"].toObject()["app36"].toBool());
            QVERIFY(!loaded[0].downloadProfile["timeoutChecks"].toObject()["bootSeed"].toBool());
        }
    }
    void fixedFeedbackDialog_data(){QTest::addColumn<bool>("lin");QTest::newRow("CAN")<<false;QTest::newRow("LIN")<<true;}
    void fixedFeedbackDialog(){
        QFETCH(bool,lin);auto s=ChannelSettings::defaults(lin?communication::Bus::Lin:communication::Bus::Can);ChannelViewModel vm(s);ChannelPage page(&vm);
        bool inspected=false,sawDialog=false,sawVisible=false,guardFired=false;QStringList errors;QTimer poll;poll.setInterval(25);
        connect(&poll,&QTimer::timeout,&page,[&]{auto d=page.findChild<QDialog*>("downloadSettingsDialog");if(!d)return;sawDialog=true;if(!d->isVisible())return;sawVisible=true;
            if(!d->findChild<QCheckBox*>("timeout_app34"))return;inspected=true;
            for(const auto id:{"pre2701","bootSeed","driver34","driver36","driver37","app34","app36","app37"}){auto c=d->findChild<QCheckBox*>(QString("negative_")+id);if(!c||!c->isChecked()||c->isEnabled())errors<<QString("negative_%1").arg(id);}
            for(const auto id:{"pre2702","bootKey"}){auto c=d->findChild<QCheckBox*>(QString("negative_")+id);if(!c||!c->isChecked()||!c->isEnabled())errors<<QString("negative_%1").arg(id);}
            for(const auto id:{"pre2701","pre2702","bootSeed","bootKey","driver34","app34"}){auto c=d->findChild<QCheckBox*>(QString("timeout_")+id);if(!c||c->isChecked()||c->isEnabled())errors<<QString("timeout_%1").arg(id);}
            poll.stop();d->reject();});
        QTimer::singleShot(15000,&page,[&]{guardFired=true;if(auto d=qobject_cast<QDialog*>(QApplication::activeModalWidget()))d->reject();});poll.start();
        page.findChild<QPushButton*>("downloadSettings")->click();
        QVERIFY2(inspected,qPrintable(QString("dialog=%1 visible=%2 guard=%3").arg(sawDialog).arg(sawVisible).arg(guardFired)));
        QVERIFY2(errors.isEmpty(),qPrintable(errors.join(", ")));
    }
    void initTestCase(){
        Q_INIT_RESOURCE(resources);
        QFile theme(":/theme.qss");QVERIFY(theme.open(QIODevice::ReadOnly));
        qApp->setStyleSheet(QString::fromUtf8(theme.readAll()));
    }
    void downloadButtonReadiness_data(){
        QTest::addColumn<bool>("lin");QTest::addColumn<bool>("connectFirst");
        QTest::newRow("LIN connect then import")<<true<<true;
        QTest::newRow("LIN import then connect")<<true<<false;
        QTest::newRow("CAN connect then import")<<false<<true;
        QTest::newRow("CAN import then connect")<<false<<false;
    }
    void downloadButtonReadiness(){
        QFETCH(bool,lin);QFETCH(bool,connectFirst);
        auto settings=ChannelSettings::defaults(lin?communication::Bus::Lin:communication::Bus::Can);
        settings.simulation=true;settings.applicationLength="00001000";settings.downloadProfile["resetWaitMs"]=1;
        settings.downloadProfile["target"]="generic"; // This readiness fixture is an opaque single image.
        settings.linSlotMs=1;
        ChannelViewModel vm(settings);ChannelPage page(&vm);
        int confirmations=0;QTimer confirm;
        connect(&confirm,&QTimer::timeout,&page,[&]{
            auto *dialog=qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if(dialog&&dialog->text()==QStringLiteral("无法识别包，以单包下载？")){
                ++confirmations;dialog->done(QMessageBox::Ok);
            }
        });confirm.start(10);
        auto button=page.findChild<QPushButton*>("startButton");
        auto hint=page.findChild<QLabel*>("downloadStartHint");QVERIFY(button);QVERIFY(hint);
        QTRY_VERIFY(vm.canConnect());QVERIFY(!button->isEnabled());QVERIFY(!hint->isHidden());
        QCOMPARE(hint->text(),QString("请先连接软件通道"));
        auto connectChannel=[&]{vm.toggleConnection();QTRY_VERIFY(vm.connected()&&!vm.pending());};
        if(connectFirst)connectChannel();
        const auto app=temp.filePath(QString("readiness-%1-%2.bin").arg(lin).arg(connectFirst));
        QFile file(app);QVERIFY(file.open(QIODevice::WriteOnly));file.write(QByteArray(4096,1));file.close();
        QVERIFY(vm.chooseImage(false,app));
        if(!connectFirst)connectChannel();
        QVERIFY(!button->isEnabled());QCOMPARE(hint->text(),QString("此配置需要有效的 Flash Driver 镜像"));
        auto next=vm.settings();next.flashRequired=false;QVERIFY(vm.setSettings(next));
        QVERIFY(!button->isEnabled());QVERIFY(!hint->isHidden());
        next.flashRequired=true;QVERIFY(vm.setSettings(next));QVERIFY(!button->isEnabled());
        QVERIFY(vm.chooseImage(true,app));QVERIFY(button->isEnabled());QVERIFY(hint->isHidden());
        QSignalSpy requested(vm.findChild<ChannelModel*>(),&ChannelModel::previewRequested);
        button->click();QCOMPARE(requested.count(),1);QVERIFY(!button->isEnabled());
        QVERIFY(waitForTest([&]{return vm.taskState()==TaskState::Completed;},15000));
        QCOMPARE(confirmations,1);
        QTRY_VERIFY(button->isEnabled());QVERIFY(hint->isHidden());
        auto model=vm.findChild<ChannelModel*>();
        model->taskChanged(TaskState::Running,0,"busy");QVERIFY(!button->isEnabled());QVERIFY(!hint->isHidden());
        model->taskChanged(TaskState::Completed,100,"done");QVERIFY(button->isEnabled());
        vm.toggleConnection();QTRY_VERIFY(!vm.connected()&&!vm.pending());QVERIFY(!button->isEnabled());
        QCOMPARE(hint->text(),QString("请先连接软件通道"));
    }
    void onlineDependenciesRejectBeforeWorker(){
        auto settings=ChannelSettings::defaults(communication::Bus::Lin);
        const auto app=temp.filePath("online-preflight.bin");QFile file(app);
        QVERIFY(file.open(QIODevice::WriteOnly));file.write("image");file.close();
        settings.applicationPath=app;settings.flashPath=app;
        ChannelViewModel vm(settings);ChannelPage page(&vm);
        auto model=vm.findChild<ChannelModel*>();QVERIFY(model);
        QSignalSpy ready(model,&ChannelModel::ready);QTRY_VERIFY(!ready.isEmpty());
        // Inject ViewModel state only. No real channel is opened and no request
        // may reach the worker while online dependencies are missing.
        model->stateChanged(communication::ConnectionState::Connected,{});
        model->healthChanged(communication::Health::Ready,{});
        auto button=page.findChild<QPushButton*>("startButton");
        auto hint=page.findChild<QLabel*>("downloadStartHint");QVERIFY(button);QVERIFY(hint);
        QSignalSpy requested(model,&ChannelModel::previewRequested);
        QVERIFY(button->isEnabled());QVERIFY(hint->isHidden());
        auto task=page.findChild<QLabel*>("taskText");QVERIFY(task);
        auto next=vm.settings();next.downloadProfile["keyLibrary"]=temp.filePath("missing.dll");
        QVERIFY(vm.setSettings(next));QVERIFY(!vm.downloadStartBlocked());
        button->click();QCOMPARE(requested.count(),0);QVERIFY(!vm.pending());
        QCOMPARE(vm.error(),hint->text());QCOMPARE(vm.taskState(),TaskState::Idle);
        QCOMPARE(task->text(),QString("27 dll未加载"));QVERIFY(vm.downloadStartBlocked());
        QVERIFY(task->property("downloadStartBlocked").toBool());
        QCOMPARE(task->palette().color(QPalette::WindowText),QColor("#dc2626"));
        page.resize(1200,700);page.setAttribute(Qt::WA_DontShowOnScreen);page.show();
        QDir().mkpath("artifacts");QVERIFY(page.grab().save("artifacts/download-dll-missing.png"));
        Language::instance().setCode("en");QCOMPARE(Language::text("27 dll未加载"),QString("27 DLL not loaded"));
        Language::instance().setCode("zh_CN");
        next.downloadProfile["keyLibrary"]=temp.filePath("another-missing.dll");
        QVERIFY(vm.setSettings(next));QVERIFY(!vm.downloadStartBlocked());QCOMPARE(task->text(),QString("等待开始"));
        QVERIFY(button->isEnabled());QVERIFY(hint->text().contains("27 DLL"));
        button->click();QCOMPARE(requested.count(),0);QVERIFY(vm.error().contains("27 DLL"));
        // An existing directory is not a valid DLL file.
        next.downloadProfile["keyLibrary"]=temp.path();QVERIFY(vm.setSettings(next));
        button->click();QCOMPARE(requested.count(),0);QVERIFY(vm.error().contains("27 DLL"));
        next.downloadProfile["keyLibrary"]=app;QVERIFY(vm.setSettings(next));
        if(!QFileInfo::exists(QCoreApplication::applicationDirPath()+"/seedkey/SeedkeyBridge32.exe")){
            QVERIFY(button->isEnabled());QVERIFY(hint->text().contains("SeedkeyBridge32.exe"));
            button->click();QCOMPARE(requested.count(),0);QVERIFY(vm.error().contains("SeedkeyBridge32.exe"));
        }
        model->healthChanged(communication::Health::Removed,{});QVERIFY(!button->isEnabled());
        QCOMPARE(hint->text(),QString("硬件通道状态异常"));
    }
    void onlineWithoutDllStarts_data(){
        QTest::addColumn<QString>("provider");
        QTest::newRow("new-default")<<QString("seed-as-key");
        QTest::newRow("old-external-empty-path")<<QString("external-generatekeyex");
    }
    void onlineWithoutDllStarts(){
        QFETCH(QString,provider);
        auto settings=ChannelSettings::defaults(communication::Bus::Lin);
        settings.downloadProfile["keyProvider"]=provider;settings.downloadProfile["keyLibrary"]="  ";
        const auto app=temp.filePath("online-echo.bin");QFile file(app);
        QVERIFY(file.open(QIODevice::WriteOnly));file.write("image");file.close();
        settings.applicationPath=app;settings.flashPath=app;
        ChannelViewModel vm(settings);ChannelPage page(&vm);auto model=vm.findChild<ChannelModel*>();
        QSignalSpy ready(model,&ChannelModel::ready);QTRY_VERIFY(!ready.isEmpty());
        // Observe the online command without opening or writing a physical port.
        QVERIFY(QObject::disconnect(model,&ChannelModel::previewRequested,nullptr,nullptr));
        QSignalSpy requested(model,&ChannelModel::previewRequested);
        model->stateChanged(communication::ConnectionState::Connected,{});
        model->healthChanged(communication::Health::Ready,{});
        auto button=page.findChild<QPushButton*>("startButton");QVERIFY(button->isEnabled());
        QVERIFY(vm.startHint().isEmpty());button->click();QCOMPARE(requested.count(),1);
        QVERIFY(vm.pending());QVERIFY(vm.error().isEmpty());QVERIFY(!vm.downloadStartBlocked());
        QVERIFY(!page.findChild<QLabel*>("taskText")->property("downloadStartBlocked").toBool());
    }
    void keyProviderSelection(){
        QString error;const auto seed=hex("0080ff12345678");
        for(const auto provider:{"seed-as-key","external-generatekeyex"}){
            FlashProfile p;p.keyProvider=provider;p.keyLibrary="  ";p.simulationOnly=false;
            auto key=makeDownloadKeyProvider(p,false);QCOMPARE(key->calculate(1,seed,error),seed);
            QVERIFY(error.isEmpty());QCOMPARE(p.keyProvider,QString("seed-as-key"));
        }
        FlashProfile p;p.keyLibrary="missing.dll";
        auto external=makeDownloadKeyProvider(p,false);
        QVERIFY(external->calculate(1,seed,error).isEmpty());QVERIFY(!error.isEmpty());
        QCOMPARE(p.keyProvider,QString("external-generatekeyex"));
        auto simulation=makeDownloadKeyProvider(p,true);error.clear();
        QCOMPARE(simulation->calculate(0x11,hex("12345678"),error),hex("a680e2cc"));
    }
#ifdef TEST_SEEDKEY_DLL
    void externalDllBridge(){
        const auto dll=temp.filePath(QString::fromUtf8("算法 测试.dll"));
        QVERIFY(QFile::copy(QStringLiteral(TEST_SEEDKEY_DLL),dll));
        PluginKey key(dll);QString error;
        QCOMPARE(key.calculate(1,hex("0001020380ff7f101112131415161718"),error),hex("5b5a5958dba4244b4a49484f4e4d4c43"));
        QVERIFY2(error.isEmpty(),qPrintable(error));
        PluginKey missing(temp.filePath("missing-provider.dll"));
        QVERIFY(missing.calculate(1,hex("0001020380ff7f101112131415161718"),error).isEmpty());
        QVERIFY(error.contains("LoadLibrary"));
    }
#endif
    void onlineCanPermitsDownloadWhenConnected(){
        auto settings=ChannelSettings::defaults(communication::Bus::Can);
        const auto bin=temp.filePath("online-preflight.bin");
        QFile f(bin);QVERIFY(f.open(QIODevice::WriteOnly));f.write(QByteArray(64,1));f.close();
        settings.applicationPath=bin;settings.flashPath=bin;
        ChannelViewModel vm(settings);ChannelPage page(&vm);auto model=vm.findChild<ChannelModel*>();
        QSignalSpy ready(model,&ChannelModel::ready);QTRY_VERIFY(!ready.isEmpty());
        model->stateChanged(communication::ConnectionState::Connected,{});
        model->healthChanged(communication::Health::Ready,{});
        QVERIFY(vm.canStart());
        QVERIFY(page.findChild<QPushButton*>("startButton")->isEnabled());
        QVERIFY(page.findChild<QLabel*>("downloadStartHint")->isHidden());
    }
    void appAndBootWireSequence_data(){
        QTest::addColumn<QString>("flow");QTest::addColumn<bool>("checked");
        QTest::addColumn<bool>("customLevels");
        QTest::newRow("APP unchecked")<<QString("app")<<false<<false;
        QTest::newRow("APP checked")<<QString("app")<<true<<false;
        QTest::newRow("Boot unchecked")<<QString("boot")<<false<<false;
        QTest::newRow("Boot checked")<<QString("boot")<<true<<false;
        QTest::newRow("APP custom levels")<<QString("app")<<true<<true;
        QTest::newRow("Boot custom level")<<QString("boot")<<true<<true;
    }
    void appAndBootWireSequence(){
        QFETCH(QString,flow);QFETCH(bool,checked);QFETCH(bool,customLevels);
        auto p=profile(flow,checked);p.applicationEraseBase=0x10000;p.applicationEraseLength=0x1000;if(customLevels){p.appSecurityLevel=0x03;p.securityLevel=0x21;}WireBench bench(p);
        FlashJob job(bench.session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished),events(&job,&FlashJob::stepEvent);
        QString error;const auto app=image(0xff00,32),driver=image(0x10000000,16);
        QVERIFY2(job.start(app,driver,error),qPrintable(error));QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QVERIFY2(done[0][0].toBool(),qPrintable(done[0][1].toString()));
        const auto requests=bench.ecu.requests;
        if(flow=="app"){
            QCOMPARE(requests[0],hex("1001"));QCOMPARE(requests[1],hex("1003"));QCOMPARE(requests[2],hex("27")+char(p.appSecurityLevel));
            QVERIFY(requests[3].startsWith(hex("27")+char(p.appSecurityLevel+1)));
            for(const auto request:{"1083","8582","2883f1"})QVERIFY(requests.contains(hex(request)));
        }
        else {QCOMPARE(requests[0],hex("1002"));QVERIFY(!requests.contains(hex("2701")));QVERIFY(!requests.contains(hex("220101")));}
        const int programming=requests.indexOf(hex("1002"));QVERIFY(programming>=0);
        QCOMPARE(requests[programming+1],hex("27")+char(p.securityLevel));QVERIFY(requests[programming+2].startsWith(hex("27")+char(p.securityLevel+1)));
        QCOMPARE(requests[programming+3].left(3),hex("2ef184"));QCOMPARE(requests[programming+3].size(),22);
        QCOMPARE(requests[programming+4],hex("3400441000000000000010"));
        QVERIFY(requests.contains(hex("3101ff00440001000000001000")));
        const int reset=requests.indexOf(hex("1101"));QVERIFY(reset>programming);
        QCOMPARE(requests.mid(reset),QList<QByteArray>({hex("1101"),hex("1003"),hex("14ffffff"),hex("2880f1"),hex("8581"),hex("1081"),hex("22f180")}));
        int suppressedCompletions=0;for(const auto &args:events)if(args[0].toString().contains("正响应抑制完成"))++suppressedCompletions;
        QCOMPARE(suppressedCompletions,flow=="app"?6:3);
        QCOMPARE(bench.ecu.memory(0x10000),app.segments[0].data);QCOMPARE(bench.ecu.memory(0x10000000),driver.segments[0].data);
        QJsonArray trace;for(const auto &r:requests)trace.append(QString::fromLatin1(r.toHex(' ')));
        QDir().mkpath("artifacts");QFile f("artifacts/flow-"+flow+(checked?"-checked":"-unchecked")+".json");QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QJsonDocument(QJsonObject{{"flow",flow},{"checked",checked},{"requests",trace},{"imageMatches",true},{"physicalBusUsed",false}}).toJson());
    }
    void negativeResponsePolicy_data(){
        QTest::addColumn<bool>("checked");QTest::addColumn<int>("service");QTest::addColumn<bool>("success");
        QTest::newRow("unchecked ignores NRC")<<false<<0x85<<false;
        QTest::newRow("post14 unchecked continues")<<false<<0x14<<false;
        QTest::newRow("checked stops NRC")<<true<<0x85<<false;
        QTest::newRow("seed data always required")<<false<<0x27<<false;
        QTest::newRow("block length always required")<<false<<0x34<<false;
    }
    void ignoredTransferIsNotConfirmed(){
        auto p=profile("app",false);WireBench bench(p);bench.ecu.faults.negativeService=0x36;bench.ecu.faults.negativeCode=0x22;
        FlashJob job(bench.session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished),progress(&job,&FlashJob::progress);
        QString error;QVERIFY(job.start(image(0xff00,16),{},error));QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QVERIFY(!done[0][0].toBool());QVERIFY(!progress.isEmpty());QVERIFY(progress.last()[0].toInt()<100);
    }
    void negativeResponsePolicy(){
        QFETCH(bool,checked);QFETCH(int,service);QFETCH(bool,success);
        auto p=profile("app",checked);WireBench bench(p);
        bench.ecu.faults.negativeService=service;bench.ecu.faults.negativeCode=0x22;
        FlashJob job(bench.session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished),notice(&job,&FlashJob::notice),events(&job,&FlashJob::stepEvent),progress(&job,&FlashJob::progress);
        QString error;QVERIFY(job.start(image(0xff00,16),{},error));QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QCOMPARE(done[0][0].toBool(),success);
        if(!checked&&service==0x85){QCOMPARE(notice.count(),3);QVERIFY(done[0][1].toString().contains("未完全确认"));QVERIFY(bench.ecu.requests.contains(hex("1101")));QVERIFY(progress.last()[0].toInt()<100);}
        else if(!checked&&service==0x14){QVERIFY(bench.ecu.requests.contains(hex("2880f1")));QVERIFY(progress.last()[0].toInt()<100);}
        else {QVERIFY(!bench.ecu.requests.contains(hex("1101")));QVERIFY(done[0][1].toString().contains("NRC"));}
        if(service==0x85){
            bool found=false;for(const auto &args:events)found|=args[0].toString().contains("负响应NRC(0x22)");
            QVERIFY(found);
        }
    }
    void stepEnableControlsExecution(){
        auto p=profile("app",true);p.stepEnabled=ChannelPageInitialValues::initialStepEnabled("app");
        for(const auto *id:{"pre220101","pre31010203","pre8502","fingerprint","post14","post8501","identity"})p.stepEnabled[id]=false;
        WireBench bench(p);FlashJob job(bench.session,p,std::make_unique<SimulationKey>());
        QSignalSpy done(&job,&FlashJob::finished),progress(&job,&FlashJob::progress);QString error;
        QVERIFY(job.start(image(0xff00,16),{},error));QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QVERIFY(done[0][0].toBool());QCOMPARE(done[0][1].toString(),QString("下载流程完成"));QCOMPARE(progress.last()[0].toInt(),100);
        for(const auto &request:bench.ecu.requests){
            QVERIFY(!request.startsWith(hex("22"))&&!request.startsWith(hex("2e"))&&!request.startsWith(hex("14"))&&!request.startsWith(hex("85")));
            QVERIFY(!request.startsWith(hex("31010203")));
        }
        QVERIFY(bench.ecu.requests.contains(hex("2883f1")));
    }
    void transportTimeoutIsNotIgnored(){
        auto p=profile("boot",false);WireBench bench(p);
        bool injected=false;
        connect(&bench.session,&UdsSession::trace,&bench.transport,[&](bool tx,const QByteArray &pdu){
            if(tx&&!injected&&!pdu.isEmpty()&&quint8(pdu[0])==0x36){
                injected=true;QTimer::singleShot(0,&bench.transport,[&]{emit bench.transport.failed("CAN N_As/N_Ar transmit confirmation timeout");});
            }
        });
        FlashJob job(bench.session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished),events(&job,&FlashJob::stepEvent);
        QString error;QVERIFY(job.start(image(0xff00,16),image(0x10000000,16),error));
        QVERIFY(waitForTest([&]{return done.count()==1;},6000));QVERIFY(injected);
        QVERIFY(!done[0][0].toBool());QVERIFY(done[0][1].toString().contains("N_As"));
        QVERIFY(!bench.ecu.requests.contains(hex("37")));
        bool logged=false;for(const auto &event:events)logged|=event[0].toString().contains("传输超时");QVERIFY(logged);
    }
    void pendingAndTimeout_data(){
        QTest::addColumn<bool>("checked");QTest::addColumn<bool>("drop");
        QTest::newRow("checked 78")<<true<<false;QTest::newRow("unchecked 78")<<false<<false;
        QTest::newRow("checked timeout")<<true<<true;QTest::newRow("unchecked timeout")<<false<<true;
    }
    void pendingAndTimeout(){
        QFETCH(bool,checked);QFETCH(bool,drop);
        auto p=profile("app",checked);WireBench bench(p);
        if(drop)bench.ecu.faults.dropService=0x14;
        else {bench.ecu.faults.pendingService=0x14;bench.ecu.faults.pendingCount=2;}
        FlashJob job(bench.session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished),events(&job,&FlashJob::stepEvent);
        QString error;QVERIFY(job.start(image(0xff00,16),{},error));
        QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QCOMPARE(done[0][0].toBool(),!drop);
        if(drop&&checked){QVERIFY(done[0][1].toString().contains("timeout"));QVERIFY(!bench.ecu.requests.contains(hex("2880f1")));}
        else if(drop){QVERIFY(bench.ecu.requests.contains(hex("2880f1")));}
    }

    void seedkeyRejectsInvalidInputs(){
        PluginKey key("missing-provider.dll");QString error;
        QVERIFY(key.calculate(1,QByteArray(),error).isEmpty());QVERIFY(!error.isEmpty());
    }
    void legacyOnlineDefaultsMigrate(){
        auto channel=ChannelSettings::defaults(communication::Bus::Can).toJson();
        channel["requestId"]="7E0";
        channel["responseId"]="7E8";
        auto profile=channel["downloadProfile"].toObject();
        profile["resetWaitMs"]=1000;
        QJsonObject negative,timeouts;
        for(const auto &step:downloadSteps()){
            negative[step.id]=requiresNegativeResponseCheck(QString::fromLatin1(step.id));
            timeouts[step.id]=false;
        }
        profile["negativeResponseChecks"]=negative;
        profile["timeoutChecks"]=timeouts;
        channel["downloadProfile"]=profile;
        auto custom=channel;
        custom["softwareId"]="CAN02";
        custom["downloadTxId"]="7E0";
        custom["downloadRxId"]="7E8";
        profile["resetWaitMs"]=2300;
        timeouts["post14"]=true;
        profile["timeoutChecks"]=timeouts;
        custom["downloadProfile"]=profile;
        const auto path=temp.filePath("legacy-t010-defaults.json");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QJsonDocument(QJsonObject{{"version",3},{"channels",QJsonArray{channel,custom}}}).toJson())>0);
        file.close();
        SettingsStore store(path);
        QVector<ChannelSettings> loaded;
        QString error;
        QVERIFY2(store.load(loaded,error),qPrintable(error));
        QCOMPARE(loaded.size(),2);
        QCOMPARE(loaded[0].requestId,QString("715"));
        QCOMPARE(loaded[0].responseId,QString("795"));
        QCOMPARE(loaded[0].downloadProfile["resetWaitMs"].toInt(),1500);
        QVERIFY(loaded[0].downloadProfile["negativeResponseChecks"].toObject()["reset"].toBool());
        QVERIFY(loaded[0].downloadProfile["timeoutChecks"].toObject()["post1003"].toBool());
        QCOMPARE(loaded[1].requestId,QString("7E0"));
        QCOMPARE(loaded[1].downloadTxId,QString("7E0"));
        QCOMPARE(loaded[1].downloadRxId,QString("7E8"));
        QCOMPARE(loaded[1].downloadProfile["resetWaitMs"].toInt(),2300);
        QVERIFY(loaded[1].downloadProfile["timeoutChecks"].toObject()["post14"].toBool());
        QVERIFY(!loaded[1].downloadProfile["timeoutChecks"].toObject()["post1003"].toBool());
        loaded[0].requestId="7E0";
        loaded[0].responseId="7E8";
        QVERIFY2(store.save(loaded,error),qPrintable(error));
        QVERIFY2(store.load(loaded,error),qPrintable(error));
        QCOMPARE(loaded[0].requestId,QString("7E0"));
        QCOMPARE(loaded[0].responseId,QString("7E8"));
    }
    void postResetWaitsForCanReady_data(){
        QTest::addColumn<QString>("outcome");
        for(const auto result:{"ready","not-ready","no-post-response"})QTest::newRow(result)<<QString(result);
    }
    void postResetWaitsForCanReady(){
        QFETCH(QString,outcome);
        auto settings=profile("app",true);
        settings.resetWaitMs=60;
        WireBench bench(settings);
        FlashJob job(bench.session,settings,std::make_unique<SimulationKey>());
        QElapsedTimer sinceReset;
        connect(&bench.session,&UdsSession::trace,&job,[&](bool tx,const QByteArray &pdu){
            if(!tx&&pdu.startsWith(hex("5101")))sinceReset.start();
        });
        qint64 firstPoll=-1;
        job.setCanResetReadiness([&]{
            if(firstPoll<0)firstPoll=sinceReset.elapsed();
            if(outcome=="not-ready"||sinceReset.elapsed()<settings.resetWaitMs+30)return false;
            if(outcome=="no-post-response")bench.ecu.faults.dropService=0x10;
            return true;
        },150);
        QSignalSpy done(&job,&FlashJob::finished);
        QString error;
        QVERIFY2(job.start(image(0xff00,16),{},error),qPrintable(error));
        QVERIFY(waitForTest([&]{return done.count()==1;},6000));
        QVERIFY(sinceReset.isValid());
        QVERIFY(firstPoll>=settings.resetWaitMs);
        const auto resetIndex=bench.ecu.requests.indexOf(hex("1101"));
        QVERIFY(resetIndex>=0);
        const auto after=bench.ecu.requests.mid(resetIndex+1);
        if(outcome=="not-ready"){
            QVERIFY(after.isEmpty());
            QVERIFY(done[0][1].toString().contains("did not recover"));
        }else{
            QVERIFY(!after.isEmpty());
            QCOMPARE(after.first(),hex("1003"));
            if(outcome=="no-post-response"){
                QCOMPARE(after.size(),1);
                QVERIFY(done[0][1].toString().contains("timeout"));
            }
        }
        QCOMPARE(done[0][0].toBool(),outcome=="ready");
    }
    void defaultsAndDownloadDialog(){
        auto defaults=ChannelSettings::defaults(communication::Bus::Lin);QString error;
        ChannelSettings loaded;QVERIFY(ChannelSettings::fromJson(QJsonObject{{"bus","LIN"}},loaded,error));
        QCOMPARE(defaults.applicationAddress,QString("00018000"));
        QCOMPARE(loaded.applicationAddress,QString("00020000"));
        auto expectedLegacy=defaults.toJson();expectedLegacy["applicationAddress"]="00020000";expectedLegacy["applicationLength"]="00057000";expectedLegacy["bootEraseLength"]="0000F000";expectedLegacy["bootBAddress"]="0006D000";expectedLegacy["applicationBAddress"]="";expectedLegacy["calibLength"]="00001000";
        QCOMPARE(loaded.toJson(),expectedLegacy);
        ChannelSettings roundTrip;QVERIFY(ChannelSettings::fromJson(defaults.toJson(),roundTrip,error));
        QCOMPARE(roundTrip.toJson(),defaults.toJson());QCOMPARE(defaults.nad,QString("5F"));
        QVERIFY(defaults.flashRequired);
        QVERIFY(!defaults.rxdEnabled);QVERIFY(!defaults.toJson()["rxdEnabled"].toBool());
        QCOMPARE(defaults.downloadProfile["flow"].toString(),QString("app"));
        QCOMPARE(defaults.downloadProfile["keyProvider"].toString(),QString("seed-as-key"));
        QCOMPARE(defaults.downloadProfile["appSecurityLevel"].toInt(),0x01);
        QCOMPARE(defaults.downloadProfile["securityLevel"].toInt(),0x11);
        for(const auto &step:downloadSteps()){
            QVERIFY(defaults.downloadProfile["stepEnabled"].toObject()[step.id].toBool());
            const auto id=QString::fromLatin1(step.id);
            QVERIFY(defaults.downloadProfile["negativeResponseChecks"].toObject()[step.id].toBool());
            QCOMPARE(defaults.downloadProfile["timeoutChecks"].toObject()[step.id].toBool(),!suppressesPositiveResponse(id)&&!boot::fixedUncheckedTimeout(id));
        }
        MainWindow window(temp.path()+"/channels.json",true);window.setAttribute(Qt::WA_DontShowOnScreen);window.show();
        auto vm=window.canChannel();auto page=window.findChild<ChannelPage*>("canPage");
        auto linVm=window.linChannel();QVERIFY(linVm);
        auto linPage=window.findChild<ChannelPage*>("linPage");QVERIFY(linPage);
        window.findChild<QTabWidget*>("channelTabs")->setCurrentIndex(1);QTest::qWait(20);
        auto rxd=linPage->findChild<QCheckBox*>("rxdEnabled");QVERIFY(rxd);QVERIFY(rxd->isVisible());QVERIFY(!rxd->isChecked());
        rxd->setChecked(true);QVERIFY(linVm->settings().rxdEnabled);QVERIFY(linVm->settings().toJson()["rxdEnabled"].toBool());
        QVERIFY(!page->findChild<QComboBox*>("modeCombo"));
        ChannelHardwareEditor hardwareEditor(vm);auto modes=hardwareEditor.findChild<QComboBox*>("modeCombo");QVERIFY(modes);
        QCOMPARE(modes->itemText(0),QString("在线硬件"));QCOMPARE(modes->itemText(1),QString("模拟模式"));QCOMPARE(modes->currentIndex(),1);
        window.findChild<QTabWidget*>("channelTabs")->setCurrentIndex(0);
        auto quick=vm->settings();quick.applicationLength="00001000";quick.p2Ms=30;quick.p2StarMs=60;QVERIFY(vm->setSettings(quick));
        QTimer::singleShot(15000,&window,[&]{if(auto dialog=page->findChild<QDialog*>("downloadSettingsDialog"))dialog->reject();});
        QTimer::singleShot(30,&window,[&]{
            auto dialog=page->findChild<QDialog*>("downloadSettingsDialog");QVERIFY(dialog);
            QVERIFY(!dialog->findChild<QComboBox*>("downloadTarget"));
            auto appLevel=dialog->findChild<QLineEdit*>("appSecurityLevel");
            auto bootLevel=dialog->findChild<QLineEdit*>("bootSecurityLevel");QVERIFY(appLevel);QVERIFY(bootLevel);
            QCOMPARE(appLevel->text(),QString("01"));QCOMPARE(bootLevel->text(),QString("11"));
            QCOMPARE(appLevel->maxLength(),2);QCOMPARE(bootLevel->maxLength(),2);
            auto keyRow=dialog->findChild<QWidget*>("keyLibraryRow");QVERIFY(keyRow);
            auto form=qobject_cast<QFormLayout*>(keyRow->parentWidget()->layout());QVERIFY(form);
            int keyRowIndex=-1;QFormLayout::ItemRole keyRole;
            form->getWidgetPosition(keyRow,&keyRowIndex,&keyRole);QCOMPARE(keyRowIndex,0);
            QVERIFY(dialog->findChild<QGroupBox*>("repeatDownloadGroup"));QVERIFY(dialog->findChild<QGroupBox*>("downloadParametersGroup"));
            QVERIFY(dialog->findChild<QLineEdit*>("settingsFlashAddress"));
            QVERIFY(dialog->findChild<QPushButton*>("browseKeyLibrary"));
            QVERIFY(dialog->findChild<QLineEdit*>("keyLibrary"));
            auto flow=dialog->findChild<QComboBox*>("downloadFlow");QVERIFY(flow);QCOMPARE(flow->currentData().toString(),QString("app"));
            QVERIFY(!dialog->findChild<QCheckBox*>("flashRequired"));
            QCOMPARE(flow->count(),2);QCOMPARE(flow->itemText(0),QString("App起始流程"));QCOMPARE(flow->itemText(1),QString("Boot起始流程"));
            QVERIFY(!dialog->findChild<QLabel*>("feedbackDecisionTitle"));
            QVERIFY(!dialog->findChild<QCheckBox*>("download_default_flashRequired"));
            QVERIFY(!dialog->findChild<QLineEdit*>("expectedDriverAbi"));QVERIFY(!dialog->findChild<QLineEdit*>("expectedMinimumBoot"));
            QVERIFY(!dialog->findChild<QLineEdit*>("expectedAppVersion"));
            QVERIFY(!dialog->findChild<QCheckBox*>("expectedAppVersionEnabled"));
            QVERIFY(dialog->findChild<QLineEdit*>("bootAddress"));QVERIFY(dialog->findChild<QLineEdit*>("bootEraseLength"));
            auto limit=dialog->findChild<QLineEdit*>("consecutiveFrameByteLimit");QVERIFY(limit);
            QCOMPARE(limit->text(),QString("4095"));QVERIFY(limit->hasAcceptableInput());
            auto first=dialog->findChild<QCheckBox*>("negative_pre1001");QVERIFY(first);
            auto stepGrid=qobject_cast<QGridLayout*>(first->parentWidget()->layout());QVERIFY(stepGrid);
            for(int i=0;i<downloadSteps().size();++i){
                const auto &step=downloadSteps()[i];
                auto stepEnable=dialog->findChild<QCheckBox*>("enable_"+QString(step.id));
                auto negative=dialog->findChild<QCheckBox*>("negative_"+QString(step.id));
                auto timeout=dialog->findChild<QCheckBox*>("timeout_"+QString(step.id));
                QVERIFY(stepEnable);QVERIFY(negative);QVERIFY(timeout);QVERIFY(stepEnable->isChecked());
                auto defaultEnable=dialog->findChild<QLabel*>("download_default_enable_"+QString(step.id));
                auto defaultNegative=dialog->findChild<QLabel*>("download_default_negative_"+QString(step.id));
                auto defaultTimeout=dialog->findChild<QLabel*>("download_default_timeout_"+QString(step.id));
                QVERIFY(!defaultEnable);QVERIFY(!defaultNegative);QVERIFY(!defaultTimeout);
                const auto id=QString::fromLatin1(step.id);const bool forcedNegative=boot::requiresNegativeResponseCheck(id);
                const bool optionalTimeout=!suppressesPositiveResponse(id)&&!boot::fixedUncheckedTimeout(id);
                QCOMPARE(negative->isEnabled(),!forcedNegative);QVERIFY(negative->isChecked());
                QCOMPARE(timeout->isEnabled(),optionalTimeout);QCOMPARE(timeout->isChecked(),optionalTimeout);
                int row=0,column=0,rowSpan=0,columnSpan=0;
                stepGrid->getItemPosition(stepGrid->indexOf(stepEnable),&row,&column,&rowSpan,&columnSpan);
                const int rowsPerColumn=(downloadSteps().size()+1)/2;
                QCOMPARE(row,i%rowsPerColumn+1);QCOMPARE(column,(i/rowsPerColumn)*6+1);
                stepGrid->getItemPosition(stepGrid->indexOf(negative),&row,&column,&rowSpan,&columnSpan);
                QCOMPARE(row,i%rowsPerColumn+1);QCOMPARE(column,(i/rowsPerColumn)*6+2);
                stepGrid->getItemPosition(stepGrid->indexOf(timeout),&row,&column,&rowSpan,&columnSpan);
                QCOMPARE(row,i%rowsPerColumn+1);QCOMPARE(column,(i/rowsPerColumn)*6+3);
            }
            const auto labels=dialog->findChildren<QLabel*>();bool has27Dll=false,hasOldDllText=false;
            for(const auto value:labels){has27Dll|=value->text()=="27 DLL";hasOldDllText|=value->text().contains("External Generate",Qt::CaseInsensitive);}
            QVERIFY(has27Dll);QVERIFY(!hasOldDllText);
            dialog->findChild<QCheckBox*>("negative_pre1001")->setChecked(true);
            dialog->findChild<QCheckBox*>("timeout_pre1001")->setChecked(true);flow->setCurrentIndex(1);
            for(const auto &step:downloadSteps()){
                auto stepEnable=dialog->findChild<QCheckBox*>("enable_"+QString(step.id));
                const bool expectedEnabled=!step.appOnly||QString::fromLatin1(step.id)=="pre1003";
                QVERIFY(stepEnable->isEnabled());QCOMPARE(stepEnable->isChecked(),expectedEnabled);
                const auto id=QString::fromLatin1(step.id);
                QCOMPARE(dialog->findChild<QCheckBox*>("negative_"+QString(step.id))->isEnabled(),expectedEnabled&&!boot::requiresNegativeResponseCheck(id));
                QCOMPARE(dialog->findChild<QCheckBox*>("timeout_"+QString(step.id))->isEnabled(),expectedEnabled&&!suppressesPositiveResponse(id)&&!boot::fixedUncheckedTimeout(id));
            }
            QVERIFY(first->parentWidget()->styleSheet().contains("indicator:disabled"));
            QCOMPARE(dialog->findChild<QLabel*>("step_pre1001")->text(),QString("01 · 10 01 · 默认会话"));
            for(const auto id:{"pre1003control","pre8502","pre2803","post2800","post8501","post1001"}){
                auto timeout=dialog->findChild<QCheckBox*>("timeout_"+QString(id));
                QVERIFY(timeout);QVERIFY(!timeout->isChecked());QVERIFY(!timeout->isEnabled());
            }
            flow->setCurrentIndex(0);QVERIFY(dialog->findChild<QCheckBox*>("enable_pre1001")->isChecked());
            QVERIFY(dialog->findChild<QCheckBox*>("negative_pre1001")->isChecked());
            QVERIFY(dialog->findChild<QCheckBox*>("timeout_pre1001")->isChecked());flow->setCurrentIndex(1);
            for(const auto id:{"driver34","driver36","driver37","driverVerify"}){
                auto enabled=dialog->findChild<QCheckBox*>("enable_"+QString(id));
                QVERIFY(enabled);QVERIFY(enabled->isEnabled());QVERIFY(enabled->isChecked());
                enabled->setChecked(false);QVERIFY(!enabled->isChecked());
                enabled->setChecked(true);QVERIFY(enabled->isChecked());
            }
            QDir().mkpath("artifacts");dialog->grab().save("artifacts/download-settings-boot.png");
            auto scroll=dialog->findChild<QScrollArea*>();QVERIFY(scroll);scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());QTest::qWait(20);
            QVERIFY(dialog->grab().save("artifacts/download-settings-feedback.png"));
            auto save=dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
            for(auto field:{appLevel,bootLevel}){
                const auto original=field->text();
                for(const auto invalid:{"","00","02","7F","FF","GG"}){
                    field->setText(invalid);save->click();
                    QVERIFY(dialog->isVisible());QVERIFY(!dialog->findChild<QLabel*>("inlineError")->isHidden());
                }
                field->setText(original);
            }
            appLevel->setText("03");bootLevel->setText("21");save->click();
        });
        page->findChild<QPushButton*>("downloadSettings")->click();
        QCOMPARE(vm->settings().downloadProfile["flow"].toString(),QString("boot"));
        QCOMPARE(vm->settings().downloadProfile["appSecurityLevel"].toInt(),0x03);
        QCOMPARE(vm->settings().downloadProfile["securityLevel"].toInt(),0x21);
        QVERIFY(vm->settings().flashRequired);
        QVERIFY(page->findChild<QWidget*>("downloadFiles"));
        QVERIFY(!vm->settings().downloadProfile["stepEnabled"].toObject()["pre1001"].toBool());
        QVERIFY(vm->settings().downloadProfile["stepEnabled"].toObject()["boot1002"].toBool());
        QVERIFY(vm->settings().downloadProfile["negativeResponseChecks"].toObject()["pre1001"].toBool());
        QVERIFY(vm->settings().downloadProfile["timeoutChecks"].toObject()["pre1001"].toBool());
        for(const auto id:{"driver34","driver36","driver37","driverVerify"})
            QVERIFY(vm->settings().downloadProfile["stepEnabled"].toObject()[id].toBool());
        QVERIFY(SettingsStore(temp.path()+"/saved.json").save({vm->settings()},error));
        QVector<ChannelSettings> restored;QVERIFY(SettingsStore(temp.path()+"/saved.json").load(restored,error));
        QCOMPARE(restored[0].downloadProfile,vm->settings().downloadProfile);
        QTimer::singleShot(0,&window,[&]{
            auto dialog=page->findChild<QDialog*>("downloadSettingsDialog");QVERIFY(dialog);
            QCOMPARE(dialog->findChild<QLineEdit*>("appSecurityLevel")->text(),QString("03"));
            QCOMPARE(dialog->findChild<QLineEdit*>("bootSecurityLevel")->text(),QString("21"));dialog->reject();
        });
        page->findChild<QPushButton*>("downloadSettings")->click();
        const auto path=temp.path()+"/test.bin";QFile file(path);QVERIFY(file.open(QIODevice::WriteOnly));file.write(QByteArray(4096,1));file.close();
        QVERIFY(vm->chooseImage(false,path));QVERIFY(vm->chooseImage(true,path));QTRY_VERIFY(vm->canConnect());vm->toggleConnection();QTRY_VERIFY(vm->connected()&&!vm->pending());
        QTimer confirm;
        connect(&confirm,&QTimer::timeout,&window,[]{
            auto *dialog=qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if(dialog&&dialog->text()==QStringLiteral("无法识别包，以单包下载？"))dialog->done(QMessageBox::Ok);
        });confirm.start(10);
        vm->start();QVERIFY(waitForTest([&]{return vm->taskState()==TaskState::Completed;},15000));
        const auto sentLevel=[&](const char *prefix){
            for(const auto &frame:vm->frames()->history())if(frame.payload.startsWith(hex(prefix)))return true;
            return false;
        };
        QTRY_VERIFY(sentLevel("022721"));QVERIFY(sentLevel("062722"));
        QString firstTx;for(const auto &line:vm->logs())if(line.contains("step10 10 02编程会话发送")){firstTx=line;break;}
        QVERIFY(!firstTx.isEmpty());
        const auto logs=vm->logs();
        QVERIFY(std::any_of(logs.cbegin(),logs.cend(),[](const QString &line){return line.contains("step10 10 02编程会话正响应");}));
        QVERIFY(std::any_of(logs.cbegin(),logs.cend(),[](const QString &line){return line.contains("step20 36传输数据第1包发送");}));
        for(const auto &line:logs)QVERIFY(!line.contains("UDS TX")&&!line.contains("UDS RX"));
        vm->toggleConnection();QTRY_VERIFY(!vm->connected());
    }
};
QTEST_MAIN(DownloadRevisionTest)
#include "test_download_revision.moc"
