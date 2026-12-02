#include "DownloadProduct.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <QJsonDocument>
#include <QJsonObject>

namespace host {
namespace {
using boot::PackageIssue;
QString downloadCheckDetail(const QString &path, const QString &role, const QString &slot,
                            const QString &field, const QString &actual, const QString &expected)
{
    return QStringLiteral("文件：%1\n角色：%2\n槽：%3\n字段：%4\n实际：%5\n期望：%6")
        .arg(QDir::toNativeSeparators(path),role,slot,field,actual,expected);
}

QString downloadRoleName(quint32 role)
{
    switch(role){
    case ROM_MARKER_DRIVER:return QStringLiteral("FlashDriver");
    case ROM_MARKER_BOOT:return QStringLiteral("Boot");
    case ROM_MARKER_APP:return QStringLiteral("App");
    case ROM_MARKER_CAL:return QStringLiteral("Calib");
    }
    return {};
}

QString issueLabel(PackageIssue issue)
{
    switch(issue){
    case PackageIssue::AddressConflict:return QStringLiteral("地址冲突");
    case PackageIssue::AddressUnknown:return QStringLiteral("无法识别地址");
    case PackageIssue::BodyChecksum:return QStringLiteral("原文校验失败");
    case PackageIssue::ConfigChecksum:return QStringLiteral("配置校验失败");
    case PackageIssue::ProjectConflict:return QStringLiteral("项目号冲突");
    case PackageIssue::ProjectUnknown:return QStringLiteral("无法识别项目号");
    case PackageIssue::HardwareConflict:return QStringLiteral("硬件版本冲突");
    case PackageIssue::HardwareUnknown:return QStringLiteral("无法识别硬件版本");
    case PackageIssue::MilestoneConflict:return QStringLiteral("里程碑版本冲突");
    case PackageIssue::MilestoneUnknown:return QStringLiteral("无法识别里程碑版本");
    case PackageIssue::TypeUnknown:return QStringLiteral("无法识别下载包类型");
    case PackageIssue::AmbiguousLayout:return QStringLiteral("下载包边界不明确");
    default:return {};
    }
}

QStringList orderedNames(QStringList names)
{
    static const QStringList roles={"App","FlashDriver","Calib","Boot"};
    const auto rank=[](const QString &name){
        const auto index=roles.indexOf(name);
        return index<0?roles.size():index;
    };
    std::sort(names.begin(),names.end(),[&](const QString &left,const QString &right){
        const auto l=rank(left),r=rank(right);
        return l==r?left<right:l<r;
    });
    names.removeDuplicates();
    return names;
}
}

void DownloadIssues::add(PackageIssue issue,const QString &path,quint32 type)
{
    const auto role=downloadRoleName(type);
    m_entries[issue].append(role.isEmpty()?QFileInfo(path).fileName():role);
}

void DownloadIssues::addReadError(const QString &path,const QString &error)
{
    m_readErrors.append(QStringLiteral("无法读取下载文件：%1 · %2").arg(QFileInfo(path).fileName(),error));
}

void DownloadIssues::observe(PackageIssue issue,quint32 type,const QByteArray &actual,bool conflict)
{
    m_values[issue][actual].append(downloadRoleName(type));
    if(conflict&&!m_entries.contains(issue))m_entries.insert(issue,{});
}

void DownloadIssues::inspect(const boot::page::Inspection &details,const QString &path)
{
    if(details.issue==PackageIssue::ProjectConflict)
        observe(PackageIssue::ProjectConflict,details.type,details.unexpectedProject,true);
    else if(details.issue!=PackageIssue::None)
        add(details.issue,path,details.issue==PackageIssue::TypeUnknown?0:details.type);
    if(details.hardwareMissing)add(PackageIssue::HardwareUnknown,path,details.type);
    if(details.milestoneMissing)add(PackageIssue::MilestoneUnknown,path,details.type);
    for(const auto &marker:details.markers){
        const QByteArray project(reinterpret_cast<const char *>(marker.project),ROM_MARKER_PROJECT_BYTES);
        observe(PackageIssue::ProjectConflict,marker.kind,project,false);
    }
}

bool DownloadIssues::isInformationIssue(PackageIssue issue)
{
    return issue>=PackageIssue::BodyChecksum&&issue<=PackageIssue::MilestoneUnknown;
}

bool DownloadIssues::hasInformationIssue() const
{
    for(auto it=m_entries.cbegin();it!=m_entries.cend();++it)
        if(isInformationIssue(it.key()))return true;
    return false;
}

QString DownloadIssues::text() const
{
    QStringList package,information,lines;
    for(auto issue=m_entries.cbegin();issue!=m_entries.cend();++issue){
        const auto label=issueLabel(issue.key());
        if(label.isEmpty())continue;
        QStringList groups;
        const auto values=m_values.value(issue.key());
        for(auto value=values.cbegin();value!=values.cend();++value){
            groups.append(QStringLiteral("%1(%2)").arg(orderedNames(value.value()).join(','),
                                                        QString::fromLatin1(value.key())));
        }
        auto &row=isInformationIssue(issue.key())?information:package;
        row.append(label+QStringLiteral("：")+
                   (groups.isEmpty()?orderedNames(issue.value()).join(','):groups.join('-')));
    }
    if(!package.isEmpty())lines.append(package.join(QStringLiteral("；")));
    if(!information.isEmpty())lines.append(information.join(QStringLiteral("；")));
    lines+=orderedNames(m_readErrors);
    return lines.join('\n');
}

bool DownloadProduct::load(DownloadProduct &product, QString &error)
{
    const auto path=QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("product-compatibility.json"));
    const auto fail=[&](const QString &field,const QString &actual,const QString &expected){
        error=downloadCheckDetail(path,QStringLiteral("正式产品配置"),QStringLiteral("不适用"),
                                  field,actual,expected);
        return false;
    };
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))
        return fail(QStringLiteral("配置文件"),file.errorString(),QStringLiteral("可读取的正式产品配置"));
    QJsonParseError parseError;
    const auto doc=QJsonDocument::fromJson(file.readAll(),&parseError);
    if(file.error()!=QFileDevice::NoError)
        return fail(QStringLiteral("配置文件"),file.errorString(),QStringLiteral("完整的正式产品配置"));
    if(!doc.isObject())
        return fail(QStringLiteral("JSON"),parseError.error==QJsonParseError::NoError?
                    QStringLiteral("非对象"):parseError.errorString(),QStringLiteral("正式产品配置 JSON 对象"));

    const auto config=doc.object();
    const auto project=config.value(QStringLiteral("projectKeyword"));
    const auto hardware=config.value(QStringLiteral("hardwareCode"));
    const auto shown=[](const QJsonValue &v){
        if(!v.isString())return QStringLiteral("缺少字符串值");
        return v.toString().isEmpty()?QStringLiteral("空值"):v.toString();
    };
    const auto projectText=project.toString();
    const auto officialProject=QString::fromLatin1(ROM_MARKER_PROJECT_KEYWORD);
    if(projectText!=officialProject)
        return fail(QStringLiteral("projectKeyword"),shown(project),officialProject);
    const auto hardwareText=hardware.toString();
    const auto officialHardware=QString::fromLatin1(ROM_MARKER_HARDWARE_CODE);
    if(hardwareText!=officialHardware)
        return fail(QStringLiteral("hardwareCode"),shown(hardware),officialHardware);
    product={hardwareText.toLatin1()};
    error.clear();
    return true;
}

bool DownloadProduct::check(const boot::FirmwareImage &image,const QString &path,quint32 role,
                            DownloadIdentity &identity,DownloadIssues &issues,PackageIssue &issue) const
{
    quint32 kind=0;
    QVector<boot::Segment> members;
    boot::page::Inspection details;
    QString error;
    const bool parsed=boot::page::inspect(image,kind,members,error,&details);
    issues.inspect(details,path);
    issue=details.issue;
    identity.bmsProduct=identity.bmsProduct || details.bmsProduct;
    if(!parsed||!kind||details.markers.isEmpty()){
        identity.incompatible=identity.incompatible || details.bmsProduct || issue==PackageIssue::AmbiguousLayout;
        return false;
    }
    if(kind!=role){
        issue=PackageIssue::TypeUnknown;
        issues.add(issue,path,kind);
        identity.incompatible=identity.incompatible || details.bmsProduct;
        return false;
    }

    if(details.appVectorAddressWarning)issues.add(PackageIssue::AddressUnknown,path,kind);
    if(details.bmsProduct && kind==ROM_MARKER_BOOT){
        issue=PackageIssue::TypeUnknown;
        issues.add(issue,path,kind);
        identity.incompatible=true;
        return false;
    }
    for(const auto &marker:details.markers){
        const QByteArray project(reinterpret_cast<const char *>(marker.project),ROM_MARKER_PROJECT_BYTES);
        const QByteArray hardware(reinterpret_cast<const char *>(marker.version),1);
        const QByteArray stage(reinterpret_cast<const char *>(marker.version+1),3);
        const bool bms=project==ROM_MARKER_BMS_PROJECT;
        if(identity.project.isEmpty())identity.project=project;
        if(project!=identity.project){
            issues.observe(PackageIssue::ProjectConflict,kind,project,true);
            identity.incompatible=true;
        }
        const bool hardwareConflict=hardware!=(bms?QByteArray(ROM_MARKER_BMS_HARDWARE):hardwareCode);
        issues.observe(PackageIssue::HardwareConflict,kind,hardware,hardwareConflict);
        if(kind==ROM_MARKER_DRIVER)identity.driverStage=stage;
        const bool stageConflict=bms?stage!=ROM_MARKER_BMS_MILESTONE:
            !identity.driverStage.isEmpty()&&stage!=identity.driverStage;
        issues.observe(PackageIssue::MilestoneConflict,kind,stage,stageConflict);
        if(bms && (hardwareConflict || stageConflict))identity.incompatible=true;
    }
    return !identity.incompatible;
}
}
