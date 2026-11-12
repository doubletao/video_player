#include "config/AppConfig.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace config {

AppConfig &AppConfig::instance()
{
    static AppConfig cfg;
    return cfg;
}

QString AppConfig::configFilePath() const
{
    const QString dir =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(dir).filePath(QStringLiteral("config.json"));
}

bool AppConfig::load()
{
    QFile file(configFilePath());
    if (!file.exists())
        return false;
    if (!file.open(QIODevice::ReadOnly))
        return false;

    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    seekStepSec = root.value(QStringLiteral("seekStepSec")).toInt(seekStepSec);
    volumeStepPercent =
        root.value(QStringLiteral("volumeStepPercent")).toInt(volumeStepPercent);
    watchedPercent =
        root.value(QStringLiteral("watchedPercent")).toInt(watchedPercent);
    skipIntroSec = root.value(QStringLiteral("skipIntroSec")).toInt(skipIntroSec);
    skipOutroSec = root.value(QStringLiteral("skipOutroSec")).toInt(skipOutroSec);
    playbackSpeed =
        root.value(QStringLiteral("playbackSpeed")).toDouble(playbackSpeed);

    const QJsonObject sub = root.value(QStringLiteral("subtitle")).toObject();
    subtitle.fontFamily =
        sub.value(QStringLiteral("fontFamily")).toString(subtitle.fontFamily);
    subtitle.fontSize = sub.value(QStringLiteral("fontSize")).toInt(subtitle.fontSize);
    subtitle.color = sub.value(QStringLiteral("color")).toString(subtitle.color);
    subtitle.outline = sub.value(QStringLiteral("outline")).toInt(subtitle.outline);
    subtitle.position =
        sub.value(QStringLiteral("position")).toString(subtitle.position);
    subtitle.background =
        sub.value(QStringLiteral("background")).toBool(subtitle.background);
    return true;
}

bool AppConfig::save() const
{
    const QString path = configFilePath();
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject sub;
    sub[QStringLiteral("fontFamily")] = subtitle.fontFamily;
    sub[QStringLiteral("fontSize")] = subtitle.fontSize;
    sub[QStringLiteral("color")] = subtitle.color;
    sub[QStringLiteral("outline")] = subtitle.outline;
    sub[QStringLiteral("position")] = subtitle.position;
    sub[QStringLiteral("background")] = subtitle.background;

    QJsonObject root;
    root[QStringLiteral("seekStepSec")] = seekStepSec;
    root[QStringLiteral("volumeStepPercent")] = volumeStepPercent;
    root[QStringLiteral("watchedPercent")] = watchedPercent;
    root[QStringLiteral("skipIntroSec")] = skipIntroSec;
    root[QStringLiteral("skipOutroSec")] = skipOutroSec;
    root[QStringLiteral("playbackSpeed")] = playbackSpeed;
    root[QStringLiteral("subtitle")] = sub;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

} // namespace config
