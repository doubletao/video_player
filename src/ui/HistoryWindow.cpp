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
#include <QTreeWidget>
#include <QVBoxLayout>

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
    connect(upBtn_, &QPushButton::clicked, this,
            [this] { moveCurrentChild(-1); });
    connect(downBtn_, &QPushButton::clicked, this,
            [this] { moveCurrentChild(+1); });

    connect(tree_, &QTreeWidget::itemExpanded, this,
            [this](QTreeWidgetItem *item) {
                if (!item)
                    return;
                expanded_.insert(item->data(0, Qt::UserRole).toString());
                loadChildren(item);
            });
    connect(tree_, &QTreeWidget::itemCollapsed, this,
            [this](QTreeWidgetItem *item) {
                if (item)
                    expanded_.remove(item->data(0, Qt::UserRole).toString());
            });
    connect(tree_, &QTreeWidget::itemSelectionChanged, this,
            &HistoryWindow::updateButtons);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem *item, int) {
                if (!item)
                    return;
                if (!item->parent() &&
                    item->data(0, Qt::UserRole).toString().isEmpty())
                    return; // 空历史提示项
                if (item->parent())
                    playChildItem(item);
                else
                    playFolderItem(item);
            });

    connect(deleteBtn_, &QPushButton::clicked, this, [this] {
        auto *item = tree_->currentItem();
        if (!item || item->parent())
            return;
        const QString folder = item->data(0, Qt::UserRole).toString();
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
        item && !item->data(0, Qt::UserRole).toString().isEmpty();
    auto *root = itemValid ? item->parent() : nullptr;
    const int childIdx = root ? root->indexOfChild(item) : -1;

    continueBtn_->setEnabled(itemValid && !root);
    deleteBtn_->setEnabled(itemValid && !root);
    upBtn_->setEnabled(root && childIdx > 0);
    downBtn_->setEnabled(root && childIdx >= 0 &&
                         childIdx + 1 < root->childCount());
}

void HistoryWindow::refresh()
{
    // 记住当前选中（文件夹 + 子项文件名），重建后尽量恢复，避免跳回第一行
    QString selectedFolder;
    QString selectedFile;
    if (const auto *cur = tree_->currentItem()) {
        if (cur->parent()) {
            selectedFolder = cur->parent()->data(0, Qt::UserRole).toString();
            selectedFile = cur->data(0, Qt::UserRole).toString();
        } else {
            selectedFolder = cur->data(0, Qt::UserRole).toString();
        }
    }

    tree_->clear();
    const auto entries = playlist::PlayHistory::instance().entries();
    if (entries.isEmpty()) {
        expanded_.clear();
        auto *hint = new QTreeWidgetItem(tree_,
                                         QStringList{tr("暂无播放记录，点击「打开文件夹」开始")});
        hint->setFlags(Qt::NoItemFlags);
        updateButtons();
        return;
    }

    // 失效条目的展开状态不再保留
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
        item->setData(0, Qt::UserRole, e.folderPath);
        item->setToolTip(0, e.folderPath);
        if (missing)
            item->setForeground(0, QColor(150, 150, 150));

        validFolders.insert(e.folderPath);
        if (e.folderPath == selectedFolder)
            restore = item;
        if (!missing && expanded_.contains(e.folderPath)) {
            item->setExpanded(true);
            // 不依赖 itemExpanded 的信号触发时机（空子项可能不发射）
            loadChildren(item);
        }
    }

    expanded_ = validFolders.intersect(expanded_);
    QTreeWidgetItem *target = restore ? restore : tree_->topLevelItem(0);
    if (target && !selectedFile.isEmpty()) {
        for (int i = 0; i < target->childCount(); ++i) {
            if (target->child(i)->data(0, Qt::UserRole).toString() == selectedFile) {
                target = target->child(i);
                break;
            }
        }
    }
    tree_->setCurrentItem(target);
    updateButtons();
}

QString HistoryWindow::childText(const QString &fileName, int index,
                                 bool current)
{
    // 先拼好序号再插入文件名，避免文件名中的 %N 被后续 arg 误替换
    QString text = QStringLiteral("%1. ").arg(index + 1) + fileName;
    if (current)
        text += QStringLiteral("  ▶ 当前");
    return text;
}

void HistoryWindow::loadChildren(QTreeWidgetItem *root)
{
    if (!root || root->childCount() > 0)
        return;
    const QString folder = root->data(0, Qt::UserRole).toString();
    if (folder.isEmpty())
        return;

    const auto entry = playlist::PlayHistory::instance().find(folder);
    auto files = playlist::DirectoryScanner::scan(folder);
    files = playlist::DirectoryScanner::applyOrder(files, entry.fileOrder);

    for (int i = 0; i < files.size(); ++i) {
        const QString name = QFileInfo(files.at(i)).fileName();
        const bool current = name == entry.lastFileName;
        auto *child = new QTreeWidgetItem(QStringList{childText(name, i, current)});
        child->setData(0, Qt::UserRole, name);
        child->setData(0, Qt::UserRole + 1, current);
        root->addChild(child);
    }
}

void HistoryWindow::renumberChildren(QTreeWidgetItem *root)
{
    for (int i = 0; i < root->childCount(); ++i) {
        auto *child = root->child(i);
        child->setText(0, childText(child->data(0, Qt::UserRole).toString(), i,
                                    child->data(0, Qt::UserRole + 1).toBool()));
    }
}

void HistoryWindow::persistOrder(QTreeWidgetItem *root)
{
    QStringList order;
    for (int i = 0; i < root->childCount(); ++i)
        order << root->child(i)->data(0, Qt::UserRole).toString();
    playlist::PlayHistory::instance().setFileOrder(
        root->data(0, Qt::UserRole).toString(), order);
}

void HistoryWindow::moveCurrentChild(int delta)
{
    auto *child = tree_->currentItem();
    if (!child || !child->parent())
        return;
    auto *root = child->parent();
    const int idx = root->indexOfChild(child);
    const int to = idx + delta;
    if (to < 0 || to >= root->childCount())
        return;
    root->takeChild(idx);
    root->insertChild(to, child);
    renumberChildren(root);
    persistOrder(root);
    tree_->setCurrentItem(child);
    updateButtons();
}

void HistoryWindow::playFolderItem(QTreeWidgetItem *item)
{
    const QString folder = item ? item->data(0, Qt::UserRole).toString() : QString();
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

void HistoryWindow::playChildItem(QTreeWidgetItem *child)
{
    if (!child || !child->parent())
        return;
    const QString folder = child->parent()->data(0, Qt::UserRole).toString();
    const QString file = child->data(0, Qt::UserRole).toString();
    if (folder.isEmpty() || file.isEmpty())
        return;

    // 窗口可能开很久，目录/文件可能已被移走
    const QString path = QDir(folder).filePath(file);
    if (!QFileInfo::exists(path)) {
        QMessageBox::warning(this, tr("文件失效"),
                             tr("文件不存在：\n%1").arg(path));
        return;
    }
    emit playFileRequested(folder, file);
}

void HistoryWindow::continueCurrentItem()
{
    auto *item = tree_->currentItem();
    if (!item || item->parent())
        return;
    playFolderItem(item);
}
