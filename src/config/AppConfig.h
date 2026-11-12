#pragma once

#include <QString>

namespace config {

struct SubtitleStyle {
    QString fontFamily = QStringLiteral("Microsoft YaHei");
    int fontSize = 24;
    QString color = QStringLiteral("#FFFFFF");
    int outline = 2;
    QString position = QStringLiteral("bottom"); // bottom | top
    bool background = false;
};

class AppConfig {
public:
    static AppConfig &instance();

    bool load();
    bool save() const;

    int seekStepSec = 5;
    int volumeStepPercent = 5;
    int watchedPercent = 95;
    int skipIntroSec = 90;
    int skipOutroSec = 120;
    double playbackSpeed = 1.0;
    SubtitleStyle subtitle;

    QString configFilePath() const;

private:
    AppConfig() = default;
};

} // namespace config
