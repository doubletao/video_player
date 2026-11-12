#include "ui/PlayerWindow.h"

#include "core/VideoRenderer.h"
#include "ui/ProgressSlider.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace {

QString formatTime(qint64 ms)
{
    if (ms < 0)
        ms = 0;
    const qint64 s = ms / 1000;
    const qint64 h = s / 3600;
    const qint64 m = (s % 3600) / 60;
    const qint64 sec = s % 60;
    if (h > 0)
        return QStringLiteral("%1:%2:%3")
            .arg(h, 2, 10, QLatin1Char('0'))
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(sec, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(sec, 2, 10, QLatin1Char('0'));
}

} // namespace

PlayerWindow::PlayerWindow(QWidget *parent)
    : QWidget(parent)
{
    setupUi();

    core_.setRenderer(renderer_);
    connect(&core_, &media::PlayerCore::positionChanged, this, [this](qint64 ms) {
        progress_->setPosition(static_cast<int>(ms));
        posLabel_->setText(formatTime(ms));
    });
    connect(&core_, &media::PlayerCore::durationChanged, this, [this](qint64 ms) {
        progress_->setDuration(static_cast<int>(ms));
        durLabel_->setText(formatTime(ms));
    });
    connect(&core_, &media::PlayerCore::stateChanged, this,
            [this](bool playing) { updatePlayButton(playing); });
    connect(&core_, &media::PlayerCore::endOfMedia, this, [this] {
        statusLabel_->setText(tr("播放结束"));
        progress_->setPosition(progress_->durationMs());
        posLabel_->setText(formatTime(progress_->durationMs()));
    });
    connect(&core_, &media::PlayerCore::errorOccurred, this,
            [this](const QString &msg) { statusLabel_->setText(msg); });

    connect(playBtn_, &QPushButton::clicked, &core_, &media::PlayerCore::toggle);
    connect(progress_, &ProgressSlider::seekRequested, &core_, &media::PlayerCore::seek);
}

void PlayerWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    renderer_ = new VideoRenderer(this);
    renderer_->setMinimumSize(640, 360);
    renderer_->setStyleSheet(QStringLiteral("background:#000;"));
    root->addWidget(renderer_, 1);

    auto *controlBar = new QWidget(this);
    controlBar->setStyleSheet(QStringLiteral("background:#1a1a1a;"));
    auto *controls = new QVBoxLayout(controlBar);
    controls->setContentsMargins(8, 4, 8, 4);
    controls->setSpacing(4);

    progress_ = new ProgressSlider(controlBar);
    controls->addWidget(progress_);

    auto *btnRow = new QHBoxLayout;
    backBtn_ = new QPushButton(tr("返回"), controlBar);
    playBtn_ = new QPushButton(tr("播放"), controlBar);
    posLabel_ = new QLabel(QStringLiteral("00:00"), controlBar);
    durLabel_ = new QLabel(QStringLiteral("00:00"), controlBar);
    statusLabel_ = new QLabel(tr("就绪"), controlBar);

    playBtn_->setFixedWidth(72);
    backBtn_->setFixedWidth(64);

    btnRow->addWidget(backBtn_);
    btnRow->addWidget(playBtn_);
    btnRow->addWidget(posLabel_);
    btnRow->addStretch(1);
    btnRow->addWidget(statusLabel_, 1);
    btnRow->addStretch(1);
    btnRow->addWidget(durLabel_);
    controls->addLayout(btnRow);

    root->addWidget(controlBar);

    connect(backBtn_, &QPushButton::clicked, this, &PlayerWindow::backRequested);

    setFocusPolicy(Qt::StrongFocus);
}

void PlayerWindow::updatePlayButton(bool playing)
{
    playBtn_->setText(playing ? tr("暂停") : tr("播放"));
    statusLabel_->setText(playing ? tr("播放中") : tr("已暂停"));
}

void PlayerWindow::setMediaPath(const QString &path)
{
    statusLabel_->setText(path);
}

void PlayerWindow::open(const QString &path)
{
    core_.close();
    if (core_.open(path)) {
        statusLabel_->setText(path);
        setWindowTitle(path);
        core_.play();
    }
}

void PlayerWindow::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Space:
        core_.toggle();
        event->accept();
        return;
    case Qt::Key_Escape:
        emit backRequested();
        event->accept();
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}
