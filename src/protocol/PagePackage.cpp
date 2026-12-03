#include "PagePackage.h"
#include <QDate>
#include <QtEndian>
#include <algorithm>

namespace boot::page {
namespace {
constexpr int Page=4096;
constexpr int DriverPrefix=1024;
constexpr int HeaderSizes[]={DriverPrefix,2048,Page,8192};
constexpr int PageMarker=ROM_MARKER_APP_OFFSET;
constexpr int MarkerBytes=ROM_MARKER_BYTES;

struct Candidate {
    int offset;
    int length;
    int marker;
    int headerBytes;
    quint32 kind;
};

bool reject(QString &error, const QString &why)
{
    error=QStringLiteral("S32K144 package · ")+why;
    return false;
}

bool filled(const QByteArray &data, int first, int end, char value)
{
    return std::all_of(data.cbegin()+first,data.cbegin()+end,[value](char c){return c==value;});
}

quint32 roleAt(const QByteArray &data, int at)
{
    if(at<0 || at>data.size()-MarkerBytes)return 0;
    return RomMarker_Kind(reinterpret_cast<const quint8 *>(data.constData()+at+8));
}

int lengthAt(const QByteArray &data, int at)
{
    quint32 length=0;
    for(int i=at+32;i<at+40;++i){
        const int digit=RomMarker_Hex(quint8(data.at(i)));
        if(digit<0)return 0;
        length=(length<<4)|quint32(digit);
    }
    return length<=quint32(data.size())?int(length):0;
}

bool legacyAt(const QByteArray &data, int at)
{
    if(!roleAt(data,at) || !filled(data,at+32,at+40,'0'))return false;
    return std::all_of(data.cbegin()+at+40,data.cbegin()+at+48,
        [](char c){return RomMarker_Hex(quint8(c))>=0;});
}

QVector<Candidate> candidates(const QByteArray &data, int start)
{
    QVector<Candidate> result;
    const auto add=[&](int marker, int bodyStart, bool driver){
        const auto kind=roleAt(data,marker);
        if(!kind || driver!=(kind==ROM_MARKER_DRIVER))return;
        const int length=lengthAt(data,marker);
        if(length<=bodyStart || length>data.size()-start)return;
        result.append({start,length,marker,bodyStart,kind});
    };
    add(start,DriverPrefix,true);
    add(start+PageMarker,Page,false);
    // Preserve the original layouts, including their validation diagnostics.
    if(result.isEmpty()){
        for(int headerBytes:HeaderSizes){
            if(headerBytes>=data.size()-start)break;
            if(headerBytes!=Page)add(start+headerBytes-DriverPrefix,headerBytes,false);
        }
    }
    return result;
}

bool compatiblePair(const Candidate &first, const Candidate &second)
{
    return first.kind==second.kind &&
        (first.kind==ROM_MARKER_APP || first.kind==ROM_MARKER_BOOT);
}

QVector<Candidate> membersIn(const QByteArray &data)
{
    QVector<Candidate> found;
    for(const auto &first:candidates(data,0)){
        QVector<Candidate> group;
        if(first.length==data.size())group={first};
        else{
            for(const auto &second:candidates(data,first.length)){
                if(!compatiblePair(first,second) || first.length+second.length!=data.size())continue;
                if(!group.isEmpty())return {};
                group={first,second};
            }
        }
        if(group.isEmpty())continue;
        if(!found.isEmpty())return {};
        found=group;
    }
    return found;
}

bool versionChar(char ch)
{
    return (ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9');
}

bool validate(const QByteArray &data, const Candidate &c, RomMarker &marker, QString &error,
              Inspection *details=nullptr)
{
    const auto *tag=data.constData()+c.marker;
    const auto *raw=reinterpret_cast<const quint8 *>(tag);
    const auto failure=[&](PackageIssue issue,const QString &why){
        if(details)details->issue=issue;
        return reject(error,why);
    };
    const int decoded=RomMarker_Decode(raw,&marker);
    if(decoded==ROM_MARKER_FOREIGN_PROJECT){
        const QByteArray actual(tag,ROM_MARKER_PROJECT_BYTES);
        const auto readable=std::all_of(actual.cbegin(),actual.cend(),
            [](char ch){return ch>=0x21 && ch<=0x7e;});
        const auto project=readable?QString::fromLatin1(actual):
            QStringLiteral("0x")+QString::fromLatin1(actual.toHex().toUpper());
        const bool known=std::all_of(actual.cbegin(),actual.cend(),versionChar);
        if(details){
            details->unexpectedProject=project.toLatin1();
            // A readable foreign project can coexist with explicitly missing
            // version fields. Its CRC and compatibility with other metadata
            // cannot be established by this parser.
            details->hardwareMissing=known&&!versionChar(tag[16]);
            details->milestoneMissing=known&&!std::all_of(tag+17,tag+20,versionChar);
        }
        return failure(known?PackageIssue::ProjectConflict:PackageIssue::ProjectUnknown,
            QStringLiteral("Project keyword %1, expected %2")
                .arg(project,QString::fromLatin1(ROM_MARKER_PROJECT_KEYWORD)));
    }
    if(!versionChar(tag[16]))return failure(PackageIssue::HardwareUnknown,"Invalid marker version");
    if(!std::all_of(tag+17,tag+20,versionChar))
        return failure(PackageIssue::MilestoneUnknown,"Invalid marker version");
    if(decoded!=0){
        const auto issue=RomMarker_Crc32(raw,60u)!=RomMarker_Read32(raw+60u)
            ?PackageIssue::ConfigChecksum:PackageIssue::TypeUnknown;
        return failure(issue,"Invalid CRC32 marker");
    }
    const QByteArray date(reinterpret_cast<const char *>(marker.date),8);
    if(!QDate::fromString(QString::fromLatin1(date),QStringLiteral("yyyyMMdd")).isValid())
        return reject(error,"Invalid marker date");
    for(int i=4;i<8;++i){
        if(RomMarker_Hex(marker.version[i])<0)return reject(error,"Invalid marker version");
    }
    const int begin=c.offset+c.headerBytes;
    const int end=c.offset+c.length;
    const auto matchesBody=[&](int headerBytes){
        return headerBytes<c.length && crc32(QByteArray::fromRawData(
            data.constData()+c.offset+headerBytes,c.length-headerBytes))==marker.bodyCrc;
    };
    bool bodyMatches=matchesBody(c.headerBytes);
    // The driver tag stays at byte zero. Its body CRC identifies the header size.
    if(!bodyMatches && c.kind==ROM_MARKER_DRIVER){
        for(int headerBytes:HeaderSizes){
            if(headerBytes!=DriverPrefix && matchesBody(headerBytes)){bodyMatches=true;break;}
        }
    }
    if(!bodyMatches)
        return failure(PackageIssue::BodyChecksum,"Body CRC32 mismatch");

    const bool t010App=c.kind==ROM_MARKER_APP && data.mid(c.offset,8)=="T010APP1";
    if(t010App){
        const auto *descriptor=reinterpret_cast<const quint8 *>(data.constData()+c.offset);
        if(qFromLittleEndian<quint32>(descriptor+8)!=quint32(c.length-c.headerBytes) ||
           qFromLittleEndian<quint16>(descriptor+12)>999 || descriptor[87]>1 ||
           !filled(data,c.offset+88,c.marker,char(0xff)))
            return reject(error,"Invalid T010 App descriptor");
        for(const int at:{14,30,46}){
            const auto field=data.mid(c.offset+at,at==46?9:16);
            const int nul=field.indexOf(char(0));
            const int n=nul>=0?nul:int(field.size());
            if(!n || !filled(field,n,field.size(),0) ||
               !std::all_of(field.cbegin(),field.cbegin()+n,[](char ch){return ch>=0x20 && ch<=0x7e;}))
                return reject(error,"Invalid T010 App identity");
        }
        for(const int at:{55,71}){
            const int field=c.offset+at;
            if(filled(data,field,field+16,0) || filled(data,field,field+16,char(0xff)) ||
               filled(data,field,field+16,' '))
                return reject(error,"Empty T010 App dependency field");
        }
        if(c.length<c.headerBytes+8)return reject(error,"T010 App vector table is incomplete");
        const auto *vectors=descriptor+c.headerBytes;
        const auto stack=qFromLittleEndian<quint32>(vectors);
        if(stack<=0x1fff9000u || stack>0x20001400u || (stack&7u) ||
           !(qFromLittleEndian<quint32>(vectors+4)&1u))
            return failure(PackageIssue::AddressUnknown,"Invalid T010 App vectors");
    }
    if(c.kind==ROM_MARKER_APP || c.kind==ROM_MARKER_BOOT){
        if((end-begin)%Page)return reject(error,"Invalid ROM member page alignment");
        for(int at=begin;at+Page<=end;at+=Page)
            if(filled(data,at,at+Page,char(0xff)))return reject(error,"ROM member contains an erased page");
    }
    return true;
}
}

int appSlot(const QByteArray &data)
{
    if(data.size()<=87 || !data.startsWith("T010APP1"))return -1;
    return int(quint8(data.at(87)));
}

bool readMember(const Segment &segment, RomMarker &marker, QString &error)
{
    const auto members=membersIn(segment.data);
    if(members.size()!=1)return reject(error,"No single CRC32 member");
    return validate(segment.data,members.first(),marker,error);
}

bool inspect(const FirmwareImage &image, quint32 &kind, QVector<Segment> &members,
             QString &error, Inspection *details, const Probe *probe)
{
    kind=0; members.clear(); error.clear();
    Inspection result;
    if(details)*details=result;
    if(image.segments.isEmpty())return true;
    struct Header { quint32 start; int prefix; QByteArray raw; RomMarker tag; };
    // HEX checks operate on decoded target bytes. Never fill holes or relocate them.
    const auto bytesAt=[&](quint32 start,quint32 count){
        for(const auto &s:image.segments){
            if(start>=s.address && quint64(start)+count<=quint64(s.address)+s.data.size())
                return s.data.mid(int(start-s.address),int(count));
        }
        return QByteArray();
    };
    const auto at=[&](quint32 start){
        QVector<Header> found;
        for(const int prefix:HeaderSizes){
            const quint64 address=quint64(start)+prefix-DriverPrefix;
            if(address>0xffffffffULL)continue;
            const auto raw=bytesAt(quint32(address),MarkerBytes);
            const auto role=roleAt(raw,0);
            if(!role || (role==ROM_MARKER_DRIVER && prefix!=DriverPrefix))continue;
            // Role encoding locates a header independently of integrity results.
            RomMarker tag{};
            memcpy(tag.project,raw.constData(),8);
            memcpy(tag.version,raw.constData()+16,8);
            memcpy(tag.date,raw.constData()+24,8);
            tag.kind=role; tag.bodyCrc=readBe(raw.mid(56,4));
            bool valid=true;
            for(int i=32;i<40;++i){
                const int digit=RomMarker_Hex(quint8(raw[i]));
                if(digit<0){valid=false;break;}
                tag.imageBytes=(tag.imageBytes<<4)|quint32(digit);
            }
            if(!valid)tag.imageBytes=0;
            found.append({start,prefix,raw,tag});
        }
        // A later member's header can coincide with a larger page probe. A
        // length smaller than that page cannot describe a member at this origin.
        // Keep a sole damaged-length header recognized for explicit diagnostics.
        if(found.size()>1){
            QVector<Header> possible;
            for(const auto &h:found)if(h.tag.imageBytes>quint32(h.prefix))possible.append(h);
            if(!possible.isEmpty())found=possible;
        }
        return found;
    };
    QVector<Header> heads;
    if(image.binary)heads=at(image.segments.first().address);
    else if(probe){
        heads=at(probe->primary);
        if(probe->hasAlternate && probe->alternate!=probe->primary)heads+=at(probe->alternate);
    }else{
        for(const auto &s:image.segments)heads+=at(s.address);
    }
    if(heads.isEmpty())return true;
    // Multiple candidate layouts at one origin are ambiguous, never guessed.
    for(int i=0;i<heads.size();++i)for(int j=0;j<i;++j)
        if(heads[i].start==heads[j].start)return true;
    const auto first=heads.first();
    const bool pairRole=first.tag.kind==ROM_MARKER_APP || first.tag.kind==ROM_MARKER_BOOT;
    const auto validRange=[&](const Header &h){
        return h.tag.imageBytes>quint32(h.prefix) &&
            bytesAt(h.start,h.tag.imageBytes).size()==h.tag.imageBytes;
    };
    if(image.binary && pairRole && validRange(first)){
        const auto &data=image.segments.first().data;
        const auto key=first.raw.left(56);
        int position=data.indexOf(key,first.prefix-DriverPrefix+1);
        QVector<Header> seconds;
        while(position>=0){
            const qint64 origin=qint64(position)-(first.prefix-DriverPrefix);
            if(origin==first.tag.imageBytes && quint64(first.start)+origin<=0xffffffffULL){
                const auto found=at(first.start+quint32(origin));
                if(found.size()==1 && found.first().raw.left(56)==key && validRange(found.first()) &&
                   quint64(origin)+found.first().tag.imageBytes==quint64(data.size()))seconds+=found;
            }
            position=data.indexOf(key,position+1);
        }
        if(seconds.size()==1)heads+=seconds;
    }
    quint64 total=0;
    for(const auto &s:image.segments)total+=s.data.size();
    result.paired=pairRole && heads.size()==2 && first.prefix==heads[1].prefix &&
        first.raw.left(56)==heads[1].raw.left(56) && validRange(first) && validRange(heads[1]) &&
        quint64(first.tag.imageBytes)+heads[1].tag.imageBytes==total &&
        (quint64(first.start)+first.tag.imageBytes<=heads[1].start ||
         quint64(heads[1].start)+heads[1].tag.imageBytes<=first.start);
    if(!result.paired)heads={first};
    kind=first.tag.kind; result.type=kind; result.issue=PackageIssue::None;
    members=image.segments;
    if(result.paired)members.clear();
    for(const auto &h:heads){
        result.markers.append(h.tag);
        Integrity integrity;
        integrity.type=h.tag.kind;
        integrity.information=crc32(h.raw.left(60))==readBe(h.raw.mid(60,4))?CrcState::Match:CrcState::Mismatch;
        // A declared subrange cannot certify an otherwise unsplit larger file.
        if(validRange(h) && (result.paired || h.tag.imageBytes==total))
            integrity.body=crc32(bytesAt(h.start+h.prefix,h.tag.imageBytes-h.prefix))==h.tag.bodyCrc?
                CrcState::Match:CrcState::Mismatch;
        result.integrity.append(integrity);
        if(result.paired)members.append({h.start,bytesAt(h.start,h.tag.imageBytes)});
    }
    if(details)*details=result;
    return true;
}
}
