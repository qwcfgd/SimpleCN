#pragma once
#include "FirmwareImage.h"

namespace boot::page {
enum class CrcState { NotComputed, Match, Mismatch };
struct Integrity {
    quint32 type=0;
    CrcState information=CrcState::NotComputed, body=CrcState::NotComputed;
};
struct Probe {
    quint32 primary=0, alternate=0;
    bool hasAlternate=false;
};
struct Inspection {
    QVector<RomMarker> markers;
    QVector<Integrity> integrity;
    QByteArray unexpectedProject;
    PackageIssue issue=PackageIssue::TypeUnknown;
    quint32 type=0;
    bool hardwareMissing=false,milestoneMissing=false;
    bool paired=false;
};
// Structure and pairing never depend on CRC. Diagnostics are confirmed by the
// download preflight; explicit readMember validation remains strict.
bool inspect(const FirmwareImage &, quint32 &kind, QVector<Segment> &members,
             QString &error, Inspection *details = nullptr, const Probe *probe = nullptr);
int appSlot(const QByteArray &);
bool readMember(const Segment &, RomMarker &, QString &error);
}
