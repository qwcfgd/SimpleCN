#include "DownloadProduct.h"
#include "protocol/PagePackage.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace host {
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
    return QStringLiteral("未知");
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
    product={projectText.toLatin1(),hardwareText.toLatin1()};
    error.clear();
    return true;
}

bool DownloadProduct::check(const boot::FirmwareImage &image, const QString &path, quint32 role,
                            QByteArray &driverStage, QString &error) const
{
    const auto slotName=[](int member,int count){
        if(member<0)return QStringLiteral("未识别");
        if(count==2)return member==0?QStringLiteral("A"):QStringLiteral("B");
        return QStringLiteral("单件");
    };
    const auto fail=[&](const QString &slot,const QString &field,const QString &actual,const QString &expected){
        error=downloadCheckDetail(path,downloadRoleName(role),slot,field,actual,expected);
        return false;
    };
    quint32 kind=0;
    QVector<boot::Segment> members;
    boot::page::Inspection details;
    QString parseError;
    if(!boot::page::inspect(image,kind,members,parseError,&details)){
        const auto slot=details.failedAppSlot==1?QStringLiteral("B"):
            slotName(details.failedMember,details.memberCount);
        if(!details.unexpectedProject.isEmpty())
            return fail(slot,QStringLiteral("项目关键字"),QString::fromLatin1(details.unexpectedProject),
                        QString::fromLatin1(projectKeyword));
        return fail(slot,QStringLiteral("标签"),parseError,QStringLiteral("有效的 64 字节 CRC32 标签及正文 CRC32"));
    }
    if(!kind || details.markers.isEmpty())
        return fail(QStringLiteral("未识别"),QStringLiteral("标签"),QStringLiteral("未读到有效标签"),
                    QStringLiteral("每个成员均有有效的 64 字节 CRC32 标签"));
    if(kind!=role)
        return fail(slotName(0,members.size()),QStringLiteral("包角色"),downloadRoleName(kind),downloadRoleName(role));

    for(int index=0;index<details.markers.size();++index){
        const auto &marker=details.markers.at(index);
        const auto slot=role==ROM_MARKER_APP && boot::page::appSlot(members.at(index).data)==1
            ?QStringLiteral("B"):slotName(index,members.size());
        const QByteArray hardware(reinterpret_cast<const char *>(marker.version),1);
        const QByteArray stage(reinterpret_cast<const char *>(marker.version+1),3);
        if(hardware!=hardwareCode)
            return fail(slot,QStringLiteral("硬件代号"),QString::fromLatin1(hardware),QString::fromLatin1(hardwareCode));
        if(role==ROM_MARKER_DRIVER)driverStage=stage;
        else if(stage!=driverStage)
            return fail(slot,QStringLiteral("软件阶段"),QString::fromLatin1(stage),
                        driverStage.isEmpty()?QStringLiteral("有效的 FlashDriver 软件阶段"):
                        QString::fromLatin1(driverStage)+QStringLiteral("（FlashDriver）"));
    }
    return true;
}
}
