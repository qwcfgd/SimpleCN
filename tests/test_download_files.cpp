#include <QtTest>
#include <QFileDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QMenu>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QSettings>
#include "views/ChannelPage.h"
#include "infrastructure/DownloadProduct.h"
#include "RomMarkerFixture.h"

using namespace host;
using namespace boot;
class DownloadFilesTest : public QObject {
    Q_OBJECT
    QTemporaryDir temporary;
    static ChannelSettings settings() {
        auto s=ChannelSettings::defaults(communication::Bus::Can);
        s.simulation=true;s.downloadFiles={};s.flashPath.clear();s.applicationPath.clear();
        return s;
    }
    QString write(const QString &name,const QByteArray &bytes) {
        const auto path=temporary.filePath(name);QFile file(path);
        if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size())return {};
        return path;
    }
    static QStringList add(ChannelPage &page,const QString &path) {
        QStringList prompts;bool selected=false;QElapsedTimer elapsed;elapsed.start();
        QTimer poll;poll.setInterval(10);
        QObject::connect(&poll,&QTimer::timeout,&page,[&]{
            if(auto dialog=qobject_cast<QFileDialog *>(QApplication::activeModalWidget())){
                if(!selected){selected=true;
                    dialog->findChild<QLineEdit *>("fileNameEdit")->setText(QDir::toNativeSeparators(path));
                    QTimer::singleShot(150,dialog,[dialog]{QMetaObject::invokeMethod(dialog,"accept");});}
                if(elapsed.elapsed()>5000){prompts.append("file dialog timed out");dialog->reject();}
            }else if(auto dialog=qobject_cast<QInputDialog *>(QApplication::activeModalWidget())){
                prompts.append("type");dialog->reject();
            }else if(auto dialog=qobject_cast<QMessageBox *>(QApplication::activeModalWidget())){
                prompts.append(dialog->text());dialog->accept();
            }
        });
        poll.start();page.findChild<QPushButton *>("addDownloadFiles")->click();
        if(!selected)prompts.append("file dialog was not opened");
        return prompts;
    }
private slots:
    void frozenFiles_data() {
        QTest::addColumn<QString>("binPath");QTest::addColumn<QString>("hexPath");
        QTest::addColumn<QString>("role");QTest::addColumn<quint32>("kind");QTest::addColumn<bool>("paired");
        const auto root=qEnvironmentVariable("SIMPLECN_GD32_RELEASE");
        if(root.isEmpty())return;
        for(const QString role:{"app-a","app-b","driver","calib"}){
            const auto stem=root+(role=="calib"?"/Recovery/calib":"/Targets/"+role+"/"+role);
            const auto name=role.startsWith("app")?QString("app"):role;
            const quint32 kind=name=="app"?ROM_MARKER_APP:name=="boot"?ROM_MARKER_BOOT:name=="calib"?ROM_MARKER_CAL:ROM_MARKER_DRIVER;
            QTest::newRow(qPrintable(role))<<stem+".bin"<<stem+".hex"<<name<<kind<<false;
        }
        QTest::newRow("app-ab")<<root+"/Online/app-ab-slots.bin"<<root+"/../integration-build/bms_app_ab.rom.hex"<<QString("app")<<quint32(ROM_MARKER_APP)<<true;
    }
    void frozenFiles() {
        if(qEnvironmentVariableIsEmpty("SIMPLECN_GD32_RELEASE"))QSKIP("Set SIMPLECN_GD32_RELEASE to read-only frozen release");
        QFETCH(QString,binPath);QFETCH(QString,hexPath);QFETCH(QString,role);QFETCH(quint32,kind);QFETCH(bool,paired);
        FirmwareImage bin,hex;QString error;QVERIFY2(FirmwareImage::load(binPath,0,bin,error),qPrintable(error));
        QVERIFY2(FirmwareImage::load(hexPath,0,hex,error),qPrintable(error));
        QByteArray decoded;for(const auto &s:hex.segments)decoded+=s.data;
        QCOMPARE(decoded,bin.segments[0].data);
        for(const auto &image:{bin,hex}){
            quint32 found=0;QVector<Segment> parts;page::Inspection info;
            QVERIFY(page::inspect(image,found,parts,error,&info));QCOMPARE(found,kind);QCOMPARE(info.paired,paired);
            for(const auto &crc:info.integrity){QCOMPARE(crc.information,page::CrcState::Match);QCOMPARE(crc.body,page::CrcState::Match);}
        }
        ChannelViewModel vm(settings());ChannelPage page(&vm);
        for(const auto &path:{binPath,hexPath}){
            QString suggested;QVERIFY(vm.inspectDownloadFile(path,suggested,error));
            qInfo()<<QFileInfo(path).fileName()<<"import role"<<suggested;
            QCOMPARE(suggested,role);
        }
    }
    void frozenGuiImports_data(){frozenFiles_data();}
    void frozenGuiImports(){
        if(qEnvironmentVariableIsEmpty("SIMPLECN_GD32_RELEASE"))QSKIP("Set SIMPLECN_GD32_RELEASE to read-only frozen release");
        QFETCH(QString,binPath);QFETCH(QString,hexPath);QFETCH(QString,role);
        ChannelViewModel vm(settings());ChannelPage page(&vm);page.show();
        for(const auto &path:{binPath,hexPath}){
            const auto prompts=add(page,path);QVERIFY2(prompts.isEmpty(),qPrintable(prompts.join('\n')));
            const auto files=vm.settings().downloadFiles;QCOMPARE(files.size(),1);
            QCOMPARE(files[0].toObject()["role"].toString(),role);
            QCOMPARE(QDir::cleanPath(files[0].toObject()["path"].toString()),QDir::cleanPath(path));
        }
    }
    void frozenPreflight_data(){frozenFiles_data();}
    void frozenPreflight(){
        if(qEnvironmentVariableIsEmpty("SIMPLECN_GD32_RELEASE"))QSKIP("Set SIMPLECN_GD32_RELEASE to read-only frozen release");
        QFETCH(QString,binPath);QFETCH(QString,hexPath);QFETCH(quint32,kind);
        for(const auto &path:{binPath,hexPath}){
            FirmwareImage image;QString error;QVERIFY(FirmwareImage::load(path,0,image,error));
            DownloadProduct product;DownloadIssues issues;QByteArray stage;PackageIssue issue;
            QVERIFY2(product.check(image,path,kind,stage,issues,issue),qPrintable(issues.text()));
            QVERIFY2(issues.text().isEmpty(),qPrintable(issues.text()));
        }
    }
    void replacementAndDeletion(){
        const auto first=write("first.bin",marker_fixture::app(8192));
        const auto second=write("second.bin",marker_fixture::app(8192));
        const auto driver=write("driver.bin",marker_fixture::driver());
        ChannelViewModel vm(settings());ChannelPage page(&vm);page.resize(1100,800);page.show();
        auto table=page.findChild<QTableWidget *>("downloadFiles");QVERIFY(table);
        QVERIFY(add(page,first).isEmpty());QVERIFY(add(page,driver).isEmpty());QVERIFY(add(page,second).isEmpty());
        QCOMPARE(table->rowCount(),2);QCOMPARE(QDir::cleanPath(vm.settings().downloadFiles[1].toObject()["path"].toString()),QDir::cleanPath(second));
        QApplication::setActiveWindow(&page);table->selectRow(1);table->setFocus();
        QTRY_VERIFY(table->hasFocus());QTest::keyClick(table,Qt::Key_Delete);
        QTRY_COMPARE(table->rowCount(),1);QCOMPARE(vm.settings().downloadFiles[0].toObject()["role"].toString(),QString("driver"));
        QVERIFY(add(page,first).isEmpty());QApplication::setActiveWindow(&page);table->selectAll();
        bool menuSeen=false;QTimer click;click.setInterval(10);
        connect(&click,&QTimer::timeout,&page,[&]{
            if(auto menu=qobject_cast<QMenu *>(QApplication::activePopupWidget())){
                for(auto action:menu->actions())if(action->objectName()=="deleteDownloadFiles"){
                    menuSeen=true;QTest::mouseClick(menu,Qt::LeftButton,Qt::NoModifier,menu->actionGeometry(action).center());break;
                }
            }
        });click.start();
        QContextMenuEvent event(QContextMenuEvent::Mouse,QPoint(20,20),table->viewport()->mapToGlobal(QPoint(20,20)));
        QApplication::sendEvent(table->viewport(),&event);click.stop();
        QVERIFY(menuSeen);QCOMPARE(table->rowCount(),0);QVERIFY(vm.settings().downloadFiles.isEmpty());
        // Delete remains local to the file list.
        QVERIFY(add(page,first).isEmpty());table->selectRow(0);
        auto addButton=page.findChild<QPushButton *>("addDownloadFiles");addButton->setFocus();
        QTest::keyClick(addButton,Qt::Key_Delete);QCOMPARE(table->rowCount(),1);
        page.findChild<QPushButton *>("removeDownloadFiles")->click();QCOMPARE(table->rowCount(),0);
    }
    void unrecognizedExistingFileIsPreserved(){
        const auto unknown=write("unknown.bin",QByteArray(8192,'?'));
        const auto app=write("known.bin",marker_fixture::app(8192));
        auto s=settings();s.downloadFiles={QJsonObject{{"role","app"},{"path",unknown},{"id","keep"}}};
        ChannelViewModel vm(s);ChannelPage page(&vm);
        const auto before=vm.settings().downloadFiles;
        QVERIFY(!add(page,app).isEmpty());QCOMPARE(vm.settings().downloadFiles,before);
    }
    void frozenMixedRolesStayUnrecognized(){
        const auto root=qEnvironmentVariable("SIMPLECN_GD32_RELEASE");
        if(root.isEmpty())QSKIP("Set SIMPLECN_GD32_RELEASE to read-only frozen release");
        QFile driver(root+"/Targets/driver/driver.hex"),app(root+"/Targets/app-a/app-a.hex");
        QVERIFY(driver.open(QIODevice::ReadOnly));QVERIFY(app.open(QIODevice::ReadOnly));
        auto combined=driver.readAll();combined.replace(":00000001FF","");combined+=app.readAll();
        const auto path=write("mixed.hex",combined);
        ChannelViewModel vm(settings());QString role,error;
        QVERIFY(vm.inspectDownloadFile(path,role,error));QVERIFY(role.isEmpty());
    }
};
int main(int argc,char **argv){
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc,argv);
    QTemporaryDir settingsDir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settingsDir.path());
    DownloadFilesTest test;return QTest::qExec(&test,argc,argv);
}
#include "test_download_files.moc"
