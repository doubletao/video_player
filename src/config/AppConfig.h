#pragma once

#include <QString>

namespace config {

class AppConfig {
public:
    static AppConfig &instance();

    bool load();
    bool save() const;

    QString vlcPath;
    int watchedPercent = 95;
    int skipIntroSec = 90;
    int skipOutroSec = 120;

    QString configFilePath() const;

private:
    AppConfig() = default;
};

} // namespace config
