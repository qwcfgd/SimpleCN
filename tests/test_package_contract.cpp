#include <QtTest>
#include <QFile>
#include "protocol/PagePackage.h"
#include "infrastructure/DownloadProduct.h"
#include "RomMarkerFixture.h"
#include "ContractWireFixture.h"
using namespace boot;
class PackageContract:public QObject {
    Q_OBJECT
    static QByteArray packet(int prefix,quint32 role,char fill='A'){
        QByteArray data(prefix+4096,char(0xff));
        data.replace(prefix,4096,QByteArray(4096,fill));
        QByteArray tag(64,char(0xff));
        tag.replace(0,8,"ANY12345");
        const QByteArray name=role==ROM_MARKER_APP?"APP":role==ROM_MARKER_BOOT?"BOOT":role==ROM_MARKER_CAL?"CAL":"DRIVER";
        tag.replace(8,name.size(),name);tag.replace(16,8,"ZST10000");tag.replace(24,8,"20261203");
        tag.replace(32,8,QByteArray::number(data.size(),16).rightJustified(8,'0').toUpper());
        tag.replace(40,16,QByteArray(16,0));
        marker_fixture::putBe32(tag,56,crc32(data.mid(prefix)));
        marker_fixture::putBe32(tag,60,crc32(tag.left(60)));
        data.replace(prefix-1024,64,tag);return data;
    }
    static FirmwareImage bin(const QByteArray &bytes){FirmwareImage f;f.binary=true;f.segments={{0,bytes}};return f;}
private slots:
    void layouts_data(){
        QTest::addColumn<int>("prefix");QTest::addColumn<quint32>("role");
        for(int d:{1024,2048,4096,8192})for(quint32 r:{ROM_MARKER_APP,ROM_MARKER_CAL,ROM_MARKER_BOOT})
            QTest::newRow(qPrintable(QString("%1-%2").arg(d).arg(r)))<<d<<r;
        QTest::newRow("driver-fixed-1024")<<1024<<quint32(ROM_MARKER_DRIVER);
    }
    void layouts(){
        QFETCH(int,prefix);QFETCH(quint32,role);
        const auto raw=packet(prefix,role);
        auto f=bin(raw);QString e;quint32 kind;QVector<Segment> members;page::Inspection info;
        QVERIFY(page::inspect(f,kind,members,e,&info));QCOMPARE(kind,role);
        QCOMPARE(info.integrity.size(),1);QCOMPARE(info.integrity[0].information,page::CrcState::Match);
        QCOMPARE(info.integrity[0].body,page::CrcState::Match);QVERIFY(!info.paired);
        for(int mutation:{prefix-1024+60,prefix}){
            f=bin(raw);f.segments[0].data[mutation]=char(f.segments[0].data[mutation]^1);
            QVERIFY(page::inspect(f,kind,members,e,&info));QCOMPARE(kind,role);
            QCOMPARE(info.integrity[0].information,mutation==prefix?page::CrcState::Match:page::CrcState::Mismatch);
            QCOMPARE(info.integrity[0].body,mutation==prefix?page::CrcState::Mismatch:page::CrcState::Match);
        }
        // CRC is independent of mutable description/signature bytes.
        f=bin(raw);f.segments[0].data[prefix-1]=char(f.segments[0].data[prefix-1]^1);
        QVERIFY(page::inspect(f,kind,members,e,&info));QCOMPARE(info.integrity[0].body,page::CrcState::Match);
    }
    void pairingAndCrcAreIndependent_data(){
        QTest::addColumn<int>("prefix");QTest::addColumn<quint32>("role");
        for(int d:{1024,2048,4096,8192})for(quint32 r:{ROM_MARKER_APP,ROM_MARKER_BOOT})
            QTest::newRow(qPrintable(QString("%1-%2").arg(d).arg(r)))<<d<<r;
    }
    void pairingAndCrcAreIndependent(){
        QFETCH(int,prefix);QFETCH(quint32,role);
        const auto a=packet(prefix,role),b=packet(prefix,role,'B');
        auto f=bin(a+b);QString e;quint32 kind;QVector<Segment> parts,x,y;page::Inspection info;
        for(int mutation:{-1,prefix-1024+60,prefix,int(a.size())+prefix}){
            f=bin(a+b);if(mutation>=0)f.segments[0].data[mutation]=char(f.segments[0].data[mutation]^1);
            QVERIFY(page::inspect(f,kind,parts,e,&info));QVERIFY(info.paired);QCOMPARE(parts.size(),2);
            QVERIFY(FirmwareImage::planSlots(f,0x10000,0x50000,true,1,x,y,e));
            QCOMPARE(x.size(),1);QCOMPARE(y.size(),1);QCOMPARE(x[0].address,quint32(0x10000));QCOMPARE(y[0].address,quint32(0x50000));
            QCOMPARE(x[0].data,f.segments[0].data.left(a.size()));QCOMPARE(y[0].data,f.segments[0].data.mid(a.size()));
        }
        // Date/length inequality breaks first-56 identity: retain the whole BIN.
        for(int field:{24,39}){
            f=bin(a+b);f.segments[0].data[a.size()+prefix-1024+field]=char(f.segments[0].data[a.size()+prefix-1024+field]^1);
            QVERIFY(FirmwareImage::planSlots(f,0x1234,0x50000,true,1,x,y,e));
            QVERIFY(y.isEmpty());QCOMPARE(x[0].data,f.segments[0].data);
        }
        // No half-file guess for padding, a third member, or a false body match.
        for(const auto &bytes:{a+b+QByteArray(1,'X'),a+b+b,a+QByteArray(a.size(),'X')}){
            QVERIFY(FirmwareImage::planSlots(bin(bytes),0x1234,0x50000,true,1,x,y,e));
            QVERIFY(y.isEmpty());QCOMPARE(x[0].data,bytes);
        }
        f=bin(b);f.segments[0].data.replace(0,8,"T010APP1");f.segments[0].data[87]=1;
        QVERIFY(FirmwareImage::planSlots(f,0x1234,0x50000,true,1,x,y,e));
        QVERIFY(y.isEmpty());QCOMPARE(x[0].address,quint32(0x1234));
    }
    void hexOffsetsAndAddresses(){
        const auto a=packet(2048,ROM_MARKER_APP),b=packet(2048,ROM_MARKER_APP,'B');
        FirmwareImage f;f.segments={{0x10000,a},{0x50000,b}};
        QVector<Segment>x,y;QString e;page::Probe probe{0x10000,0x50000,true};
        page::Inspection info;quint32 kind;
        QVERIFY(page::inspect(f,kind,x,e,&info,&probe));QVERIFY(info.paired);
        QVERIFY(FirmwareImage::planSlots(f,probe.primary,probe.alternate,true,1,x,y,e));
        QCOMPARE(x[0].address,probe.primary);QCOMPARE(y[0].address,probe.alternate);
        f.segments[1].address+=16;
        QVERIFY(FirmwareImage::planSlots(f,probe.primary,probe.alternate,true,1,x,y,e));
        QVERIFY(y.isEmpty());QCOMPARE(x.size(),2);QCOMPARE(x[1].address,quint32(0x50010));
        f.segments.removeFirst();
        QVERIFY(FirmwareImage::planSlots(f,0x10000,0x50000,true,1,x,y,e));
        QCOMPARE(x[0].address,quint32(0x50010));QVERIFY(y.isEmpty());
        f.segments={{0x7e000,packet(2048,ROM_MARKER_CAL)}};
        QVERIFY(FirmwareImage::planSlots(f,0x60000,0,false,1,x,y,e));
        QCOMPARE(x[0].address,quint32(0x7e000));QVERIFY(y.isEmpty());
    }
    void diagnosticGroupsAndUncomputableRanges(){
        host::DownloadProduct product;host::DownloadIssues issues;QByteArray unused;PackageIssue issue;
        auto a=packet(2048,ROM_MARKER_APP);a[1024+60]=char(a[1024+60]^1);a[2048]=char(a[2048]^1);
        QVERIFY(product.check(bin(a),"a",ROM_MARKER_APP,unused,issues,issue));
        auto cal=packet(2048,ROM_MARKER_CAL),boot=packet(2048,ROM_MARKER_BOOT);
        for(auto p:{&cal,&boot}){p->replace(1024,8,"OTH12345");marker_fixture::putBe32(*p,1084,crc32(p->mid(1024,60)));}
        boot[2048]=char(boot[2048]^1);
        QVERIFY(product.check(bin(cal),"c",ROM_MARKER_CAL,unused,issues,issue));
        QVERIFY(product.check(bin(boot),"b",ROM_MARKER_BOOT,unused,issues,issue));
        QCOMPARE(issues.text(),QStringLiteral("完整性校验失败：App-信息/全文；Boot-全文，是否继续？\n包头信息不匹配：App-Calib/Boot，是否继续？"));
        host::DownloadIssues good;
        auto later=packet(2048,ROM_MARKER_CAL);later.replace(1041,3,"ST9");later.replace(1048,8,"19990101");
        marker_fixture::putBe32(later,1084,crc32(later.mid(1024,60)));
        QVERIFY(product.check(bin(packet(2048,ROM_MARKER_APP)),"a",ROM_MARKER_APP,unused,good,issue));
        QVERIFY(product.check(bin(later),"c",ROM_MARKER_CAL,unused,good,issue));QVERIFY(good.text().isEmpty());
        page::Inspection info;quint32 kind;QVector<Segment> parts;QString e;
        QVERIFY(page::inspect(bin(a+QByteArray(1,'X')),kind,parts,e,&info));
        QCOMPARE(info.integrity[0].body,page::CrcState::NotComputed);
        host::DownloadIssues unknown;QVERIFY(!product.check(bin(QByteArray(4096,'?')),"x",ROM_MARKER_DRIVER,unused,unknown,issue));
        QCOMPARE(unknown.text(),QStringLiteral("无法识别包，以单包下载？"));
    }
    void corruptPairStillTransfersOriginalSelectedMember(){
        auto a=packet(2048,ROM_MARKER_APP),b=packet(2048,ROM_MARKER_APP,'B');
        a[1084]=char(a[1084]^1);b[2048]=char(b[2048]^1);
        for(bool useB:{false,true}){
            FlashProfile profile;profile.flow="boot";profile.resetWaitMs=0;
            profile.applicationEraseBase=0x10000;profile.applicationBBase=0x50000;
            profile.applicationHasB=true;profile.applicationEraseLength=0x3000;
            ContractWire wire;wire.rejectEraseBase=useB?0x10000:0;
            UdsSession session(wire,{20,20,1000,0});
            FlashJob job(session,profile,std::make_unique<SimulationKey>());
            QSignalSpy done(&job,&FlashJob::finished);QString error;
            auto driver=bin(packet(1024,ROM_MARKER_DRIVER));driver.segments[0].address=0x20001400;
            QVERIFY2(job.prepare(bin(a+b),driver,{},{},{},error),qPrintable(error));
            QVERIFY(wire.requests.isEmpty()); // Preflight has not sent even a session request.
            QVERIFY(job.startPrepared(error));
            QTRY_COMPARE_WITH_TIMEOUT(done.size(),1,3000);
            QVERIFY2(done[0][0].toBool(),qPrintable(done[0][1].toString()));
            QCOMPARE(wire.written.value(useB?0x50000:0x10000),useB?b:a);
            QVERIFY(wire.requests.contains(QByteArray::fromHex("3101ff01")));
        }
    }
    void t009ArchiveArtifacts(){
        const QString root=qEnvironmentVariable("SIMPLECN_T009_ROOT");
        if(root.isEmpty())QSKIP("Set SIMPLECN_T009_ROOT to extracted frozen firmware artifacts");
        struct Item{const char *path;quint32 kind;bool pair;};
        for(const Item item:{Item{"Delivery/Calibration/calib",ROM_MARKER_CAL,false},
            {"Delivery/S32K144_FlashDriver_IAR/driver",ROM_MARKER_DRIVER,false},
            {"Private/Images/Output/S32K144_App_IAR/app",ROM_MARKER_APP,false},
            {"Private/Images/Output/S32K144_Boot_IAR/A/boot-a",ROM_MARKER_BOOT,false},
            {"Private/Images/Output/S32K144_Boot_IAR/B/boot-b",ROM_MARKER_BOOT,false},
            {"Private/Images/Output/S32K144_Boot_IAR/boot-ab",ROM_MARKER_BOOT,true}}){
            FirmwareImage f;QString e;quint32 kind;QVector<Segment> parts;page::Inspection info;
            QVERIFY2(FirmwareImage::load(root+"/"+item.path+".bin",0,f,e),qPrintable(e));
            QVERIFY(page::inspect(f,kind,parts,e,&info));QCOMPARE(kind,item.kind);QCOMPARE(info.paired,item.pair);
            for(const auto &crc:info.integrity){QCOMPARE(crc.information,page::CrcState::Match);QCOMPARE(crc.body,page::CrcState::Match);}
            if(!item.pair){
                FirmwareImage hex;QVERIFY(FirmwareImage::load(root+"/"+item.path+".hex",0,hex,e));
                QCOMPARE(hex.segments.size(),1);QCOMPARE(hex.segments[0].data,f.segments[0].data);
                QVERIFY(page::inspect(hex,kind,parts,e,&info));QCOMPARE(kind,item.kind);
                for(const auto &crc:info.integrity){QCOMPARE(crc.information,page::CrcState::Match);QCOMPARE(crc.body,page::CrcState::Match);}
            }
        }
    }
    void t010DecodedHex(){
        const QString root=qEnvironmentVariable("SIMPLECN_T010_ROOT");
        if(root.isEmpty())QSKIP("Set SIMPLECN_T010_ROOT to the frozen T010 tree");
        for(const auto name:{"Output/S32K144_App_CAN_LIN_IAR/A/app-a","Output/S32K144_App_CAN_LIN_IAR/B/app-b",
                            "Delivery/Calibration/calib","Delivery/S32K144_FlashDriver_IAR/driver"}){
            FirmwareImage f,hex;QString e;quint32 kind;QVector<Segment> parts;page::Inspection info;
            QVERIFY2(FirmwareImage::load(root+"/"+name+".bin",0,f,e),qPrintable(e));
            QVERIFY2(FirmwareImage::load(root+"/"+name+".hex",0,hex,e),qPrintable(e));
            QCOMPARE(hex.segments.size(),1);QCOMPARE(hex.segments[0].data,f.segments[0].data);
            QVERIFY(page::inspect(hex,kind,parts,e,&info));QVERIFY(kind);
            for(const auto &crc:info.integrity){QCOMPARE(crc.information,page::CrcState::Match);QCOMPARE(crc.body,page::CrcState::Match);}
        }
    }
    void frozenArtifacts(){
        const QString root=qEnvironmentVariable("SIMPLECN_PACKAGE_SAMPLES");
        if(root.isEmpty())QSKIP("Set SIMPLECN_PACKAGE_SAMPLES to the user's read-only frozen samples");
        struct Item{const char *path;quint32 kind;bool pair;};
        for(const Item item: {Item{"compare008/008-app.bin",ROM_MARKER_APP,false},
             {"compare008/008-boot-ab.bin",ROM_MARKER_BOOT,true},{"compare008/008-calib.bin",ROM_MARKER_CAL,false},
             {"compare008/008-driver.bin",ROM_MARKER_DRIVER,false},{"compare010/010-app-ab-slots.bin",ROM_MARKER_APP,true},
             {"compare010/010-calib.bin",ROM_MARKER_CAL,false},{"compare010/010-driver.bin",ROM_MARKER_DRIVER,false}}){
            FirmwareImage f;QString e;quint32 kind;QVector<Segment> parts;page::Inspection info;
            QVERIFY2(FirmwareImage::load(root+"/"+item.path,0,f,e),qPrintable(e));
            QVERIFY(page::inspect(f,kind,parts,e,&info));QCOMPARE(kind,item.kind);QCOMPARE(info.paired,item.pair);
            for(const auto &crc:info.integrity){QCOMPARE(crc.information,page::CrcState::Match);QCOMPARE(crc.body,page::CrcState::Match);}
        }
    }
};
QTEST_GUILESS_MAIN(PackageContract)
#include "test_package_contract.moc"
