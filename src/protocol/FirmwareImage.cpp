#include "FirmwareImage.h"
#include "PagePackage.h"
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QMap>
#include <algorithm>
namespace boot {
QByteArray be32(quint32 n){QByteArray b;for(int i=3;i>=0;--i)b.append(char(n>>(8*i)));return b;}
quint32 readBe(const QByteArray &b){quint32 n=0;for(unsigned char c:b)n=(n<<8)|c;return n;}
quint32 crc32(const QByteArray &b){
    return RomMarker_Crc32(reinterpret_cast<const quint8 *>(b.constData()),quint32(b.size()));
}
bool FirmwareImage::load(const QString &path,quint32 base,FirmwareImage &out,QString &error,PackageIssue *issue){
    out={};error.clear();FirmwareImage result;QFile file(path);
    if(issue)*issue=PackageIssue::None;
    auto fail=[&](const QString &why,PackageIssue category=PackageIssue::TypeUnknown){
        error=why;if(issue)*issue=category;return false;
    };
    if(!file.open(QIODevice::ReadOnly))return fail("Cannot open image: "+file.errorString(),PackageIssue::Io);
    constexpr qint64 limit=64*1024*1024;
    if(file.size()<=0||file.size()>limit)return fail("Image must contain 1..64 MiB");
    const QByteArray raw=file.readAll();
    if(file.error()!=QFileDevice::NoError)return fail(file.errorString(),PackageIssue::Io);
    const auto suffix=QFileInfo(path).suffix().toLower();
    if(suffix=="bin"){
        result.binary=true;
        result.segments.append({base,raw});
    }else if(suffix=="hex"){
        QMap<quint32,QByteArray> records;quint64 upper=0;bool eof=false;int lineNo=0;
        for(QByteArray line:raw.split('\n')){
            ++lineNo;while(line.endsWith('\r'))line.chop(1);
            if(line.isEmpty())continue;
            auto bad=[&](const QString &why,PackageIssue category=PackageIssue::TypeUnknown){
                return fail(QString("HEX line %1: %2").arg(lineNo).arg(why),category);
            };
            if(!line.startsWith(':')||line.size()<11||((line.size()-1)%2))return bad("Invalid record");
            for(int i=1;i<line.size();++i)if(!((line[i]>='0'&&line[i]<='9')||(line[i]>='A'&&line[i]<='F')||(line[i]>='a'&&line[i]<='f')))return bad("Non-hex digit");
            const auto b=QByteArray::fromHex(line.mid(1));const int n=quint8(b[0]);int sum=0;
            if(b.size()!=n+5)return bad("Byte count mismatch");
            for(unsigned char c:b)sum+=c;
            if(sum&255)return bad("Checksum mismatch");
            const quint32 offset=(quint8(b[1])<<8)|quint8(b[2]);const int type=quint8(b[3]);const auto data=b.mid(4,n);
            // Some production linkers append an empty type-08 terminator after the
            // standard EOF record. Accept only that exact, checksum-valid trailer.
            if(eof){if(type==8&&n==0&&!offset)continue;return bad("Data after EOF");}
            if(type==0){
                if(n==0)continue;
                const quint64 start=upper+offset,end=start+n;
                if(offset+quint32(n)>0x10000||end>0x100000000ULL)return bad("Address overflow",PackageIssue::AddressUnknown);
                auto next=records.lowerBound(quint32(start));
                if(next!=records.end()&&quint64(next.key())<end)return bad("Overlapping data",PackageIssue::AddressConflict);
                if(next!=records.begin()){auto prev=next;--prev;if(quint64(prev.key())+quint64(prev.value().size())>start)return bad("Overlapping data",PackageIssue::AddressConflict);}
                records.insert(quint32(start),data);
            }else if(type==1){if(n!=0||offset)return bad("Invalid EOF");eof=true;}
            else if(type==2||type==4){if(n!=2||offset)return bad("Invalid extended address",PackageIssue::AddressUnknown);upper=quint64(readBe(data))<<(type==2?4:16);}
            else if(type==3||type==5){if(n!=4||offset)return bad("Invalid entry address",PackageIssue::AddressUnknown);}
            else return bad("Unsupported record type");
        }
        if(!eof)return fail("HEX EOF missing");
        for(auto it=records.cbegin();it!=records.cend();++it){
            if(!result.segments.isEmpty()&&quint64(result.segments.last().address)+quint64(result.segments.last().data.size())==it.key())result.segments.last().data+=it.value();
            else result.segments.append({it.key(),it.value()});
        }
    }else return fail("Only BIN and Intel HEX are supported");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for(const auto &s:result.segments){result.size+=s.data.size();hash.addData(be32(s.address));hash.addData(be32(quint32(s.data.size())));hash.addData(s.data);}
    if(!result.size)return fail("Image has no data");
    result.sha256=hash.result();out=std::move(result);return true;
}
// The erase span is independent of the source data and is sent to the ECU.
bool FirmwareImage::planSlots(const FirmwareImage &image,quint32 base,quint32 b,bool hasB,quint32 length,QVector<Segment> &primary,QVector<Segment> &alternate,QString &error,PackageIssue *issue,bool single){
    primary.clear();alternate.clear();error.clear();
    if(issue)*issue=PackageIssue::AddressUnknown;
    if(image.segments.isEmpty()){error="Target image is empty";return false;}
    Q_UNUSED(length);
    quint32 kind=0;
    QVector<Segment> members;
    page::Inspection inspection;
    const page::Probe probe{base,b,hasB};
    if(!single&&!page::inspect(image,kind,members,error,&inspection,&probe))return false;
    if(inspection.paired){
        if(!hasB || base==b){
            error="A/B file needs two distinct configured destinations";
            return false;
        }
        auto first=members[0],second=members[1];
        if(image.binary){first.address=base;second.address=b;}
        primary.append(first);alternate.append(second);
    }else{
        for(auto part:image.segments){
            if(image.binary)part.address=base;
            if(!primary.isEmpty() && quint64(primary.last().address)+primary.last().data.size()==part.address)
                primary.last().data+=part.data;
            else primary.append(part);
        }
    }
    if(issue)*issue=PackageIssue::None;
    return true;
}
bool FirmwareImage::loadTarget(const QString &path,quint32 base,quint32 b,bool hasB,quint32 length,FirmwareImage &out,QString &error){
    FirmwareImage parsed;if(!load(path,QFileInfo(path).suffix().compare("bin",Qt::CaseInsensitive)==0?0:base,parsed,error))return false;
    if(parsed.binary){
        parsed.segments[0].address=base;QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(be32(base));hash.addData(be32(quint32(parsed.segments[0].data.size())));hash.addData(parsed.segments[0].data);parsed.sha256=hash.result();
    }
    QVector<Segment> a,alternate;if(!planSlots(parsed,base,b,hasB,length,a,alternate,error))return false;
    // Retain the source format and original bytes for reproducible snapshots.
    out=std::move(parsed);return true;
}
bool FirmwareImage::hasCurrentMarker(const FirmwareImage &image){
    quint32 kind=0;
    QVector<Segment> members;
    QString error;
    page::Inspection details;
    return page::inspect(image,kind,members,error,&details) && kind!=0;
}
bool FirmwareImage::validateMarkerSet(const QVector<QPair<Segment,quint32>> &parts,QString &error,bool){
    RomMarker reference{};
    for(const auto &part:parts){
        RomMarker marker{};
        if(!validateMarker(part.first,part.second,marker,error))return false;
        if(reference.kind && !RomMarker_Match(&reference,&marker)){
            error="Selected ROM package stages differ";
            return false;
        }
        reference=marker;
    }
    error.clear();
    return true;
}
bool FirmwareImage::validateMarker(const Segment &segment,quint32 kind,RomMarker &marker,QString &error){
    if(!page::readMember(segment,marker,error))return false;
    if(marker.kind!=kind){
        error="Selected file has a different package role";
        return false;
    }
    error.clear();
    return true;
}
bool FirmwareImage::validateCalibration(const FirmwareImage &image,quint32 base,quint32 length,QString &error){
    QVector<Segment> primary,alternate;
    if(!planSlots(image,base,0,false,length,primary,alternate,error))return false;
    quint32 kind=0;
    QVector<Segment> members;
    if(!page::inspect(image,kind,members,error))return false;
    if(kind && kind!=ROM_MARKER_CAL){
        error="Selected file has a different package role";
        return false;
    }
    return true;
}
bool FirmwareImage::loadCalibration(const QString &path,quint32 base,quint32 length,FirmwareImage &out,QString &error){
    FirmwareImage image;
    if(!load(path,base,image,error)||!validateCalibration(image,base,length,error))return false;
    out=std::move(image);
    return true;
}
FirmwareImage::Kind FirmwareImage::identify(const FirmwareImage &image){
    quint32 kind=0;
    QVector<Segment> members;
    QString error;
    page::Inspection inspection;
    if(!page::inspect(image,kind,members,error,&inspection))return Kind::Unknown;
    switch(kind){
    case ROM_MARKER_DRIVER:return Kind::Driver;
    case ROM_MARKER_APP:return Kind::Application;
    case ROM_MARKER_CAL:return Kind::Calibration;
    case ROM_MARKER_BOOT:return inspection.paired?Kind::BootBundle:Kind::IncompleteBoot;
    default:return Kind::Unknown;
    }
}
bool FirmwareImage::loadBootBundle(const QString &path,FirmwareImage &out,QString &error){
    FirmwareImage image;
    if(!load(path,0,image,error))return false;
    quint32 kind=0;
    QVector<Segment> members;
    page::Inspection inspection;
    if(!page::inspect(image,kind,members,error,&inspection))return false;
    if(kind!=ROM_MARKER_BOOT || !inspection.paired){
        error="Boot bundle must contain two structurally matching members";
        return false;
    }
    out=std::move(image);
    return true;
}
}
