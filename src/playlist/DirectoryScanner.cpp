#include "playlist/DirectoryScanner.h"

#include <QCollator>
#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace playlist {

namespace {

const QStringList &videoSuffixes()
{
    static const QStringList suffixes = {
        QStringLiteral("mp4"),  QStringLiteral("mkv"),  QStringLiteral("avi"),
        QStringLiteral("webm"), QStringLiteral("mov"),  QStringLiteral("ts"),
        QStringLiteral("flv"),  QStringLiteral("m4v"),  QStringLiteral("rmvb"),
        QStringLiteral("wmv"),  QStringLiteral("mpg"),  QStringLiteral("mpeg"),
        QStringLiteral("m2ts"),
    };
    return suffixes;
}

} // namespace

bool DirectoryScanner::isVideoFile(const QString &filePath)
{
    return videoSuffixes().contains(
        QFileInfo(filePath).suffix(), Qt::CaseInsensitive);
}

QStringList DirectoryScanner::scan(const QString &dirPath)
{
    const QDir dir(dirPath);
    if (!dir.exists())
        return {};

    QStringList results;
    const auto infos = dir.entryInfoList(QDir::Files | QDir::Readable | QDir::NoDotAndDotDot);
    for (const auto &fi : infos) {
        if (videoSuffixes().contains(fi.suffix(), Qt::CaseInsensitive))
            results << QDir::cleanPath(fi.absoluteFilePath());
    }

    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(results.begin(), results.end(),
              [&collator](const QString &a, const QString &b) {
                  return collator.compare(QFileInfo(a).fileName(),
                                          QFileInfo(b).fileName()) < 0;
              });
    return results;
}

} // namespace playlist
