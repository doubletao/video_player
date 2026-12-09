#pragma once

#include <QStringList>

namespace playlist {

class DirectoryScanner {
public:
    // 非递归扫描 dir 下的视频文件，按自然排序（数字感知，E2 在 E10 之前）
    static QStringList scan(const QString &dirPath);

    // 按手动顺序重排：order 中存在的按 order 排前，新增文件按扫描序追加末尾
    static QStringList applyOrder(const QStringList &scanned,
                                  const QStringList &order);

    static bool isVideoFile(const QString &filePath);
};

} // namespace playlist
