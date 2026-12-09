#include "ui/HistoryWindow.h"

#include "config/AppConfig.h"
#include "playlist/DirectoryScanner.h"
#include "playlist/PlayHistory.h"

#include <QColor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

// QTreeWidgetItem 的 item data 用途
constexpr int kRolePath = Qt::UserRole;        // 仅根项：历史根目录绝对路径
constexpr int kRoleIsDir = Qt::UserRole + 1;   // 该节点是否目录
constexpr int kRoleRelPath = Qt::UserRole + 2; // 相对根目录的路径（根项 ""）
constexpr int kRoleCurrent = Qt::UserRole + 3; // 是否当前播放集
constexpr int kRoleAbsPath = Qt::UserRole + 4; // 节点绝对路径（记录展开状态）
constexpr int kRoleName = Qt::UserRole + 5;    // 节点显示名（排序持久化用）

QString childRelPath(const QString &parentRel, const QString &name)
{
    return parentRel.isEmpty() ? name : parentRel + QLatin1Char('/') + name;
}

bool isCurrentFile(const QString &childRel, const QString &entryLast)
{
    if (entryLast.isEmpty())
        return false;
    if (childRel == entryLast)
        return true;
    // 旧数据为纯文件名，回退到文件名匹配
    return !entryLast.contains(QLatin1Char('/')) &&
           childRel.section(QLatin1Char('/'), -1) == entryLast;
}

} // namespace

HistoryWindow::HistoryWindow(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
    refresh();
}

void HistoryWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);

    tree_ = new QTreeWidget(this);
    tree_->setHeaderHidden(true);
    tree_->setSelectionMode(QAbstractItemView::SingleSelection);
    tree_->setRootIsDecorated(true);
    tree_->setExpandsOnDoubleClick(false); // 双击目录手动切换，避免与双击播放冲突
    root->addWidget(tree_, 1);

    auto *btnRow = new QHBoxLayout;
    continueBtn_ = new QPushButton(tr("继续播放"), this);
    deleteBtn_ = new QPushButton(tr("删除记录"), this);
    upBtn_ = new QPushButton(tr("上移"), this);
    downBtn_ = new QPushButton(tr("下移"), this);
    settingsBtn_ = new QPushButton(this);
    openFileBtn_ = new QPushButton(tr("打开文件"), this);
    openFolderBtn_ = new QPushButton(tr("打开文件夹"), this);
    btnRow->addWidget(continueBtn_);
    btnRow->addWidget(deleteBtn_);
    btnRow->addWidget(upBtn_);
    btnRow->addWidget(downBtn_);
    btnRow->addStretch(1);
    btnRow->addWidget(settingsBtn_);
    btnRow->addWidget(openFileBtn_);
    btnRow->addWidget(openFolderBtn_);
    root->addLayout(btnRow);

    connect(continueBtn_, &QPushButton::clicked, this,
            &HistoryWindow::continueCurrentItem);
    connect(upBtn_, &QPushButton::clicked, this, [this] { moveCurrentItem(-1); });
    connect(downBtn_, &QPushButton::clicked, this, [this] { moveCurrentItem(+1); });

    connect(tree_, &QTreeWidget::itemExpanded, this,
            [this](QTreeWidgetItem *item) {
                if (item && item->parent())
                    expandedState_.insert(item->data(0, kRoleAbsPath).toString(), true);
            });
    connect(tree_, &QTreeWidget::itemCollapsed, this,
            [this](QTreeWidgetItem *item) {
                if (item && item->parent())
                    expandedState_.insert(item->data(0, kRoleAbsPath).toString(), false);
            });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this,
            &HistoryWindow::updateButtons);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *item, int) {
                if (!item)
                    return;
                if (!item->parent()) {
                    playFolderItem(item); // 根项：继续播放
                    return;
                }
                if (item->data(0, kRoleIsDir).toBool()) {
                    item->setExpanded(!item->isExpanded());
                    return;
                }
                playFileItem(item);
            });

    connect(deleteBtn_, &QPushButton::clicked, this, [this] {
        auto *item = tree_->currentItem();
        if (!item || item->parent())
            return;
        const QString folder = item->data(0, kRolePath).toString();
        if (folder.isEmpty())
            return;
        playlist::PlayHistory::instance().remove(folder);
        refresh();
    });

    connect(settingsBtn_, &QPushButton::clicked, this, [this] {
        auto &cfg = config::AppConfig::instance();
        const QString startDir =
            cfg.vlcPath.isEmpty() ? QString() : QFileInfo(cfg.vlcPath).path();
        const QString path = QFileDialog::getOpenFileName(
            this, tr("选择 VLC 可执行文件"), startDir,
            tr("VLC (vlc.exe);;所有文件 (*.*)"));
        if (path.isEmpty())
            return;
        cfg.vlcPath = path;
        cfg.save();
        updateSettingsButton();
    });

    connect(openFileBtn_, &QPushButton::clicked, this,
            &HistoryWindow::openFileRequested);
    connect(openFolderBtn_, &QPushButton::clicked, this,
            &HistoryWindow::openFolderRequested);

    updateSettingsButton();
    updateButtons();
}

void HistoryWindow::updateSettingsButton()
{
    const QString vlc = config::AppConfig::instance().vlcPath;
    if (vlc.isEmpty()) {
        settingsBtn_->setText(tr("设置 VLC 路径"));
        settingsBtn_->setToolTip(tr("未设置 VLC，播放前请先选择 vlc.exe"));
    } else {
        settingsBtn_->setText(tr("VLC: %1").arg(vlc));
        settingsBtn_->setToolTip(vlc);
    }
}

void HistoryWindow::updateButtons()
{
    auto *item = tree_->currentItem();
    const bool itemValid =
        item && !item->data(0, kRolePath).toString().isEmpty();
    auto *parent = itemValid ? item->parent() : nullptr;
    const int idx = parent ? parent->indexOfChild(item) : -1;

    continueBtn_->setEnabled(itemValid && !parent);
    deleteBtn_->setEnabled(itemValid && !parent);
    upBtn_->setEnabled(parent && idx > 0);
    downBtn_->setEnabled(parent && idx >= 0 && idx + 1 < parent->childCount());
}

void HistoryWindow::refresh()
{
    // 记住当前选中（根目录绝对路径 + 相对路径），重建后尽量恢复
    QString selectedFolder;
    QString selectedRel;
    {
        const auto *cur = tree_->currentItem();
        if (const auto *top = cur ? topLevelOf(cur) : nullptr) {
            selectedFolder = top->data(0, kRolePath).toString();
            if (cur != top)
                selectedRel = relPathOf(cur);
        }
    }

    tree_->clear();
    const auto entries = playlist::PlayHistory::instance().entries();
    if (entries.isEmpty()) {
        expandedState_.clear();
        auto *hint = new QTreeWidgetItem(tree_,
                                         QStringList{tr("暂无播放记录，点击「打开文件夹」开始")});
        hint->setFlags(Qt::NoItemFlags);
        updateButtons();
        return;
    }

    QSet<QString> validFolders;
    QTreeWidgetItem *restore = nullptr;

    for (const auto &e : entries) {
        const bool missing = !QFileInfo::exists(e.folderPath);
        const int pct = e.durationMs > 0
                            ? int(e.positionMs * 100 / e.durationMs)
                            : 0;

        QString text;
        if (missing)
            text += tr("[失效] ");
        text += e.folderPath;
        if (!e.lastFileName.isEmpty())
            text += QStringLiteral("  |  ") + e.lastFileName;
        if (e.watched)
            text += tr("  [已看]");
        else if (pct > 0)
            text += QStringLiteral("  %1%").arg(pct);

        auto *item = new QTreeWidgetItem(tree_, QStringList{text});
        item->setData(0, kRolePath, e.folderPath);
        item->setData(0, kRoleIsDir, true);
        item->setData(0, kRoleRelPath, QString());
        item->setData(0, kRoleAbsPath, e.folderPath);
        item->setToolTip(0, e.folderPath);

        validFolders.insert(e.folderPath);
        if (e.folderPath == selectedFolder)
            restore = item;
        if (missing) {
            item->setForeground(0, QColor(150, 150, 150));
            continue; // 失效目录不扫描
        }

        // 一次性构建整棵树：各层立即有子项，展开箭头才会显示
        auto mediaTree = playlist::DirectoryScanner::scanTree(e.folderPath);
        playlist::DirectoryScanner::applyOrder(mediaTree, e.childOrder);
        bool currentMarked = false;
        buildChildren(item, mediaTree, e, QString(), currentMarked);

        const bool expand =
            expandedState_.contains(e.folderPath) ? expandedState_.value(e.folderPath)
                                                  : true; // 根默认展开
        item->setExpanded(expand);
    }

    // 失效根目录的展开状态不再保留
    for (auto it = expandedState_.begin(); it != expandedState_.end();) {
        if (validFolders.contains(it.key()))
            ++it;
        else
            it = expandedState_.erase(it);
    }

    QTreeWidgetItem *target = restore ? restore : tree_->topLevelItem(0);
    if (target && !selectedRel.isEmpty()) {
        auto *found = findChildByRel(target, selectedRel);
        if (found)
            target = found;
    }
    tree_->setCurrentItem(target);
    updateButtons();
}

QTreeWidgetItem *HistoryWindow::findChildByRel(QTreeWidgetItem *root,
                                               const QString &relPath)
{
    if (!root || relPath.isEmpty())
        return nullptr;
    for (int i = 0; i < root->childCount(); ++i) {
        auto *child = root->child(i);
        if (relPathOf(child) == relPath)
            return child;
        if (auto *found = findChildByRel(child, relPath))
            return found;
    }
    return nullptr;
}

QString HistoryWindow::nodeText(const QString &name, int index, bool current)
{
    // 先拼好序号再插入文件名，避免文件名中的 %N 被后续 arg 误替换
    QString text = QStringLiteral("%1. ").arg(index + 1) + name;
    if (current)
        text += QStringLiteral("  ▶ 当前");
    return text;
}

void HistoryWindow::buildChildren(QTreeWidgetItem *parentItem,
                                  const playlist::MediaNode &node,
                                  const playlist::HistoryEntry &entry,
                                  const QString &parentRel, bool &currentMarked)
{
    for (size_t i = 0; i < node.children.size(); ++i) {
        const auto &child = node.children.at(i);
        const QString childRel = childRelPath(parentRel, child.name);

        // 当前集：精确匹配相对路径；旧数据为纯文件名，回退到文件名匹配。
        // 只标第一个命中的文件（旧数据跨季同名时不会多处标记）
        // 当前集只标第一个命中的文件（旧数据跨季同名时不会多处标记）
        const bool current = !child.isDir && !currentMarked &&
                             isCurrentFile(childRel, entry.lastFileName);
        if (current)
            currentMarked = true;

        auto *item =
            new QTreeWidgetItem(QStringList{nodeText(child.name, int(i), current)});
        item->setData(0, kRoleIsDir, child.isDir);
        item->setData(0, kRoleRelPath, childRel);
        item->setData(0, kRoleAbsPath, child.path);
        item->setData(0, kRoleCurrent, current);
        item->setData(0, kRoleName, child.name);
        item->setToolTip(0, childRel);
        parentItem->addChild(item);

        if (!child.isDir)
            continue;

        // 子节点已在下方建好，箭头立即显示
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
        const bool expand = expandedState_.contains(child.path)
                                ? expandedState_.value(child.path)
                                : false;
        item->setExpanded(expand); // 先展开再建子项会触发信号导致递归构建
        buildChildren(item, child, entry, childRel, currentMarked);
    }
}

QString HistoryWindow::relPathOf(const QTreeWidgetItem *item)
{
    return item ? item->data(0, kRoleRelPath).toString() : QString();
}

QTreeWidgetItem *HistoryWindow::topLevelOf(const QTreeWidgetItem *item)
{
    auto *it = const_cast<QTreeWidgetItem *>(item);
    while (it && it->parent())
        it = it->parent();
    return it;
}

void HistoryWindow::renumberSiblings(QTreeWidgetItem *parent)
{
    if (!parent)
        return;
    for (int i = 0; i < parent->childCount(); ++i) {
        auto *child = parent->child(i);
        child->setText(0, nodeText(child->data(0, kRoleName).toString(), i,
                                   child->data(0, kRoleCurrent).toBool()));
    }
}

void HistoryWindow::persistOrder(QTreeWidgetItem *item)
{
    if (!item || !item->parent())
        return;
    auto *parent = item->parent();
    QStringList order;
    for (int i = 0; i < parent->childCount(); ++i)
        order << parent->child(i)->data(0, kRoleName).toString();
    const auto *top = topLevelOf(item);
    playlist::PlayHistory::instance().setChildOrder(
        top->data(0, kRolePath).toString(), relPathOf(parent), order);
}

void HistoryWindow::moveCurrentItem(int delta)
{
    auto *item = tree_->currentItem();
    if (!item || !item->parent())
        return;
    auto *parent = item->parent();
    const int idx = parent->indexOfChild(item);
    const int to = idx + delta;
    if (to < 0 || to >= parent->childCount())
        return;
    parent->takeChild(idx);
    parent->insertChild(to, item);
    renumberSiblings(parent);
    persistOrder(item);
    tree_->setCurrentItem(item);
    updateButtons();
}

void HistoryWindow::playFolderItem(QTreeWidgetItem *item)
{
    const QString folder = item ? item->data(0, kRolePath).toString() : QString();
    if (folder.isEmpty())
        return;

    if (!QFileInfo::exists(folder)) {
        const auto ret = QMessageBox::warning(
            this, tr("路径失效"),
            tr("文件夹不存在：\n%1\n\n是否删除该记录？").arg(folder),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (ret == QMessageBox::Yes) {
            playlist::PlayHistory::instance().remove(folder);
            refresh();
        }
        return;
    }
    emit continuePlayRequested(folder);
}

void HistoryWindow::playFileItem(QTreeWidgetItem *fileItem)
{
    if (!fileItem || !fileItem->parent())
        return;
    const auto *top = topLevelOf(fileItem);
    const QString folder = top->data(0, kRolePath).toString();
    const QString relPath = relPathOf(fileItem);
    if (folder.isEmpty() || relPath.isEmpty())
        return;

    // 窗口可能开很久，目录/文件可能已被移走
    const QString path = QDir(folder).filePath(relPath);
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("文件失效"),
                             tr("文件不存在：\n%1").arg(path));
        return;
    }
    emit playFileRequested(folder, relPath);
}

void HistoryWindow::continueCurrentItem()
{
    auto *item = tree_->currentItem();
    if (!item || item->parent())
        return;
    playFolderItem(item);
}
