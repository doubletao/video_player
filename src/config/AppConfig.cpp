#include "config/AppConfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

namespace config {

AppConfig &AppConfig::instance()
{
    static AppConfig cfg;
    return cfg;
}

QString AppConfig::configFilePath() const
{
    // exe 同级 config/ 目录，便于便携使用，不写外部路径
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("config/config.json"));
}

bool AppConfig::load()
{
    QFile file(configFilePath());
    if (!file.exists())
        return false;
    if (!file.open(QIODevice::ReadOnly))
        return false;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    vlcPath = root.value(QStringLiteral("vlcPath")).toString(vlcPath);
    watchedPercent =
        root.value(QStringLiteral("watchedPercent")).toInt(watchedPercent);
    skipIntroSec = root.value(QStringLiteral("skipIntroSec")).toInt(skipIntroSec);
    skipOutroSec = root.value(QStringLiteral("skipOutroSec")).toInt(skipOutroSec);
    return true;
}

bool AppConfig::save() const
{
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject root;
    root[QStringLiteral("vlcPath")] = vlcPath;
    root[QStringLiteral("watchedPercent")] = watchedPercent;
    root[QStringLiteral("skipIntroSec")] = skipIntroSec;
    root[QStringLiteral("skipOutroSec")] = skipOutroSec;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

} // namespace config
