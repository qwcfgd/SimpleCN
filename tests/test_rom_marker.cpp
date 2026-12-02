#include <QtTest>
#include "RomMarkerFixture.h"
#include "protocol/T008Target.h"
#include "protocol/PagePackage.h"
#include "protocol/SimulatedUdsEcu.h"
using namespace boot;
class MarkerWire final:public DiagnosticTransport {
public:
    SimulatedUdsEcu ecu;bool corruptFinalApp=false;
    explicit MarkerWire(const FlashProfile &profile):ecu(profile){ecu.maxBlockLength=1026;ecu.t008BootSelection=true;ecu.setMemory(0x5000,marker_fixture::boot());ecu.setMemory(0x15000,marker_fixture::app());ecu.setMemory(0x7e000,marker_fixture::calib());}
    bool send(const QByteArray &p,QString &error)override{error.clear();QTimer::singleShot(0,this,[this,p]{
        emit sent();if(corruptFinalApp&&p==QByteArray::fromHex("3101ff01")){auto data=ecu.memory(0x15000);data[4096]=char(quint8(data[4096])^1);ecu.setMemory(0x15000,data);}
        for(const auto &reply:ecu.handle(p))emit received(reply);
    });return true;}
    void cancel()override{}int maximumPdu()const override{return 4095;}
};
class RomMarkerTest:public QObject {
    Q_OBJECT
private slots:
    void actualCompilerArtifacts(){
        const auto root=qEnvironmentVariable("T008_MARKER_ARTIFACT_ROOT"),driver=qEnvironmentVariable("T008_MARKER_DRIVER_ROOT");
        if(root.isEmpty()||driver.isEmpty())QSKIP("Set current native artifact roots for read-only validation");
        struct Item{QString path;quint32 base,kind;};
        const QVector<Item> items={{driver+"/driver",0x20001400,ROM_MARKER_DRIVER},{root+"/app/app",0x15000,ROM_MARKER_APP},
            {root+"/boot-a/boot-a",0x5000,ROM_MARKER_BOOT},{root+"/boot-b/boot-b",0x6d000,ROM_MARKER_BOOT},{root+"/calib/calib",0x7e000,ROM_MARKER_CAL}};
        QString e;QVector<QPair<Segment,quint32>> selected;
        for(const auto &item:items){FirmwareImage bin,hex;RomMarker marker;
            QVERIFY2(FirmwareImage::load(item.path+".bin",item.base,bin,e),qPrintable(e));
            QVERIFY2(FirmwareImage::load(item.path+".hex",item.base,hex,e),qPrintable(e));
            QCOMPARE(bin.segments.size(),1);QCOMPARE(hex.segments.size(),1);QCOMPARE(bin.segments[0].data,hex.segments[0].data);QCOMPARE(hex.segments[0].address,item.base);
            QVERIFY2(FirmwareImage::validateMarker(bin.segments[0],item.kind,marker,e),qPrintable(e));selected.append({bin.segments[0],item.kind});
            if(item.kind==ROM_MARKER_DRIVER)QVERIFY2(t008::validateCurrentDriver(bin,false,e),qPrintable(e));
            if(item.kind==ROM_MARKER_APP){t008::Plan p;QVERIFY2(t008::completeApplication(bin,0x15000,0x57000,false,0,p,e),qPrintable(e));QCOMPARE(p.version,QByteArray("T008A0001"));QCOMPARE(p.application[0].data,bin.segments[0].data);}
            if(item.kind==ROM_MARKER_BOOT){QVector<Segment> a,b;
                if(item.base==0x6d000){
                    // A single Boot BIN uses the configured destination, even if linked elsewhere.
                    QVERIFY2(FirmwareImage::planSlots(bin,0x5000,0x6d000,true,0xf000,a,b,e),qPrintable(e));
                    QCOMPARE(a.first().address,quint32(0x5000));
                    QVERIFY2(FirmwareImage::planSlots(bin,item.base,0,false,0xf000,a,b,e),qPrintable(e));
                }else QVERIFY2(FirmwareImage::planSlots(bin,0x5000,0x6d000,true,0xf000,a,b,e),qPrintable(e));
                QCOMPARE(a.size()+b.size(),1);QCOMPARE((a.isEmpty()?b:a).first().data,bin.segments[0].data);
                QVERIFY2(FirmwareImage::planSlots(hex,0x5000,0x6d000,true,0xf000,a,b,e),qPrintable(e));
                QCOMPARE(a.first().address,item.base);QCOMPARE(a.first().data,bin.segments[0].data);
            }
        }
        QVERIFY2(FirmwareImage::validateMarkerSet(selected,e),qPrintable(e));
        FirmwareImage bundle;QVERIFY2(FirmwareImage::loadBootBundle(root+"/boot-ab/boot-ab.bin",bundle,e),qPrintable(e));QCOMPARE(FirmwareImage::identify(bundle),FirmwareImage::Kind::BootBundle);
        QVector<Segment> a,b;QVERIFY2(FirmwareImage::planSlots(bundle,0x5000,0x6d000,true,0xf000,a,b,e),qPrintable(e));QCOMPARE(a.first().data.size(),0xf000);QCOMPARE(b.first().data.size(),0xf000);
    }
    void variableAppHeaders_data(){
        QTest::addColumn<int>("prefix");
        for(const int size:{1024,2048,4096,8192,16384})
            QTest::newRow(qPrintable(QString::number(size)))<<size;
    }
    void variableAppHeaders(){
        QFETCH(int,prefix);
        auto bytes=marker_fixture::descriptorApp(prefix,0,0x15000);
        RomMarker marker{};
        QString error;
        QVERIFY2(FirmwareImage::validateMarker({0x15000,bytes},ROM_MARKER_APP,marker,error),qPrintable(error));
        QCOMPARE(marker.imageBytes,quint32(bytes.size()));
        bytes[prefix+8]=char(bytes.at(prefix+8)^1);
        QVERIFY(!FirmwareImage::validateMarker({0x15000,bytes},ROM_MARKER_APP,marker,error));
    }
    void variableNonAppHeaders_data(){
        QTest::addColumn<int>("prefix");
        QTest::addColumn<quint32>("role");
        for(const auto kind:{ROM_MARKER_DRIVER,ROM_MARKER_BOOT,ROM_MARKER_CAL})
            for(const int prefix:{1024,2048,4096,8192,16384})
                QTest::newRow(qPrintable(QString("%1-%2").arg(kind).arg(prefix)))<<prefix<<quint32(kind);
    }
    void variableNonAppHeaders(){
        QFETCH(int,prefix);
        QFETCH(quint32,role);
        const int body=role==ROM_MARKER_DRIVER?160:prefix;
        QByteArray bytes(prefix,char(0xff));
        bytes+=QByteArray(body,char(0xb4));
        marker_fixture::seal(bytes,role,"AST1","20261010",prefix);
        const int tag=role==ROM_MARKER_DRIVER?0:prefix==4096?int(ROM_MARKER_APP_OFFSET):prefix-64;
        RomMarker marker{};
        QString error;
        QVERIFY2(FirmwareImage::validateMarker({0,bytes},role,marker,error),qPrintable(error));
        QCOMPARE(marker.imageBytes,quint32(bytes.size()));
        if(role==ROM_MARKER_DRIVER && prefix!=1024){
            auto dirtyPadding=bytes;
            dirtyPadding[64]=0;
            QVERIFY(!FirmwareImage::validateMarker({0,dirtyPadding},role,marker,error));
        }
        auto badTag=bytes;
        badTag[tag+60]=char(badTag.at(tag+60)^1);
        QVERIFY(!FirmwareImage::validateMarker({0,badTag},role,marker,error));
        bytes[prefix+8]=char(bytes.at(prefix+8)^1);
        QVERIFY(!FirmwareImage::validateMarker({0,bytes},role,marker,error));
    }
    void ambiguousHeadersStopInspection(){
        auto bytes=marker_fixture::calib();
        marker_fixture::seal(bytes,ROM_MARKER_DRIVER);
        FirmwareImage image;
        image.binary=true;
        image.segments={{0,bytes}};
        quint32 role=0;
        QVector<Segment> parts;
        page::Inspection details;
        QString error;
        QVERIFY(!page::inspect(image,role,parts,error,&details));
        QCOMPARE(details.issue,PackageIssue::AmbiguousLayout);
        QVERIFY(parts.isEmpty());
    }
    void bmsCalibChecksDescriptorAndUncommittedHeader(){
        const auto valid=marker_fixture::bmsCalib();
        RomMarker marker{};
        QString error;
        QVERIFY2(FirmwareImage::validateMarker({0,valid},ROM_MARKER_CAL,marker,error),qPrintable(error));
        for(const int offset:{24,28,0x7bc}){
            auto invalid=valid;
            invalid[offset]=char(invalid.at(offset)^1);
            QVERIFY(!FirmwareImage::validateMarker({0,invalid},ROM_MARKER_CAL,marker,error));
        }
    }
    void bmsVariableHeaders_data(){variableAppHeaders_data();}
    void bmsVariableHeaders(){
        QFETCH(int,prefix);
        const auto project=QByteArray(ROM_MARKER_BMS_PROJECT);
        QByteArray driver(prefix,char(0xff));
        driver+=marker_fixture::bmsDriver().mid(1024);
        marker_fixture::seal(driver,ROM_MARKER_DRIVER,"1PT1","20261201",prefix,project);

        const auto original=marker_fixture::bmsCalib();
        QByteArray calib(prefix,char(0xff));
        calib.replace(0,28,original.left(28));
        calib+=original.mid(2048);
        marker_fixture::seal(calib,ROM_MARKER_CAL,"1PT1","20261201",prefix,project);

        const int bmsBodyBytes=6*1024;
        auto app=marker_fixture::descriptorApp(prefix,1,0x08020800,true);
        app=app.left(prefix)+app.mid(prefix).leftJustified(bmsBodyBytes,'x',true);
        marker_fixture::put32(app,8,quint32(bmsBodyBytes));
        marker_fixture::put32(app,prefix,0x20002600u);
        marker_fixture::seal(app,ROM_MARKER_APP,"1PT1","20261201",prefix,project);
        for(const auto &part:QVector<QPair<quint32,QByteArray>>{
                {ROM_MARKER_DRIVER,driver},{ROM_MARKER_APP,app},{ROM_MARKER_CAL,calib}}){
            QString error;
            RomMarker marker{};
            QVERIFY2(FirmwareImage::validateMarker({0,part.second},part.first,marker,error),qPrintable(error));
            QCOMPARE(marker.imageBytes,quint32(part.second.size()));
            auto damaged=part.second;
            damaged[prefix+8]=char(damaged.at(prefix+8)^1);
            QVERIFY(!FirmwareImage::validateMarker({0,damaged},part.first,marker,error));
        }
        auto app008=marker_fixture::app();
        const auto body=app008.mid(4096);
        app008=app008.left(88).leftJustified(prefix,char(0xff))+body;
        marker_fixture::seal(app008,ROM_MARKER_APP,"AST1","20261201",prefix);
        QString error;
        RomMarker marker{};
        QVERIFY2(FirmwareImage::validateMarker({0,app008},ROM_MARKER_APP,marker,error),qPrintable(error));
    }
    void dateTraceIsIndependentOfCompatibility(){
        const int prefix=2048;
        const int tag=prefix-ROM_MARKER_BYTES;
        auto a=marker_fixture::descriptorApp(prefix,0,0x08005800,true);
        auto b=marker_fixture::descriptorApp(prefix,1,0x08020800,true);
        const auto updateTagCrc=[&](QByteArray &member){
            marker_fixture::putBe32(member,tag+60,crc32(member.mid(tag,60)));
        };
        a.replace(tag+20,12,"3C7820261129");
        b.replace(tag+20,12,"D6D720261201");
        updateTagCrc(a);
        updateTagCrc(b);
        QString error;
        FirmwareImage image;
        image.binary=true;
        image.segments={{0,a+b}};
        quint32 kind=0;
        QVector<Segment> members;
        QVERIFY2(page::inspect(image,kind,members,error),qPrintable(error));
        QCOMPARE(kind,quint32(ROM_MARKER_APP));
        QCOMPARE(members.size(),2);
        b[tag+19]='2';
        updateTagCrc(b);
        image.segments={{0,a+b}};
        QVERIFY(!page::inspect(image,kind,members,error));
    }
    void ignoresInvalidEarlierCandidate(){
        auto bytes=marker_fixture::app();
        marker_fixture::seal(bytes,ROM_MARKER_APP,"AST1","20261010",1024);
        marker_fixture::seal(bytes,ROM_MARKER_APP);
        RomMarker marker{};
        QString error;
        QVERIFY2(FirmwareImage::validateMarker({0x15000,bytes},ROM_MARKER_APP,marker,error),qPrintable(error));
    }
    void scansEachMemberIndependently(){
        const auto a=marker_fixture::descriptorApp(1024,0,0x15000);
        const auto b=marker_fixture::descriptorApp(8192,1,0x49000);
        FirmwareImage image;
        image.binary=true;
        image.segments={{0,a+b}};
        QVector<Segment> primary,alternate;
        QString error;
        QVERIFY2(FirmwareImage::planSlots(image,0x15000,0x49000,true,0x34000,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary.first().data,a);
        QCOMPARE(alternate.first().data,b);
        image.segments[0].data=b+a;
        QVERIFY(!FirmwareImage::planSlots(image,0x15000,0x49000,true,0x34000,primary,alternate,error));
    }
    void bmsPlanUsesConfiguredDestinations(){
        constexpr quint32 slotA=0x08006800,slotB=0x08022800,eraseBytes=110*1024;
        const auto a=marker_fixture::descriptorApp(2048,0,0x08005800,true);
        auto b=marker_fixture::descriptorApp(2048,1,0x08020800,true);
        marker_fixture::seal(b,ROM_MARKER_APP,"1PT1","20261011",2048,ROM_MARKER_BMS_PROJECT);
        FirmwareImage image;
        image.binary=false;
        image.segments={{0x08005800,a},{0x08020800,b}};
        QVector<Segment> primary,alternate;
        QString error;
        QVERIFY2(FirmwareImage::planSlots(image,slotA,slotB,true,eraseBytes,primary,alternate,error),
                 qPrintable(error));
        QCOMPARE(primary.first().address,slotA);
        QCOMPARE(alternate.first().address,slotB);
        QCOMPARE(primary.first().data,a);
        QCOMPARE(alternate.first().data,b);
    }
    void bmsCompiledPackages(){
        const auto root=qEnvironmentVariable("GD32MBMS_ROM_ARTIFACT_ROOT");
        if(root.isEmpty())QSKIP("Set GD32MBMS_ROM_ARTIFACT_ROOT to a snapshot of BMS Output/TestOnly");
        constexpr quint32 A=0x08005800,B=0x08020800,SlotBytes=0x1a800;
        QString error;
        QVector<QByteArray> expected;
        for(const auto &slot:QVector<QPair<QString,quint32>>{{"a",A},{"b",B}}){
            FirmwareImage binary,hex;
            const auto path=root+"/Targets/app-"+slot.first+"/app-"+slot.first+".";
            QVERIFY2(FirmwareImage::load(path+"bin",slot.second,binary,error),qPrintable(error));
            QVERIFY2(FirmwareImage::load(path+"hex",slot.second,hex,error),qPrintable(error));
            QCOMPARE(hex.segments.size(),1);
            QCOMPARE(hex.segments.first().address,slot.second);
            QCOMPARE(binary.segments.first().data,hex.segments.first().data);
            expected.append(binary.segments.first().data);
            QVector<Segment> primary,alternate;
            QVERIFY2(FirmwareImage::planSlots(binary,A,B,true,SlotBytes,primary,alternate,error),qPrintable(error));
            QCOMPARE(primary.first().address,slot.second);
        }
        FirmwareImage image;
        QVERIFY2(FirmwareImage::load(root+"/Online/app-ab-slots.bin",A,image,error),qPrintable(error));
        QVector<Segment> primary,alternate;
        QVERIFY2(FirmwareImage::planSlots(image,A,B,true,SlotBytes,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary.first().data,expected.first());
        QCOMPARE(alternate.first().data,expected.last());
        QCOMPARE(primary.first().data.size(),79872);
        QCOMPARE(alternate.first().data.size(),79872);
        QVERIFY2(FirmwareImage::planSlots(image,A,0,false,SlotBytes,primary,alternate,error),qPrintable(error));
        QCOMPARE(primary.first().data,expected.first());
        QVERIFY(alternate.isEmpty());

        FirmwareImage driver,calibBin,calibHex;
        QVERIFY2(FirmwareImage::load(root+"/Online/flashdriver.bin",0x20001400,driver,error),qPrintable(error));
        QCOMPARE(FirmwareImage::identify(driver),FirmwareImage::Kind::Driver);
        QCOMPARE(driver.size,qint64(1184));
        QVERIFY2(FirmwareImage::loadCalibration(root+"/Recovery/calib.bin",0x0803b800,6144,calibBin,error),qPrintable(error));
        QVERIFY2(FirmwareImage::loadCalibration(root+"/Recovery/calib.hex",0x0803b800,6144,calibHex,error),qPrintable(error));
        QCOMPARE(calibBin.size,qint64(6144));
        QCOMPARE(calibHex.segments.first().data,calibBin.segments.first().data);
    }
    void bootSlotGeometry_data(){
        QTest::addColumn<int>("bytes");QTest::addColumn<quint32>("alternate");
        QTest::addColumn<int>("secondBytes");
        QTest::newRow("equal length")<<0x15000<<quint32(0x68000)<<0x15000;
        QTest::newRow("different lengths")<<0x13000<<quint32(0x68000)<<0x14000;
    }
    void bootSlotGeometry(){
        QFETCH(int,bytes);QFETCH(quint32,alternate);QFETCH(int,secondBytes);
        const auto first=marker_fixture::boot(0x5000,"AST1",bytes),second=marker_fixture::boot(alternate,"AST1",secondBytes);
        RomMarker marker;QString error;
        QVERIFY2(FirmwareImage::validateMarker({0x5000,first},ROM_MARKER_BOOT,marker,error),qPrintable(error));
        QCOMPARE(marker.imageBytes,quint32(bytes));
        FirmwareImage bundle;bundle.binary=true;bundle.segments={{0x5000,first+second}};
        QVector<Segment> a,b;QVERIFY2(FirmwareImage::planSlots(bundle,0x5000,alternate,true,bytes,a,b,error),qPrintable(error));
        QCOMPARE(a.first().data,first);QCOMPARE(b.first().data,second);
        auto corrupt=second;corrupt[secondBytes-1]=char(quint8(corrupt[secondBytes-1])^1);
        QVERIFY(!FirmwareImage::validateMarker({alternate,corrupt},ROM_MARKER_BOOT,marker,error));
        auto wrongLength=first;wrongLength[ROM_MARKER_APP_OFFSET+39]='1';
        marker_fixture::putBe32(wrongLength,ROM_MARKER_APP_OFFSET+60,crc32(wrongLength.mid(ROM_MARKER_APP_OFFSET,60)));
        QVERIFY(!FirmwareImage::validateMarker({0x5000,wrongLength},ROM_MARKER_BOOT,marker,error));
    }
    void didVersionIsIndependentOfMarker(){
        auto a=marker_fixture::app(),b=a;marker_fixture::seal(b,ROM_MARKER_APP,"AST1","20261011");
        FirmwareImage first,second;first.segments={{0x15000,a}};second.segments={{0x15000,b}};
        t008::Plan x,y;QString e;QVERIFY(t008::images(first,{},x,e));QVERIFY(t008::images(second,{},y,e));
        QVERIFY(x.hasAppVersion);QCOMPARE(x.version,QByteArray("T008A0001"));QCOMPARE(y.version,x.version);
        QVERIFY(a.mid(ROM_MARKER_APP_OFFSET+24,8)!=b.mid(ROM_MARKER_APP_OFFSET+24,8));
        second.segments[0].data.replace(46,9,"T008A0002");QVERIFY(t008::images(second,{},y,e));QCOMPARE(y.version,QByteArray("T008A0002"));
    }
    void bootBodyEndIsCovered(){auto d=marker_fixture::boot();d[0xebff]=char(quint8(d[0xebff])^1);RomMarker m;QString e;QVERIFY(!FirmwareImage::validateMarker({0x5000,d},ROM_MARKER_BOOT,m,e));}
    void crc32Vector(){QCOMPARE(crc32("123456789"),quint32(0xcbf43926));}
    void coverage_data(){QTest::addColumn<quint32>("kind");for(auto k:{ROM_MARKER_DRIVER,ROM_MARKER_APP,ROM_MARKER_BOOT,ROM_MARKER_CAL})QTest::newRow(qPrintable(QString::number(k)))<<quint32(k);}
    void coverage(){QFETCH(quint32,kind);auto d=kind==ROM_MARKER_DRIVER?marker_fixture::driver():kind==ROM_MARKER_APP?marker_fixture::app():kind==ROM_MARKER_BOOT?marker_fixture::boot():marker_fixture::calib();RomMarker marker;QString e;
        QVERIFY2(FirmwareImage::validateMarker({0,d},kind,marker,e),qPrintable(e));QCOMPARE(marker.imageBytes,quint32(d.size()));QCOMPARE(QByteArray(reinterpret_cast<const char *>(marker.version),8),QByteArray("AST10000"));
        const int body=kind==ROM_MARKER_DRIVER?1024:4096;d[body]=char(quint8(d[body])^1);QVERIFY(!FirmwareImage::validateMarker({0,d},kind,marker,e));}
    void protectedLength(){auto d=marker_fixture::app();const int at=ROM_MARKER_APP_OFFSET;d[at+39]='1';marker_fixture::putBe32(d,at+60,crc32(d.mid(at,60)));RomMarker m;QString e;QVERIFY(!FirmwareImage::validateMarker({0x15000,d},ROM_MARKER_APP,m,e));}
    void stageMatching(){auto a=marker_fixture::app(),b=marker_fixture::calib("AST2");RomMarker x,y;QString e;QVERIFY(FirmwareImage::validateMarker({0x15000,a},ROM_MARKER_APP,x,e));QVERIFY(FirmwareImage::validateMarker({0x7e000,b},ROM_MARKER_CAL,y,e));QVERIFY(!RomMarker_Match(&x,&y));}
    void separateBootSlots(){const auto a=marker_fixture::boot(0x5000),b=marker_fixture::boot(0x6d000);FirmwareImage f;f.binary=true;f.segments={{0x5000,a+b}};QVector<Segment> x,y;QString e;QVERIFY2(FirmwareImage::planSlots(f,0x5000,0x6d000,true,0xf000,x,y,e),qPrintable(e));QCOMPARE(x.first().data,a);QCOMPARE(y.first().data,b);RomMarker ma,mb;QVERIFY(FirmwareImage::validateMarker(x.first(),ROM_MARKER_BOOT,ma,e));QVERIFY(FirmwareImage::validateMarker(y.first(),ROM_MARKER_BOOT,mb,e));QVERIFY(ma.bodyCrc!=mb.bodyCrc);}
    void markedDriverControlIsNotLegacyAbi(){
        FirmwareImage image;image.segments={{0x20001400,marker_fixture::driver()}};QString error;
        QVERIFY2(t008::validateCurrentDriver(image,true,error,11),qPrintable(error));
        QVERIFY(t008::validateCurrentDriver(image,false,error));


        const auto good=image.segments[0].data;
        for(int offset:{74,76,78}){
            image.segments[0].data=good;image.segments[0].data[offset]=1;
            marker_fixture::seal(image.segments[0].data,ROM_MARKER_DRIVER);
            QVERIFY(!t008::validateCurrentDriver(image,true,error,11));
            QVERIFY(!t008::validateCurrentDriver(image,false,error));
        }
        image.segments[0].data=good;image.segments[0].data[1024]=char(quint8(image.segments[0].data[1024])^1);
        QVERIFY(!t008::validateCurrentDriver(image,true,error,11));
    }
    void driverEntries(){FirmwareImage f;f.segments={{0x20001400,marker_fixture::driver()}};QString e;QVERIFY2(t008::validateCurrentDriver(f,false,e),qPrintable(e));marker_fixture::put32(f.segments[0].data,96,0x900);marker_fixture::seal(f.segments[0].data,ROM_MARKER_DRIVER);QVERIFY(!t008::validateCurrentDriver(f,false,e));}
    void reservedControlFieldsRejectLegacyVersionBytes(){FirmwareImage f;auto data=marker_fixture::driver();data[74]=char(0xff);data[76]=char(0xff);marker_fixture::seal(data,ROM_MARKER_DRIVER);f.segments={{0x20001400,data}};QString e;QVERIFY(!t008::validateCurrentDriver(f,false,e));}
    void badMarkerNeverUsesLegacyIdentification(){FirmwareImage f;auto data=marker_fixture::app();data[4096]=char(quint8(data[4096])^1);f.segments={{0x15000,data}};QCOMPARE(FirmwareImage::identify(f),FirmwareImage::Kind::Unknown);}
    void unrecognizedProjectIsNotIdentified(){FirmwareImage f;auto data=marker_fixture::app();data[ROM_MARKER_APP_OFFSET]='X';f.segments={{0x15000,data}};QVERIFY(!FirmwareImage::hasCurrentMarker(f));QCOMPARE(FirmwareImage::identify(f),FirmwareImage::Kind::Unknown);RomMarker m;QString e;QVERIFY(!FirmwareImage::validateMarker(f.segments[0],ROM_MARKER_APP,m,e));}
    void dependencyActivation_data(){QTest::addColumn<bool>("corrupt");QTest::newRow("verified")<<false;QTest::newRow("flash-corruption")<<true;}
    void dependencyActivation(){QFETCH(bool,corrupt);FlashProfile p;p.target="s32k144-t008-t009-v2";p.flow="boot";p.stepEnabled["pre1003"]=true;p.bootEraseLength=0xf000;p.bootBBase=0x6d000;p.applicationEraseBase=0x15000;p.applicationEraseLength=0x57000;p.resetWaitMs=0;
        MarkerWire wire(p);wire.corruptFinalApp=corrupt;SessionOptions options;options.p2Ms=10;UdsSession session(wire,options);FlashJob job(session,p,std::make_unique<SimulationKey>());QSignalSpy done(&job,&FlashJob::finished);
        FirmwareImage app,driver,boot,cal;app.segments={{0x15000,marker_fixture::app()}};driver.segments={{0x20001400,marker_fixture::driver()}};boot.binary=true;boot.segments={{0x5000,marker_fixture::boot()+marker_fixture::boot(0x6d000)}};cal.segments={{0x7e000,marker_fixture::calib()}};QString error;
        QVERIFY2(job.start(app,driver,boot,cal,error),qPrintable(error));QTRY_VERIFY_WITH_TIMEOUT(!done.isEmpty(),10000);QCOMPARE(done.first().first().toBool(),!corrupt);QCOMPARE(wire.ecu.activeBootAddress,corrupt?quint32(0x5000):quint32(0x6d000));QCOMPARE(wire.ecu.resets,corrupt?0:1);
    }
};
QTEST_GUILESS_MAIN(RomMarkerTest)
#include "test_rom_marker.moc"
