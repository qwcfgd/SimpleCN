#include "DownloadProduct.h"
#include <QFileInfo>
#include <QSet>
#include <algorithm>

namespace host {
namespace {
using boot::PackageIssue;
QString roleName(quint32 role)
{
    switch(role){
    case ROM_MARKER_DRIVER:return QStringLiteral("FlashDriver");
    case ROM_MARKER_BOOT:return QStringLiteral("Boot");
    case ROM_MARKER_APP:return QStringLiteral("App");
    case ROM_MARKER_CAL:return QStringLiteral("Calib");
    default:return {};
    }
}
QStringList ordered(QStringList names)
{
    static const QStringList roles={"App","FlashDriver","Calib","Boot"};
    const auto rank=[](const QString &name){const int n=roles.indexOf(name);return n<0?int(roles.size()):n;};
    std::sort(names.begin(),names.end(),[&](const QString &a,const QString &b){
        return rank(a)==rank(b)?a<b:rank(a)<rank(b);
    });
    names.removeDuplicates();return names;
}
}
void DownloadIssues::add(PackageIssue issue,const QString &path,quint32 type)
{
    const auto role=roleName(type);
    m_entries[issue].append(role.isEmpty()?QFileInfo(path).fileName():role);
}
void DownloadIssues::addReadError(const QString &path,const QString &error)
{
    m_readErrors.append(QStringLiteral("无法读取下载文件：%1：%2").arg(QFileInfo(path).fileName(),error));
}
void DownloadIssues::observe(PackageIssue issue,quint32 type,const QByteArray &actual,bool conflict)
{
    m_values[issue][actual].append(roleName(type));
    if(conflict&&!m_entries.contains(issue))m_entries.insert(issue,{});
}
void DownloadIssues::inspect(const boot::page::Inspection &details,const QString &path)
{
    if(!details.type){add(PackageIssue::TypeUnknown,path);return;}
    for(const auto &marker:details.markers){
        QByteArray key(reinterpret_cast<const char *>(marker.project),8);
        key.append(char(marker.version[0]));
        m_groups[key].append(roleName(marker.kind));
    }
    for(const auto &crc:details.integrity){
        auto &fields=m_integrity[roleName(crc.type)];
        using boot::page::CrcState;
        if(crc.information!=CrcState::Match)
            fields.append(crc.information==CrcState::Mismatch?QStringLiteral("信息"):QStringLiteral("信息（范围无法计算）"));
        if(crc.body!=CrcState::Match)
            fields.append(crc.body==CrcState::Mismatch?QStringLiteral("全文"):QStringLiteral("全文（范围无法计算）"));
        fields.removeDuplicates();
        std::stable_sort(fields.begin(),fields.end(),[](const QString &a,const QString &b){
            return a.startsWith(QStringLiteral("信息")) && !b.startsWith(QStringLiteral("信息"));
        });
    }
}
bool DownloadIssues::isInformationIssue(PackageIssue issue)
{
    return issue>=PackageIssue::BodyChecksum&&issue<=PackageIssue::MilestoneUnknown;
}
bool DownloadIssues::hasInformationIssue() const
{
    if(m_groups.size()>1)return true;
    for(const auto &fields:m_integrity)if(!fields.isEmpty())return true;
    return false;
}
QString DownloadIssues::text() const
{
    QStringList lines,checks;
    for(const auto &name:ordered(m_integrity.keys())){
        const auto fields=m_integrity.value(name);
        if(!fields.isEmpty())checks.append(name+"-"+fields.join('/'));
    }
    if(!checks.isEmpty())lines.append(QStringLiteral("完整性校验失败：%1，是否继续？").arg(checks.join(QStringLiteral("；"))));
    if(m_groups.size()>1){
        QStringList groups;
        // Group identity is project + hardware only. Stage and date are not admission rules.
        const auto names=ordered([&]{QStringList all;for(const auto &g:m_groups)all+=g;return all;}());
        QSet<QByteArray> emitted;
        for(const auto &name:names)for(auto it=m_groups.cbegin();it!=m_groups.cend();++it){
            if(it.value().contains(name)&&!emitted.contains(it.key())){
                groups.append(ordered(it.value()).join('/'));emitted.insert(it.key());
            }
        }
        lines.append(QStringLiteral("包头信息不匹配：%1，是否继续？").arg(groups.join('-')));
    }
    if(m_entries.contains(PackageIssue::TypeUnknown))
        lines.append(QStringLiteral("无法识别包，以单包下载？"));
    for(auto it=m_entries.cbegin();it!=m_entries.cend();++it){
        if(it.key()==PackageIssue::AddressConflict || it.key()==PackageIssue::AddressUnknown)
            lines.append(QStringLiteral("无法规划下载成员：%1").arg(ordered(it.value()).join('/')));
    }
    lines+=m_readErrors;
    return lines.join('\n');
}
bool DownloadProduct::load(DownloadProduct &product,QString &error)
{
    // Compatibility is evaluated within this batch; installed product defaults
    // are not a project/hardware allow-list and remain untouched on disk.
    product={};error.clear();return true;
}
bool DownloadProduct::check(const boot::FirmwareImage &image,const QString &path,quint32 role,
                            QByteArray &driverStage,DownloadIssues &issues,PackageIssue &issue,
                            const boot::page::Probe *probe) const
{
    Q_UNUSED(driverStage);
    quint32 kind=0;QVector<boot::Segment> members;QString error;
    boot::page::Inspection details;
    const bool parsed=boot::page::inspect(image,kind,members,error,&details,probe);
    issues.inspect(details,path);issue=details.issue;
    if(!parsed||!kind)return false;
    if(kind!=role){issue=PackageIssue::TypeUnknown;issues.add(issue,path,kind);return false;}
    return true;
}
}
