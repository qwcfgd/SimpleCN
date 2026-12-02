#pragma once
#include "protocol/PagePackage.h"
#include <QMap>
#include <QStringList>

namespace host {
class DownloadIssues {
public:
    void add(boot::PackageIssue issue, const QString &path, quint32 type=0);
    void addReadError(const QString &path,const QString &error);
    void inspect(const boot::page::Inspection &details,const QString &path);
    void observe(boot::PackageIssue issue,quint32 type,const QByteArray &actual,bool conflict);
    QString text() const;
    bool hasInformationIssue() const;
    static bool isInformationIssue(boot::PackageIssue issue);
private:
    QMap<boot::PackageIssue,QStringList> m_entries;
    QMap<boot::PackageIssue,QMap<QByteArray,QStringList>> m_values;
    QStringList m_readErrors;
};

struct DownloadIdentity {
    QByteArray project;
    QByteArray driverStage;
    bool bmsProduct=false;
    bool incompatible=false;
};

struct DownloadProduct {
    QByteArray hardwareCode;

    static bool load(DownloadProduct &product, QString &error);
    bool check(const boot::FirmwareImage &image, const QString &path, quint32 role,
               DownloadIdentity &identity, DownloadIssues &issues,boot::PackageIssue &issue) const;
};
}
