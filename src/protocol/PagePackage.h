#pragma once
#include "FirmwareImage.h"

namespace boot::page {
struct Inspection {
    QVector<RomMarker> markers;
    QByteArray unexpectedProject;
    int failedAppSlot=-1;
    int failedMember=-1;
    int memberCount=0;
};
// Returns an empty member list for an unrecognized layout. A recognized
// package must pass both CRC32 checks before its members may be used.
bool inspect(const FirmwareImage &, quint32 &kind, QVector<Segment> &members,
             QString &error, Inspection *details = nullptr);
int appSlot(const QByteArray &);
bool readMember(const Segment &, RomMarker &, QString &error);
}
