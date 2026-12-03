#include <QtTest>
#include "infrastructure/SettingsStore.h"
#include <QApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QTabWidget>
#include <QMessageBox>
#include <QTimer>
#include "views/MainWindow.h"
using namespace host;
class ReleaseSmoke : public QObject {
    Q_OBJECT
    QString root() const{return QCoreApplication::applicationDirPath();}
    QString runtime() const{return qEnvironmentVariable("HOST_RELEASE_DIR",QStringLiteral(HOST_APP_RUNTIME_DIR));}
    QString output() const{return qEnvironmentVariable("HOST_VERIFY_OUTPUT",root()+"/verification");}
private slots:
    void initTestCase(){
        QApplication::setStyle("Fusion");QApplication::setFont(QFont("Microsoft YaHei UI",9));
        QVERIFY(QDir().mkpath(output()));
        QVERIFY2(QFile::exists(root()+"/profiles/simulation.json"),"Simulation fixtures belong beside the verifier in qttemp.");
    }
    void shippedExecutableStarts(){
        QProcess executable;executable.setWorkingDirectory(QDir::tempPath());
        auto environment=QProcessEnvironment::systemEnvironment();
        for(const auto &key:{"QT_PLUGIN_PATH","QT_QPA_PLATFORM_PLUGIN_PATH","QML2_IMPORT_PATH"})environment.remove(key);
        environment.insert("QT_QPA_PLATFORM","windows");
        const auto windows=environment.value("SystemRoot","C:/Windows");
        environment.insert("PATH",windows+"/System32;"+windows);
        executable.setProcessEnvironment(environment);
        executable.start(runtime()+"/SimpleCN.exe",{"--version"});
        QVERIFY(executable.waitForStarted(5000));
        const bool completed=executable.waitForFinished(10000);
        if(!completed){executable.kill();executable.waitForFinished();}
        QVERIFY2(completed,"Packaged executable did not answer --version");
        QCOMPARE(executable.exitStatus(),QProcess::NormalExit);QCOMPARE(executable.exitCode(),0);
        QVERIFY(executable.readAllStandardOutput().contains(MainWindowInitialValues::version));
    }
#ifdef HOST_TEST_SEEDKEY_BRIDGE
    void shippedBridgeStartsWithoutQt(){
        QProcess bridge;auto env=QProcessEnvironment::systemEnvironment();
        const auto windows=env.value("SystemRoot","C:/Windows");env.insert("PATH",windows+"/System32;"+windows);
        bridge.setProcessEnvironment(env);bridge.start(runtime()+"/seedkey/SeedkeyBridge32.exe",QStringList{});
        QVERIFY(bridge.waitForStarted(3000));QVERIFY(bridge.waitForFinished(3000));
        QCOMPARE(bridge.exitStatus(),QProcess::NormalExit);QCOMPARE(bridge.exitCode(),2);
        QVERIFY(bridge.readAllStandardError().contains("Expected DLL, level, seedHex"));
    }
#endif
    void relocatedProfilesAndThreeChannelDownload(){
        QTemporaryDir config;QVERIFY(config.isValid());
        MainWindow window(config.path()+"/channels.json");
        // The legacy simulation fixture has no standard package header. Exercise
        // the real existing confirmation dialog instead of bypassing preflight.
        int confirmations=0;
        QTimer confirm;
        connect(&confirm,&QTimer::timeout,&window,[&]{
            auto *dialog=qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if(dialog && dialog->text()==QStringLiteral("无法识别包，以单包下载？")){
                ++confirmations;dialog->done(QMessageBox::Ok);
            }
        });
        confirm.start(10);
        window.resize(1348,684);window.setAttribute(Qt::WA_DontShowOnScreen);window.show();
        QCOMPARE(window.channels().size(),2);QCOMPARE(window.canChannel()->settings().softwareId,QString("CAN01"));
        QCOMPARE(window.linChannel()->settings().softwareId,QString("LIN01"));
        QVERIFY(!window.canChannel()->connected());QString error;
        QVERIFY2(window.restoreChannels(root()+"/profiles/simulation.json",error),qPrintable(error));
        QCOMPARE(window.channels().size(),3);
        for(auto vm:window.channels()){
            const auto s=vm->settings();QVERIFY(s.simulation);QVERIFY(s.signalConfiguration.isEmpty());
            QVERIFY(s.applicationPath.startsWith(root()+"/profiles/fixtures/"));
            QVERIFY(imageReady(s.applicationPath));QVERIFY(imageReady(s.flashPath));
            QTRY_VERIFY2_WITH_TIMEOUT(vm->canConnect(),qPrintable(QString("%1 simulation=%2 key=%3 handle=%4 pending=%5 state=%6 hardware=%7 busy=%8 logs=%9").arg(vm->settings().softwareId).arg(vm->settings().simulation).arg(vm->settings().hardwareKey).arg(vm->settings().handle).arg(vm->pending()).arg(vm->healthDetail()).arg(vm->hardware().size()).arg(vm->busy()).arg(vm->logs().join(";"))),5000);
            vm->toggleConnection();QTRY_VERIFY_WITH_TIMEOUT(vm->connected()&&!vm->pending(),5000);
            vm->start();
        }
        for(auto vm:window.channels()){
            QTRY_COMPARE_WITH_TIMEOUT(vm->taskState(),TaskState::Completed,15000);
            QCOMPARE(vm->progress(),100);QVERIFY(vm->frames()->rowCount()>0);
        }
        QCOMPARE(confirmations,3);
        QJsonArray channels;QVector<ChannelSettings> settings;
        for(auto vm:window.channels()){
            channels.append(QJsonObject{{"channel",vm->settings().softwareId},{"progress",vm->progress()},
              {"frames",vm->frames()->rowCount()},{"result","Completed"},{"physicalBusUsed",false}});
            settings.append(vm->settings());
        }
        auto tabs=window.findChild<QTabWidget*>("channelTabs");QVERIFY(tabs);
        for(int i=0;i<tabs->count();++i){
            tabs->setCurrentIndex(i);QTest::qWait(30);
            QVERIFY(window.grab().save(output()+QString("/release-channel-%1.png").arg(i+1)));
        }
        QVERIFY(QDir().mkpath(root()+"/config"));QTemporaryDir saved(root()+"/config/verify-XXXXXX");QVERIFY(saved.isValid());
        const auto path=saved.path()+"/channels.json";QVERIFY(SettingsStore(path).save(settings,error));
        QFile savedFile(path);QVERIFY(savedFile.open(QIODevice::ReadOnly));
        const auto bytes=savedFile.readAll();
        QVERIFY(!bytes.contains(root().toUtf8()));QVERIFY(bytes.contains("profiles/fixtures/"));
        QVector<ChannelSettings> restored;QVERIFY(SettingsStore(path).load(restored,error));
        QCOMPARE(restored.size(),3);QCOMPARE(restored[2].applicationPath,settings[2].applicationPath);
        QFile result(output()+"/release-verification.json");QVERIFY(result.open(QIODevice::WriteOnly));
        result.write(QJsonDocument(QJsonObject{{"qtVersion",qVersion()},{"packageRoot",root()},
          {"cwd",QDir::currentPath()},{"dpr",window.devicePixelRatioF()},
          {"profilesRelocatable",true},{"settingsRoundTrip",true},{"channels",channels}}).toJson());
        for(auto vm:window.channels()){vm->toggleConnection();QTRY_VERIFY(!vm->connected()&&!vm->pending());}
    }
};
QTEST_MAIN(ReleaseSmoke)
#include "release_smoke.moc"
