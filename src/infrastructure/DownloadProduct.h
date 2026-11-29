#pragma once
#include "protocol/FirmwareImage.h"

namespace host {
struct DownloadProduct {
    QByteArray projectKeyword;
    QByteArray hardwareCode;

    static bool load(DownloadProduct &product, QString &error);
    bool check(const boot::FirmwareImage &image, const QString &path, quint32 role,
               QByteArray &driverStage, QString &error) const;
};

QString downloadCheckDetail(const QString &path, const QString &role, const QString &slot,
                            const QString &field, const QString &actual, const QString &expected);
QString downloadRoleName(quint32 role);
}
