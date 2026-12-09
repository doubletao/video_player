#pragma once

#include <QString>
#include <QStringList>
#include <QMap>

#include <vector>

namespace playlist {

// 媒体目录树节点：目录节点包含视频文件与子目录，文件节点为叶子。
// 只保留含视频的子树（无视频目录被剪枝）。
struct MediaNode {
    QString path;             // 绝对路径（文件或目录）
    QString name;             // 显示名
    bool isDir = false;
    std::vector<MediaNode> children;
};

class DirectoryScanner {
public:
    // 递归扫描 dirPath，返回以 dirPath 为根的媒体树；
    // 自然排序（数字感知，1/2/…/10/…/22 与补零 01/02 均正确），跳过隐藏目录
    static MediaNode scanTree(const QString &dirPath);

    // 按手动顺序重排树中每一层：childOrder 键为相对根目录的路径（"" 为根），
    // 值该层子项名顺序；未列出的新增项按自然序追加末尾
    static void applyOrder(MediaNode &root,
                           const QMap<QString, QStringList> &childOrder);

    // 按树的显示顺序 DFS 展平为视频文件绝对路径列表
    static QStringList collectFiles(const MediaNode &root);

    static bool isVideoFile(const QString &filePath);
};

} // namespace playlist
