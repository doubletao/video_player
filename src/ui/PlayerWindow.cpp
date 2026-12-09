#include "ui/PlayerWindow.h"

#include "config/AppConfig.h"
#include "playlist/DirectoryScanner.h"
#include "playlist/PlayHistory.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QVBoxLayout>

PlayerWindow::PlayerWindow(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
}

PlayerWindow::~PlayerWindow()
{
    persist(true);
}

void PlayerWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);

    auto *top = new QHBoxLayout;
    backBtn_ = new QPushButton(tr("返回"), this);
    titleLabel_ = new QLabel(this);
    titleLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    prevBtn_ = new QPushButton(tr("上一集"), this);
    nextBtn_ = new QPushButton(tr("下一集"), this);
    top->addWidget(backBtn_);
    top->addWidget(titleLabel_, 1);
    top->addWidget(prevBtn_);
    top->addWidget(nextBtn_);
    root->addLayout(top);

    progress_ = new QProgressBar(this);
    progress_->setTextVisible(false);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    progress_->setFixedHeight(18);
    root->addWidget(progress_);

    auto *bottom = new QHBoxLayout;
    posLabel_ = new QLabel(QStringLiteral("00:00"), this);
    statusLabel_ = new QLabel(this);
    statusLabel_->setAlignment(Qt::AlignCenter);
    statusLabel_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    durLabel_ = new QLabel(QStringLiteral("--:--"), this);
    bottom->addWidget(posLabel_);
    bottom->addWidget(statusLabel_, 1);
    bottom->addWidget(durLabel_);
    root->addLayout(bottom);

    connect(backBtn_, &QPushButton::clicked, this,
            [this] { requestExit(ExitAction::Back); });
    connect(prevBtn_, &QPushButton::clicked, this, [this] {
        if (pending_ != ExitAction::None || index_ <= 0)
            return;
        requestExit(ExitAction::SwitchTo, index_ - 1);
    });
    connect(nextBtn_, &QPushButton::clicked, this, [this] {
        if (pending_ != ExitAction::None || index_ < 0 ||
            index_ + 1 >= files_.size())
            return;
        requestExit(ExitAction::SwitchTo, index_ + 1);
    });

    connect(&vlc_, &vlc::VlcProcess::started, this, &PlayerWindow::onVlcStarted);
    connect(&vlc_, &vlc::VlcProcess::progress, this, &PlayerWindow::onProgress);
    connect(&vlc_, &vlc::VlcProcess::mediaEnded, this,
            &PlayerWindow::onVlcMediaEnded);
    connect(&vlc_, &vlc::VlcProcess::failed, this, &PlayerWindow::onVlcFailed);
    connect(&vlc_, &vlc::VlcProcess::finished, this, &PlayerWindow::onVlcFinished);
}

void PlayerWindow::setMediaPath(const QString &path, const QString &relPath)
{
    const QFileInfo fi(path);
    if (fi.isFile()) {
        openFileInternal(path);
        return;
    }

    loadQueue(path);
    const auto entry = playlist::PlayHistory::instance().find(folder_);
    if (files_.isEmpty()) {
        index_ = -1;
        titleLabel_->setText(folder_);
        showStatus(tr("文件夹中没有视频文件"));
        return;
    }

    // 指定文件优先，其次上次记录，最后第一集
    int idx = findIndex(relPath);
    if (idx < 0)
        idx = findIndex(entry.lastFileName);
    startEpisode(idx >= 0 ? idx : 0);
}

void PlayerWindow::open(const QString &path)
{
    openFileInternal(path);
}

void PlayerWindow::openFileInternal(const QString &file)
{
    const QString clean = QDir::cleanPath(QFileInfo(file).absoluteFilePath());
    loadQueue(QFileInfo(file).path());

    int idx = files_.indexOf(clean);
    if (idx < 0) {
        files_ = QStringList{clean};
        idx = 0;
    }
    startEpisode(idx);
}

void PlayerWindow::loadQueue(const QString &folder)
{
    folder_ = playlist::PlayHistory::normalizeFolder(folder);
    const auto entry = playlist::PlayHistory::instance().find(folder_);
    auto mediaTree = playlist::DirectoryScanner::scanTree(folder_);
    playlist::DirectoryScanner::applyOrder(mediaTree, entry.childOrder);
    files_ = playlist::DirectoryScanner::collectFiles(mediaTree);
}

int PlayerWindow::findIndex(const QString &target) const
{
    if (target.isEmpty())
        return -1;
    const QDir dir(folder_);
    // 精确匹配相对路径；旧记录为纯文件名，回退到 basename 匹配
    const bool plainName = !target.contains(QLatin1Char('/'));
    for (int i = 0; i < files_.size(); ++i) {
        const QString rel = dir.relativeFilePath(files_.at(i));
        if (rel == target || (plainName && QFileInfo(rel).fileName() == target))
            return i;
    }
    return -1;
}

QString PlayerWindow::relPathOf(int index) const
{
    if (index < 0 || index >= files_.size())
        return {};
    return QDir(folder_).relativeFilePath(files_.at(index));
}

void PlayerWindow::startEpisode(int index)
{
    if (index < 0 || index >= files_.size()) {
        showStatus(tr("没有可播放的视频"));
        return;
    }
    index_ = index;
    pending_ = ExitAction::None;
    startFailed_ = false;

    const QString file = files_.at(index);
    const QString name = relPathOf(index);
    auto &hist = playlist::PlayHistory::instance();
    const auto prev = hist.find(folder_);
    const bool sameFile = !prev.lastFileName.isEmpty() &&
                          (prev.lastFileName == name ||
                           (!prev.lastFileName.contains(QLatin1Char('/')) &&
                            QFileInfo(name).fileName() == prev.lastFileName));

    const qint64 resumeMs = sameFile ? prev.positionMs : 0;
    qint64 durMs = sameFile ? prev.durationMs : 0;

    // 设计：position < 片头 N 秒则跳到 N；恢复点贴近结尾时钳制
    const auto &cfg = config::AppConfig::instance();
    qint64 startSec = resumeMs / 1000;
    if (startSec < cfg.skipIntroSec)
        startSec = cfg.skipIntroSec;
    const qint64 durSec = durMs / 1000;
    if (durSec > 0) {
        if (resumeMs > 0 && startSec > durSec - 5)
            startSec = qMax<qint64>(0, durSec - 5);
        else if (resumeMs == 0 && startSec >= durSec)
            startSec = 0;
    }

    lastPosMs_ = startSec * 1000;
    lastDurMs_ = durMs;
    lastSavedPosMs_ = lastPosMs_;

    playlist::HistoryEntry e = prev;
    e.folderPath = folder_;
    e.lastFileName = name;
    e.positionMs = lastPosMs_;
    e.durationMs = durMs;
    e.lastPlayedAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    if (!sameFile)
        e.watched = false;
    hist.upsert(e);

    // 相对路径中的分隔符换成 " / "，避免与标题里的括号混淆
    const QString displayName =
        QString(name).replace(QLatin1Char('/'), QStringLiteral(" / "));
    titleLabel_->setText(tr("%1  (%2/%3)")
                              .arg(displayName)
                              .arg(index + 1)
                              .arg(files_.size()));
    progress_->setRange(0, durSec > 0 ? int(durSec) : 0);
    progress_->setValue(int(startSec));
    posLabel_->setText(formatTime(lastPosMs_));
    durLabel_->setText(durMs > 0 ? formatTime(durMs) : QStringLiteral("--:--"));
    showStatus(tr("正在启动 VLC..."));

    if (!vlc_.start(cfg.vlcPath, file, int(startSec)))
        showStatus(tr("VLC 启动失败"));
}

void PlayerWindow::onVlcStarted()
{
    showStatus(tr("播放中"));
}

void PlayerWindow::onProgress(qint64 positionMs, qint64 durationMs)
{
    lastPosMs_ = positionMs;
    if (durationMs > 0)
        lastDurMs_ = durationMs;

    const qint64 dur = lastDurMs_;
    if (dur > 0) {
        progress_->setRange(0, int(dur / 1000));
        progress_->setValue(int(positionMs / 1000));
        durLabel_->setText(formatTime(dur));
    }
    posLabel_->setText(formatTime(positionMs));
    persist(false);

    if (pending_ != ExitAction::None || dur <= 0 || index_ < 0)
        return;

    const auto &cfg = config::AppConfig::instance();
    const bool watched = positionMs * 100 >= dur * cfg.watchedPercent;
    const qint64 outroMs = qint64(cfg.skipOutroSec) * 1000;
    // 片尾触发仅对足够长的视频生效，避免短片被立即切走
    const bool outro = positionMs > 0 && outroMs > 0 && dur >= outroMs * 2 &&
                       (dur - positionMs) <= outroMs;
    if (watched || outro)
        requestExit(ExitAction::SwitchTo, index_ + 1);
}

void PlayerWindow::onVlcMediaEnded()
{
    if (pending_ == ExitAction::None)
        requestExit(ExitAction::SwitchTo, index_ + 1);
}

void PlayerWindow::onVlcFailed(const QString &reason)
{
    startFailed_ = true;
    showStatus(reason);
}

void PlayerWindow::onVlcFinished()
{
    const ExitAction action = pending_;
    const int idx = pendingIndex_;
    pending_ = ExitAction::None;
    persist(true);

    if (startFailed_) {
        // 留在本页展示错误，由用户点「返回」
        startFailed_ = false;
        return;
    }
    if (action == ExitAction::SwitchTo && idx >= 0 && idx < files_.size())
        startEpisode(idx);
    else
        emit backRequested();
}

void PlayerWindow::persist(bool force)
{
    if (index_ < 0 || index_ >= files_.size())
        return;
    if (!force && qAbs(lastPosMs_ - lastSavedPosMs_) < 2000)
        return;

    const auto &cfg = config::AppConfig::instance();
    auto &hist = playlist::PlayHistory::instance();
    auto e = hist.find(folder_);
    e.folderPath = folder_;
    e.lastFileName = relPathOf(index_);
    e.positionMs = lastPosMs_;
    e.durationMs = lastDurMs_;
    e.lastPlayedAt = QDateTime::currentDateTime().toString(Qt::ISODate);
    if (lastDurMs_ > 0 && lastPosMs_ * 100 >= lastDurMs_ * cfg.watchedPercent)
        e.watched = true;
    hist.upsert(e);
    lastSavedPosMs_ = lastPosMs_;
}

void PlayerWindow::requestExit(ExitAction action, int index)
{
    if (action == ExitAction::SwitchTo && (index < 0 || index >= files_.size()))
        action = ExitAction::Back;

    persist(true);
    pending_ = action;
    pendingIndex_ = index;

    if (!vlc_.isRunning()) {
        pending_ = ExitAction::None;
        if (action == ExitAction::SwitchTo)
            startEpisode(index);
        else
            emit backRequested();
        return;
    }
    vlc_.stop();
}

void PlayerWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        requestExit(ExitAction::Back);
        return;
    }
    QWidget::keyPressEvent(event);
}

void PlayerWindow::showStatus(const QString &text)
{
    statusLabel_->setText(text);
}

QString PlayerWindow::formatTime(qint64 ms)
{
    const qint64 totalSec = ms / 1000;
    const qint64 h = totalSec / 3600;
    const qint64 m = (totalSec % 3600) / 60;
    const qint64 s = totalSec % 60;
    if (h > 0)
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2")
        .arg(m)
        .arg(s, 2, 10, QLatin1Char('0'));
}
