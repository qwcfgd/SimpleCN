#include "PagePackage.h"
#include <QDate>
#include <QtEndian>
#include <algorithm>

namespace boot::page {
namespace {
constexpr int Page=4096;
constexpr int DriverPrefix=1024;
constexpr int PageMarker=ROM_MARKER_APP_OFFSET;
constexpr int MarkerBytes=ROM_MARKER_BYTES;

struct Candidate {
    int offset;
    int length;
    int marker;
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
        result.append({start,length,marker,kind});
    };
    add(start,DriverPrefix,true);
    add(start+PageMarker,Page,false);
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

bool validate(const QByteArray &data, const Candidate &c, RomMarker &marker, QString &error,
              Inspection *details=nullptr)
{
    const auto *tag=data.constData()+c.marker;
    const int decoded=RomMarker_Decode(reinterpret_cast<const quint8 *>(tag),&marker);
    if(decoded==ROM_MARKER_FOREIGN_PROJECT){
        const QByteArray actual(tag,ROM_MARKER_PROJECT_BYTES);
        const auto readable=std::all_of(actual.cbegin(),actual.cend(),
            [](char ch){return ch>=0x21 && ch<=0x7e;});
        const auto project=readable?QString::fromLatin1(actual):
            QStringLiteral("0x")+QString::fromLatin1(actual.toHex().toUpper());
        if(details)details->unexpectedProject=project.toLatin1();
        return reject(error,QStringLiteral("Project keyword %1, expected %2")
            .arg(project,QString::fromLatin1(ROM_MARKER_PROJECT_KEYWORD)));
    }
    if(decoded!=0)return reject(error,"Invalid CRC32 marker");
    const QByteArray date(reinterpret_cast<const char *>(marker.date),8);
    if(!QDate::fromString(QString::fromLatin1(date),QStringLiteral("yyyyMMdd")).isValid())
        return reject(error,"Invalid marker date");
    for(int i=0;i<8;++i){
        const auto ch=marker.version[i];
        if(i<4 ? !((ch>='A'&&ch<='Z')||(ch>='0'&&ch<='9')) : RomMarker_Hex(ch)<0)
            return reject(error,"Invalid marker version");
    }
    const int prefix=c.kind==ROM_MARKER_DRIVER?DriverPrefix:Page;
    const int begin=c.offset+prefix;
    const int end=c.offset+c.length;
    if(crc32(data.mid(begin,end-begin))!=marker.bodyCrc)
        return reject(error,"Body CRC32 mismatch");

    const bool t010App=c.kind==ROM_MARKER_APP && data.mid(c.offset,8)=="T010APP1";
    if(t010App){
        const auto *descriptor=reinterpret_cast<const quint8 *>(data.constData()+c.offset);
        if(qFromLittleEndian<quint32>(descriptor+8)!=quint32(c.length-Page) ||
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
        const auto *vectors=descriptor+Page;
        if(c.length<Page+8)return reject(error,"T010 App vector table is incomplete");
        const auto stack=qFromLittleEndian<quint32>(vectors);
        if(stack<=0x1fff9000u || stack>0x20001400u || (stack&7u) ||
           !(qFromLittleEndian<quint32>(vectors+4)&1u))
            return reject(error,"Invalid T010 App vectors");
    }
    if(c.kind==ROM_MARKER_APP || c.kind==ROM_MARKER_BOOT){
        if(c.length%Page)return reject(error,"Invalid ROM member page alignment");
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
             QString &error, Inspection *details)
{
    kind=0;
    members.clear();
    error.clear();
    if(details)*details={};
    QVector<Segment> result;
    QVector<RomMarker> markers;
    for(const auto &seg:image.segments){
        const int length=int(seg.data.size());
        if(legacyAt(seg.data,0) || legacyAt(seg.data,Page-MarkerBytes) ||
           legacyAt(seg.data,length-MarkerBytes) || legacyAt(seg.data,length/2-MarkerBytes))
            return reject(error,"Retired package format");
        const auto found=membersIn(seg.data);
        if(found.isEmpty())return true;
        if(details)details->memberCount=qMax(int(image.segments.size()),int(result.size()+found.size()));
        for(const auto &candidate:found){
            if(details)details->failedMember=result.size();
            RomMarker marker{};
            if(!validate(seg.data,candidate,marker,error,details)){
                if(details && candidate.kind==ROM_MARKER_APP && seg.data.mid(candidate.offset,8)=="T010APP1")
                    details->failedAppSlot=quint8(seg.data.at(candidate.offset+87));
                return false;
            }
            if(result.size()>=2 || (!result.isEmpty() &&
               (markers.first().kind!=marker.kind || (marker.kind!=ROM_MARKER_APP && marker.kind!=ROM_MARKER_BOOT))))
                return true;
            const auto data=seg.data.mid(candidate.offset,candidate.length);
            if(!result.isEmpty()){
                if(marker.kind==ROM_MARKER_APP &&
                   (appSlot(result.first().data)!=0 || appSlot(data)!=1))
                    return reject(error,"T010 App A/B slot order is invalid");
                if(marker.kind==ROM_MARKER_APP){
                    const auto &first=result.first().data;
                    // Bytes 30..45 are a display value, independent of the tag's hardware code.
                    if(first.mid(12,18)!=data.mid(12,18) || first.mid(46,41)!=data.mid(46,41))
                        return reject(error,"T010 App A/B descriptor identities differ");
                }
            }
            const quint64 address=quint64(seg.address)+quint32(candidate.offset);
            if(!image.binary && address>0xffffffffULL)return reject(error,"HEX address overflow");
            result.append({image.binary?0u:quint32(address),data});
            markers.append(marker);
        }
    }
    if(result.isEmpty())return true;
    kind=markers.first().kind;
    if(details){
        details->failedMember=-1;
        details->markers=markers;
    }
    members=result;
    return true;
}
}
