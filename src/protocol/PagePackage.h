#pragma once
#include "FirmwareImage.h"

namespace boot::page {
struct Inspection {
    QVector<RomMarker> markers;
    QByteArray unexpectedProject;
    PackageIssue issue=PackageIssue::TypeUnknown;
    quint32 type=0;
    bool hardwareMissing=false,milestoneMissing=false;
    bool bmsProduct=false;
    bool appVectorAddressWarning=false;
};
// Returns an empty member list for an unrecognized layout. A recognized
// package must pass both CRC32 checks before its members may be used.
bool inspect(const FirmwareImage &, quint32 &kind, QVector<Segment> &members,
             QString &error, Inspection *details = nullptr);
int appSlot(const QByteArray &);
bool readMember(const Segment &, RomMarker &, QString &error);
}
