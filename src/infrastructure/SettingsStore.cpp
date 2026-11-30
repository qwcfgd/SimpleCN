#include "SettingsStore.h"
#include <QFile>
#include <QCoreApplication>
#include <QSaveFile>
#include <QDir>
#include <QSet>
#include <QJsonDocument>
#include <QJsonArray>
namespace host {
static bool within(const QString &relative){
    return !QDir::isAbsolutePath(relative)&&relative!=".."&&!relative.startsWith("../");
}
static QString portableImagePath(const QString &path,const QString &settingsPath){
    if(path.isEmpty()||QDir::isRelativePath(path))return path;
    const QDir folder(QFileInfo(settingsPath).absolutePath());
    const auto relative=folder.relativeFilePath(path);
    if(within(relative))return relative;
    const QDir application(QCoreApplication::applicationDirPath());
    if(within(application.relativeFilePath(path))&&within(application.relativeFilePath(folder.absolutePath())))return relative;
    return path; // External user images retain their absolute location.
}

static void migrateDiagnosticDefaults(QJsonObject &channel){
    const auto bus=channel.value("bus").toString();
    const QString defaultName=bus=="CAN"?QStringLiteral("CAN UDS"):ChannelPageInitialValues::linProfile;
    if(channel.value("profileId").toString(defaultName)!=defaultName||channel.value("simulation").toBool())return;
    auto profile=channel.value("downloadProfile").toObject();
    const auto target=profile.value("target").toString("generic");
    if(target!="generic"&&target!="s32k144-t010-v2")return;

    if(bus=="CAN"&&!channel.value("extendedId").toBool()
       &&channel.value("requestId").toString().toUInt(nullptr,16)==0x7e0
       &&channel.value("responseId").toString().toUInt(nullptr,16)==0x7e8
       &&channel.value("downloadTxId").toString().trimmed().isEmpty()
       &&channel.value("downloadRxId").toString().trimmed().isEmpty()){
        const ChannelPageInitialValues defaults;
        channel["requestId"]=defaults.requestId;
        channel["responseId"]=defaults.responseId;
    }
    if(bus=="LIN"&&channel.value("nad").toString().toUInt(nullptr,16)==1
       &&channel.value("linSlotMs").toInt()==0&&channel.value("bitrate").toInt(ChannelPageInitialValues::linBitrate)==ChannelPageInitialValues::linBitrate){
        channel["nad"]=ChannelPageInitialValues::linNad;
        channel["linSlotMs"]=ChannelPageInitialValues::linDiagnosticSlotMs;
    }

    // Recognize the old stock values. A changed optional checkbox or an
    // explicit custom reset delay stays owned by that saved profile.
    if(!channel.value("downloadProfile").isObject()||profile.value("flow").toString("app")!="app")return;
    const auto wait=profile.value("resetWaitMs");
    if(wait==10||wait==1000)profile["resetWaitMs"]=ChannelPageInitialValues::resetWaitMs;
    const auto defaults=ChannelPageInitialValues::initialDownloadProfile();
    for(const auto key:{"negativeResponseChecks","timeoutChecks"}){
        const bool negative=QString::fromLatin1(key)=="negativeResponseChecks";
        const auto stored=profile.value(negative&&!profile.contains(key)?"feedbackChecks":key);
        if(!stored.isObject())continue;
        const auto checks=stored.toObject();
        const auto current=defaults.value(key).toObject();
        bool stock=true;
        for(auto it=checks.begin();it!=checks.end();++it){
            if(!current.contains(it.key())||!it.value().isBool()
                ||(it.value().toBool()&&!(negative&&boot::requiresNegativeResponseCheck(it.key())))){
                stock=false;
                break;
            }
        }
        if(stock)profile[key]=current;
    }
    channel["downloadProfile"]=profile;
}

bool SettingsStore::load(QVector<ChannelSettings> &settings,QString &error) const {
    error.clear();QFile f(m_path);if(!f.exists())return true;
    if(!f.open(QIODevice::ReadOnly) || f.size()>16*1024*1024){error="无法读取通道配置或超过 16 MiB。";return false;}
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(f.readAll(),&parse);
    const auto root=doc.object();
    const int version=root.value("version").toInt();
    if(parse.error!=QJsonParseError::NoError || version<1 || version>4 ||
       !root.value("channels").isArray()){error="通道配置格式无效。";return false;}
    QVector<ChannelSettings> loaded;QSet<QString> names;
    for(const auto &item:root.value("channels").toArray()) {
        auto channel=item.toObject();
        if(version<4)migrateDiagnosticDefaults(channel);
        ChannelSettings s;if(!ChannelSettings::fromJson(channel,s,error))return false;
        const QDir folder(QFileInfo(m_path).absolutePath());
        for(QString *image:{&s.flashPath,&s.applicationPath,&s.cddPath})
            if(!image->isEmpty()&&QDir::isRelativePath(*image))*image=QDir::cleanPath(folder.absoluteFilePath(*image));
        const auto source=s.signalConfiguration.value("source").toString();
        if(!source.isEmpty()&&QDir::isRelativePath(source))s.signalConfiguration["source"]=QDir::cleanPath(folder.absoluteFilePath(source));
        const QString name=s.softwareId.trimmed().toCaseFolded();
        if(names.contains(name)){error="软件通道名称不能重复。";return false;}
        names.insert(name);s.softwareId=s.softwareId.trimmed();loaded.append(s);
    }
    if(loaded.size()>64){error="配置需包含 0–64 个软件通道。";return false;}
    settings=loaded;return true;
}
bool SettingsStore::save(const QVector<ChannelSettings> &settings,QString &error) const {
    error.clear();QJsonArray list;QSet<QString> names;
    for(const auto &s:settings) {
        communication::SoftwareChannelConfiguration c;
        if(!s.toConfiguration(c,error))return false;
        if(names.contains(c.softwareId.toCaseFolded())){error="软件通道名称不能重复。";return false;}
        names.insert(c.softwareId.toCaseFolded());
        auto json=s.toJson();
        json["flashPath"]=portableImagePath(s.flashPath,m_path);
        json["applicationPath"]=portableImagePath(s.applicationPath,m_path);
        json["cddPath"]=portableImagePath(s.cddPath,m_path);
        if(!s.signalConfiguration.isEmpty()){auto signal=s.signalConfiguration;signal["source"]=portableImagePath(signal["source"].toString(),m_path);json["signalConfiguration"]=signal;}
        list.append(json);
    }
    if(settings.size()>64){error="配置需包含 0–64 个软件通道。";return false;}
    if(!QDir().mkpath(QFileInfo(m_path).absolutePath())){error="无法创建配置目录。";return false;}
    QSaveFile f(m_path);const QByteArray bytes=QJsonDocument(QJsonObject{{"version",4},{"channels",list}}).toJson();
    if(bytes.size()>16*1024*1024){error="通道配置超过 16 MiB，未覆盖原文件。";return false;}
    if(!f.open(QIODevice::WriteOnly) || f.write(bytes)!=bytes.size() || !f.commit()){
        error="保存配置失败，原文件保持不变。";return false;
    }return true;
}
}
