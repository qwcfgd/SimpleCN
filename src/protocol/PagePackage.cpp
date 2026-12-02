#include "PagePackage.h"
#include <QDate>
#include <QtEndian>
#include <algorithm>

namespace boot::page {
namespace {
constexpr int LegacyPrefix=4096;
constexpr int PackagePrefixes[]={1024,2048,LegacyPrefix,8192,16384};
constexpr int LegacyDriverPrefix=1024;
constexpr int BmsCalibPayloadBytes=4096;
constexpr int BmsAppPageBytes=2048;
constexpr int PageMarker=ROM_MARKER_APP_OFFSET;
constexpr int MarkerBytes=ROM_MARKER_BYTES;

struct Candidate {
    int offset;
    int length;
    int marker;
    int prefix;
    quint32 kind;
};

bool reject(QString &error, const QString &why)
{
    error=QStringLiteral("ROM package · ")+why;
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
    const auto add=[&](int marker, int prefix, quint32 requiredKind){
        if(marker<start || marker>data.size()-MarkerBytes)return;
        const auto kind=roleAt(data,marker);
        if(requiredKind ? kind!=requiredKind : !kind || kind==ROM_MARKER_DRIVER)return;
        const int length=lengthAt(data,marker);
        if(length<=prefix || length>data.size()-start)return;
        result.append({start,length,marker,prefix,kind});
    };
    for(const int prefix:PackagePrefixes){
        if(prefix>=data.size()-start)break;
        // Driver always leads with the tag. The deployed 4 KiB format for
        // the other roles keeps 0xC00; their other sizes use the final 64 bytes.
        add(start,prefix,ROM_MARKER_DRIVER);
        const int marker=prefix==LegacyPrefix?PageMarker:prefix-MarkerBytes;
        add(start+marker,prefix,0u);
    }
    return result;
}

bool compatiblePair(const Candidate &first, const Candidate &second)
{
    return first.kind==second.kind &&
        (first.kind==ROM_MARKER_APP || first.kind==ROM_MARKER_BOOT);
}

QVector<QVector<Candidate>> arrangements(const QByteArray &data, bool single)
{
    QVector<QVector<Candidate>> groups;
    for(const auto &first:candidates(data,0)){
        if(first.length==data.size())groups.append(QVector<Candidate>{first});
        else if(!single){
            for(const auto &second:candidates(data,first.length)){
                if(compatiblePair(first,second) && first.length+second.length==data.size())
                    groups.append(QVector<Candidate>{first,second});
            }
        }
    }
    return groups;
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
    const bool bms=memcmp(raw,ROM_MARKER_BMS_PROJECT,ROM_MARKER_PROJECT_BYTES)==0;
    if(details && bms)details->bmsProduct=true;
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
            QStringLiteral("Unsupported project keyword %1").arg(project));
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
    const int begin=c.offset+c.prefix;
    const int end=c.offset+c.length;
    if(c.kind==ROM_MARKER_DRIVER){
        // Older 1 KiB S32K packages may contain the T008 driver descriptor.
        // Extended headers and GD32 headers use erased padding after the tag.
        if((bms || c.prefix!=LegacyDriverPrefix) &&
           !filled(data,c.marker+MarkerBytes,begin,char(0xff)))
            return failure(PackageIssue::ConfigChecksum,"Driver header padding is not erased");
    }
    if(bms && c.kind==ROM_MARKER_CAL){
        const auto *header=reinterpret_cast<const quint8 *>(data.constData()+c.offset);
        if(end-begin!=BmsCalibPayloadBytes ||
           memcmp(header,"GD32CAL1",8)!=0 || header[8]==0u || header[8]==0xffu)
            return failure(PackageIssue::ConfigChecksum,"Invalid GD32MBMS Calib descriptor or length");
        const int commit=c.marker-4;
        if(RomMarker_Read32(header+24)!=RomMarker_Crc32(header,24u) ||
           !filled(data,c.offset+28,commit,char(0xff)))
            return failure(PackageIssue::ConfigChecksum,"Invalid GD32MBMS Calib descriptor CRC or padding");
        if(!filled(data,commit,c.marker,char(0xff)))
            return failure(PackageIssue::ConfigChecksum,"GD32MBMS Calib commit word must be erased");
    }
    if(crc32(data.mid(begin,end-begin))!=marker.bodyCrc)
        return failure(PackageIssue::BodyChecksum,"Body CRC32 mismatch");

    const bool t010App=c.kind==ROM_MARKER_APP && data.mid(c.offset,8)=="T010APP1";
    if(c.kind==ROM_MARKER_APP && c.prefix!=LegacyPrefix && !t010App){
        const auto *descriptor=reinterpret_cast<const quint8 *>(data.constData()+c.offset);
        if(memcmp(descriptor,"T008APP2",8)!=0 ||
           qFromLittleEndian<quint32>(descriptor+8)!=quint32(c.length-c.prefix))
            return failure(PackageIssue::TypeUnknown,"Invalid App descriptor for variable header");
    }
    if(bms && c.kind==ROM_MARKER_APP &&
       (!t010App || data.mid(c.offset+14,ROM_MARKER_PROJECT_BYTES)!=ROM_MARKER_BMS_PROJECT))
        return failure(PackageIssue::ProjectConflict,"Invalid GD32MBMS App descriptor");
    if(t010App){
        const auto *descriptor=reinterpret_cast<const quint8 *>(data.constData()+c.offset);
        if(qFromLittleEndian<quint32>(descriptor+8)!=quint32(c.length-c.prefix) ||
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
        if(c.length<c.prefix+8)return reject(error,"T010 App vector table is incomplete");
        const auto *vectors=descriptor+c.prefix;
        const auto stack=qFromLittleEndian<quint32>(vectors);
        const auto reset=qFromLittleEndian<quint32>(vectors+4);
        if(!stack || (stack&7u) || !(reset&1u) || reset==0xffffffffu){
            if(!bms)return failure(PackageIssue::AddressUnknown,"Invalid T010 App vectors");
            // Keep the identified GD32 member and finish validating its body and A/B pair.
            if(details)details->appVectorAddressWarning=true;
        }
    }
    if(c.kind==ROM_MARKER_APP || c.kind==ROM_MARKER_BOOT){
        // BMS and legacy S32K packers pad the body in pages. A longer header
        // moves the first body byte without changing the packer's page size.
        const int pageBytes=bms?BmsAppPageBytes:qMin(c.prefix,LegacyPrefix);
        if((end-begin)%pageBytes)return reject(error,"Invalid ROM body page alignment");
        for(int at=begin;at<end;at+=pageBytes)
            if(filled(data,at,at+pageBytes,char(0xff)))return reject(error,"ROM member contains an erased page");
    }
    return true;
}

bool validAppPair(const QByteArray &first, const QByteArray &second, const RomMarker &a,
                  const RomMarker &b, QString &error, Inspection &details)
{
    if(appSlot(first)!=0 || appSlot(second)!=1){
        details.issue=PackageIssue::AddressConflict;
        return reject(error,"T010 App A/B slot order is invalid");
    }
    // Bytes 30..45 are a display value, independent of the tag's hardware code.
    if(first.mid(12,18)!=second.mid(12,18) || first.mid(46,41)!=second.mid(46,41) ||
       !RomMarker_Match(&a,&b)){
        details.issue=PackageIssue::ProjectConflict;
        return reject(error,"T010 App A/B identities differ");
    }
    return true;
}

bool findMembers(const QByteArray &data, bool single, QVector<Candidate> &found,
                 QString &error, Inspection &details)
{
    QString candidateError;
    Inspection candidateDetails;
    for(const auto &group:arrangements(data,single)){
        QString why;
        Inspection scanned;
        for(const auto &member:group){
            RomMarker marker{};
            scanned.type=member.kind;
            if(!validate(data,member,marker,why,&scanned))break;
            scanned.markers.append(marker);
        }
        if(why.isEmpty() && group.size()==2 && group.first().kind==ROM_MARKER_APP){
            const auto &a=group.first();
            const auto &b=group.last();
            validAppPair(data.mid(a.offset,a.length),data.mid(b.offset,b.length),
                         scanned.markers.first(),scanned.markers.last(),why,scanned);
        }
        if(!why.isEmpty()){
            if(candidateError.isEmpty() || (scanned.bmsProduct && !candidateDetails.bmsProduct)){
                candidateError=why;
                candidateDetails=scanned;
            }
            continue;
        }
        if(!found.isEmpty()){
            details.issue=PackageIssue::AmbiguousLayout;
            details.bmsProduct=details.bmsProduct || scanned.bmsProduct;
            return reject(error,"Ambiguous ROM header size or member boundaries");
        }
        found=group;
        details=scanned;
        details.issue=PackageIssue::None;
    }
    if(found.isEmpty() && !candidateError.isEmpty()){
        error=candidateError;
        details=candidateDetails;
        details.markers.clear();
        return false;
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
    error.clear();
    QVector<Candidate> members;
    Inspection details;
    if(!findMembers(segment.data,true,members,error,details))return false;
    if(members.isEmpty())return reject(error,"No single CRC32 member");
    marker=details.markers.first();
    return true;
}

bool inspect(const FirmwareImage &image, quint32 &kind, QVector<Segment> &members,
             QString &error, Inspection *details)
{
    kind=0;
    members.clear();
    error.clear();
    if(details)*details={};
    QVector<Segment> result;
    QVector<RomMarker> markers;
    bool appVectorAddressWarning=false;
    for(const auto &seg:image.segments){
        const int length=int(seg.data.size());
        if(details){
            const bool bmsDescriptor=seg.data.startsWith("T010APP1") &&
                seg.data.mid(14,ROM_MARKER_PROJECT_BYTES)==ROM_MARKER_BMS_PROJECT;
            const auto bmsAt=[&](int at){
                return seg.data.mid(at,ROM_MARKER_PROJECT_BYTES)==ROM_MARKER_BMS_PROJECT;
            };
            details->bmsProduct=details->bmsProduct || bmsDescriptor ||
                seg.data.startsWith("GD32CAL1") || bmsAt(0);
            for(const int prefix:PackagePrefixes)
                if(bmsAt(prefix==LegacyPrefix?PageMarker:prefix-MarkerBytes))details->bmsProduct=true;
        }
        if(legacyAt(seg.data,0) || legacyAt(seg.data,LegacyPrefix-MarkerBytes) ||
           legacyAt(seg.data,length-MarkerBytes) || legacyAt(seg.data,length/2-MarkerBytes))
            return reject(error,"Retired package format");
        QVector<Candidate> found;
        Inspection scanned;
        if(!findMembers(seg.data,false,found,error,scanned)){
            if(details){
                scanned.bmsProduct=scanned.bmsProduct || details->bmsProduct;
                *details=scanned;
            }
            return false;
        }
        if(found.isEmpty())return true;
        appVectorAddressWarning=appVectorAddressWarning || scanned.appVectorAddressWarning;
        if(details)details->bmsProduct=details->bmsProduct || scanned.bmsProduct;
        for(int i=0;i<found.size();++i){
            const auto &candidate=found.at(i);
            const auto &marker=scanned.markers.at(i);
            if(result.size()>=2 || (!result.isEmpty() &&
               (markers.first().kind!=marker.kind || (marker.kind!=ROM_MARKER_APP && marker.kind!=ROM_MARKER_BOOT))))
                return true;
            const auto data=seg.data.mid(candidate.offset,candidate.length);
            if(!result.isEmpty() && marker.kind==ROM_MARKER_APP){
                Inspection pair;
                if(!validAppPair(result.first().data,data,markers.first(),marker,error,pair)){
                    if(details)details->issue=pair.issue;
                    return false;
                }
            }
            const quint64 address=quint64(seg.address)+quint32(candidate.offset);
            if(!image.binary && address>0xffffffffULL){
                if(details)details->issue=PackageIssue::AddressUnknown;
                return reject(error,"HEX address overflow");
            }
            result.append({image.binary?0u:quint32(address),data});
            markers.append(marker);
        }
    }
    if(result.isEmpty())return true;
    kind=markers.first().kind;
    if(details){
        details->issue=PackageIssue::None;
        details->markers=markers;
        details->appVectorAddressWarning=appVectorAddressWarning;
    }
    members=result;
    return true;
}
}
