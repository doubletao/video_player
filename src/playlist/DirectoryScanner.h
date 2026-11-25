#pragma once

#include <QStringList>

namespace playlist {

class DirectoryScanner {
public:
    // 非递归扫描 dir 下的视频文件，按自然排序（数字感知，E2 在 E10 之前）
    static QStringList scan(const QString &dirPath);

    static bool isVideoFile(const QString &filePath);
};

} // namespace playlist
