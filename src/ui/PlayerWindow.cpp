#include "ui/PlayerWindow.h"

#include "config/AppConfig.h"
#include "core/VideoRenderer.h"
#include "ui/ProgressSlider.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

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
    statusClearTimer_ = new QTimer(this);
    statusClearTimer_->setSingleShot(true);
    statusClearTimer_->setInterval(2000);
    connect(statusClearTimer_, &QTimer::timeout, this, [this] {
        statusLabel_->setText(core_.isPaused() ? tr("已暂停") : tr("播放中"));
    });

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
    connect(&core_, &media::PlayerCore::speedChanged, this, [this](double speed) {
        showTempStatus(tr("倍速 %1x").arg(speed, 0, 'g', 2));
    });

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
        // 打开时应用全局配置的默认倍速
        const auto &cfg = config::AppConfig::instance();
        if (cfg.playbackSpeed > 0.0 && std::fabs(cfg.playbackSpeed - 1.0) > 1e-6)
            core_.setSpeed(cfg.playbackSpeed);
        core_.play();
    }
}

void PlayerWindow::showTempStatus(const QString &text)
{
    statusLabel_->setText(text);
    statusClearTimer_->start();
}

void PlayerWindow::keyPressEvent(QKeyEvent *event)
{
    const auto &cfg = config::AppConfig::instance();
    switch (event->key()) {
    case Qt::Key_Space:
        core_.toggle();
        event->accept();
        return;
    case Qt::Key_Escape:
        emit backRequested();
        event->accept();
        return;
    case Qt::Key_Left:
        core_.seekRelative(-static_cast<qint64>(cfg.seekStepSec) * 1000);
        showTempStatus(tr("后退 %1s").arg(cfg.seekStepSec));
        event->accept();
        return;
    case Qt::Key_Right:
        core_.seekRelative(static_cast<qint64>(cfg.seekStepSec) * 1000);
        showTempStatus(tr("前进 %1s").arg(cfg.seekStepSec));
        event->accept();
        return;
    case Qt::Key_Up: {
        const double v = systemVolume_.adjust(cfg.volumeStepPercent);
        if (v >= 0)
            showTempStatus(tr("音量 %1%").arg(static_cast<int>(v + 0.5)));
        else
            showTempStatus(tr("系统音量不可用"));
        event->accept();
        return;
    }
    case Qt::Key_Down: {
        const double v = systemVolume_.adjust(-cfg.volumeStepPercent);
        if (v >= 0)
            showTempStatus(tr("音量 %1%").arg(static_cast<int>(v + 0.5)));
        else
            showTempStatus(tr("系统音量不可用"));
        event->accept();
        return;
    }
    case Qt::Key_BracketLeft: {
        // 倍速：0.25x 起，按 0.25 递减，最低 0.25
        double s = core_.speed() - 0.25;
        if (s < 0.25)
            s = 4.0;
        core_.setSpeed(s);
        event->accept();
        return;
    }
    case Qt::Key_BracketRight: {
        // 倍速：+0.25，到 4.0 后回 1.0
        double s = core_.speed() + 0.25;
        if (s > 4.0 + 1e-6)
            s = 1.0;
        core_.setSpeed(s);
        event->accept();
        return;
    }
    default:
        break;
    }
    QWidget::keyPressEvent(event);
}
