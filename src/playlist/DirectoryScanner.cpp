#include "playlist/DirectoryScanner.h"

#include <QCollator>
#include <QDir>
#include <QFileInfo>

#include <algorithm>
#include <functional>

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

// 自然排序：数字段按数值比较（1 < 2 < 10 < 11 < 22），补零与否均可
bool naturalLess(const QString &a, const QString &b)
{
    static QCollator collator = [] {
        QCollator c;
        c.setNumericMode(true);
        c.setCaseSensitivity(Qt::CaseInsensitive);
        return c;
    }();
    return collator.compare(a, b) < 0;
}

// order 中存在的按 order 排前，其余保持原序（原序为自然排序）追加末尾
void reorderChildren(std::vector<MediaNode> &children, const QStringList &order)
{
    std::vector<MediaNode> result;
    std::vector<bool> taken(children.size(), false);
    for (const QString &name : order) {
        for (size_t i = 0; i < children.size(); ++i) {
            if (!taken[i] && children[i].name == name) {
                result.push_back(std::move(children[i]));
                taken[i] = true;
                break;
            }
        }
    }
    for (size_t i = 0; i < children.size(); ++i) {
        if (!taken[i])
            result.push_back(std::move(children[i]));
    }
    children = std::move(result);
}

MediaNode scanNode(const QDir &dir)
{
    MediaNode node;
    node.path = dir.absolutePath();
    node.name = dir.dirName();
    node.isDir = true;

    const auto infos = dir.entryInfoList(QDir::Files | QDir::Readable |
                                         QDir::NoDotAndDotDot);
    for (const auto &fi : infos) {
        if (!videoSuffixes().contains(fi.suffix(), Qt::CaseInsensitive))
            continue;
        MediaNode file;
        file.path = QDir::cleanPath(fi.absoluteFilePath());
        file.name = fi.fileName();
        file.isDir = false;
        node.children.push_back(std::move(file));
    }

    const auto subDirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto &fi : subDirs) {
        MediaNode child = scanNode(QDir(fi.absoluteFilePath()));
        if (!child.children.empty()) // 无视频的子树剪枝
            node.children.push_back(std::move(child));
    }

    std::sort(node.children.begin(), node.children.end(),
              [](const MediaNode &a, const MediaNode &b) {
                  return naturalLess(a.name, b.name);
              });
    return node;
}

} // namespace

bool DirectoryScanner::isVideoFile(const QString &filePath)
{
    return videoSuffixes().contains(
        QFileInfo(filePath).suffix(), Qt::CaseInsensitive);
}

MediaNode DirectoryScanner::scanTree(const QString &dirPath)
{
    const QDir dir(dirPath);
    if (!dir.exists())
        return {};
    return scanNode(dir);
}

void DirectoryScanner::applyOrder(MediaNode &root,
                                  const QMap<QString, QStringList> &childOrder)
{
    // relDir 对应当前节点相对根目录的路径
    std::function<void(MediaNode &, const QString &)> walk =
        [&](MediaNode &node, const QString &relDir) {
            reorderChildren(node.children, childOrder.value(relDir));
            for (auto &child : node.children) {
                if (!child.isDir)
                    continue;
                const QString childRel =
                    relDir.isEmpty() ? child.name : relDir + QLatin1Char('/') + child.name;
                walk(child, childRel);
            }
        };
    walk(root, QString());
}

QStringList DirectoryScanner::collectFiles(const MediaNode &root)
{
    QStringList files;
    for (const auto &child : root.children) {
        if (child.isDir) {
            files << collectFiles(child);
        } else {
            files << child.path;
        }
    }
    return files;
}

} // namespace playlist
