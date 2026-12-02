#pragma once
#include "protocol/FirmwareImage.h"
#include <cstring>
namespace marker_fixture {
inline void put32(QByteArray &data,int at,quint32 value){for(int i=0;i<4;++i)data[at+i]=char(value>>(8*i));}
inline void putBe32(QByteArray &data,int at,quint32 value){for(int i=0;i<4;++i)data[at+i]=char(value>>(24-8*i));}
inline void seal(QByteArray &data,quint32 kind,const QByteArray &stage="AST1",
                 const QByteArray &date="20261010",int prefix=0,
                 const QByteArray &project=ROM_MARKER_PROJECT_KEYWORD){
    if(!prefix)prefix=kind==ROM_MARKER_DRIVER?1024:4096;
    const int at=kind==ROM_MARKER_DRIVER?0:prefix==4096?int(ROM_MARKER_APP_OFFSET):prefix-64;
    QByteArray marker(64,char(0xff));marker.replace(0,ROM_MARKER_PROJECT_BYTES,project);
    const QByteArray type=kind==ROM_MARKER_DRIVER?"DRIVER":kind==ROM_MARKER_BOOT?"BOOT":kind==ROM_MARKER_APP?"APP":"CAL";
    marker.replace(8,type.size(),type);
    marker.replace(16,8,stage+"0000");marker.replace(24,8,date);
    marker.replace(32,8,QByteArray::number(data.size(),16).rightJustified(8,'0').toUpper());
    marker.replace(40,16,QByteArray(16,char(0)));
    const auto body=data.mid(prefix);
    putBe32(marker,56,boot::crc32(body));
    putBe32(marker,60,boot::crc32(marker.left(60)));
    data.replace(at,64,marker);
}
inline QByteArray boot(quint32 base=0x5000,const QByteArray &stage="AST1",int bytes=0xf000){
    QByteArray d(bytes,char(0xff));for(int i=4096;i<bytes;++i)d[i]=char(i*13);
    put32(d,4096,0x20001000);for(int i=1;i<16;++i)put32(d,4096+i*4,base+0x1401);
    seal(d,ROM_MARKER_BOOT,stage,"20261010");return d;
}
inline QByteArray app(int bytes=0x3000,const QByteArray &stage="AST1"){
    QByteArray d(bytes,char(0xff));d.replace(0,8,"T008APP2");put32(d,8,quint32(bytes-4096));d.replace(46,9,"T008A0001");
    for(int i=4096;i<bytes;++i)d[i]=char(i*7);
    put32(d,4096,0x20001000);for(int i=1;i<16;++i)put32(d,4096+i*4,0x16401);
    seal(d,ROM_MARKER_APP,stage);return d;
}
inline QByteArray descriptorApp(int prefix,int slot,quint32 base,bool bms=false){
    const QByteArray project=bms?ROM_MARKER_BMS_PROJECT:ROM_MARKER_PROJECT_KEYWORD;
    QByteArray data(prefix+prefix,char(0xaa));
    data.replace(0,prefix,QByteArray(prefix,char(0xff)));
    data.replace(0,8,"T010APP1");
    put32(data,8,prefix);
    data.replace(12,2,QByteArray(2,0));
    data.replace(14,16,project.leftJustified(16,0));
    data.replace(30,16,QByteArray("HW").leftJustified(16,0));
    data.replace(46,9,"PT1A00001");
    data.replace(55,16,QByteArray("PT1-FIXTURE").leftJustified(16,0));
    data.replace(71,16,QByteArray("CALIB-PENDING").leftJustified(16,0));
    data[87]=char(slot);
    put32(data,prefix,bms?0x20000500:0x20001000);
    put32(data,prefix+4,base+prefix+1025);
    seal(data,ROM_MARKER_APP,bms?"1PT1":"AST1","20261010",prefix,project);
    return data;
}
inline QByteArray calib(const QByteArray &stage="AST1"){
    QByteArray d(8192,char(0x35));seal(d,ROM_MARKER_CAL,stage);return d;
}
inline QByteArray bmsDriver(){
    QByteArray data(1184,char(0xff));
    data.replace(1024,160,QByteArray(160,char(0x37)));
    seal(data,ROM_MARKER_DRIVER,"1PT1","20261010",1024,ROM_MARKER_BMS_PROJECT);
    return data;
}
inline QByteArray bmsCalib(){
    QByteArray data(6144,char(0xff));
    data.replace(0,8,"GD32CAL1");
    data.replace(8,16,QByteArray("BMS-TEST-CALIB").leftJustified(16,0));
    putBe32(data,24,boot::crc32(data.left(24)));
    data.replace(2048,4096,QByteArray(4096,char(0x29)));
    seal(data,ROM_MARKER_CAL,"1PT1","20261011",2048,ROM_MARKER_BMS_PROJECT);
    return data;
}
inline QByteArray driver(const QByteArray &stage="AST1"){
    QByteArray d(0x900,char(0x32));for(int i=0;i<192;++i)d[i]=0;
    d.replace(64,8,"T008DRV1");d[72]=char(192);put32(d,80,d.size());put32(d,84,0x20001400);put32(d,88,d.size());put32(d,92,256);
    for(int i=0;i<5;++i)put32(d,96+i*4,192+i*2);
    put32(d,116,192);put32(d,120,4096);put32(d,124,1024);put32(d,128,0);put32(d,132,20000000);
    d.replace(136,16,QByteArray(16,'x'));put32(d,152,202);
    seal(d,ROM_MARKER_DRIVER,stage);return d;
}
}
