#include "ui/HistoryWindow.h"

#include "config/AppConfig.h"
#include "playlist/PlayHistory.h"

#include <QColor>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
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

    list_ = new QListWidget(this);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    root->addWidget(list_, 1);

    auto *btnRow = new QHBoxLayout;
    continueBtn_ = new QPushButton(tr("继续播放"), this);
    deleteBtn_ = new QPushButton(tr("删除记录"), this);
    settingsBtn_ = new QPushButton(this);
    openFileBtn_ = new QPushButton(tr("打开文件"), this);
    openFolderBtn_ = new QPushButton(tr("打开文件夹"), this);
    btnRow->addWidget(continueBtn_);
    btnRow->addWidget(deleteBtn_);
    btnRow->addStretch(1);
    btnRow->addWidget(settingsBtn_);
    btnRow->addWidget(openFileBtn_);
    btnRow->addWidget(openFolderBtn_);
    root->addLayout(btnRow);

    connect(continueBtn_, &QPushButton::clicked, this,
            &HistoryWindow::continueCurrentItem);
    connect(list_, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *) { continueCurrentItem(); });

    connect(deleteBtn_, &QPushButton::clicked, this, [this] {
        const auto *item = list_->currentItem();
        if (!item)
            return;
        const QString folder = item->data(Qt::UserRole).toString();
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

void HistoryWindow::refresh()
{
    list_->clear();
    const auto entries = playlist::PlayHistory::instance().entries();
    if (entries.isEmpty()) {
        auto *hint = new QListWidgetItem(tr("暂无播放记录，点击「打开文件夹」开始"), list_);
        hint->setFlags(Qt::NoItemFlags);
        return;
    }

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

        auto *item = new QListWidgetItem(text, list_);
        item->setData(Qt::UserRole, e.folderPath);
        item->setToolTip(e.folderPath);
        if (missing)
            item->setForeground(QColor(150, 150, 150));
    }
    list_->setCurrentRow(0);
}

void HistoryWindow::continueCurrentItem()
{
    const auto *item = list_->currentItem();
    if (!item)
        return;
    const QString folder = item->data(Qt::UserRole).toString();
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
