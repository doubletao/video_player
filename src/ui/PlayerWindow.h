#pragma once

#include "core/PlayerCore.h"
#include "core/SystemVolume.h"

#include <QWidget>

class QLabel;
class QPushButton;
class QMenu;
class QToolButton;
class ProgressSlider;
class VideoRenderer;

class PlayerWindow : public QWidget {
    Q_OBJECT
public:
    explicit PlayerWindow(QWidget *parent = nullptr);

    void setMediaPath(const QString &path);
    void open(const QString &path);

    media::PlayerCore *core() { return &core_; }

signals:
    void backRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    void setupUi();
    void updatePlayButton(bool playing);
    void showTempStatus(const QString &text);
    void rebuildTrackMenus();

    VideoRenderer *renderer_ = nullptr;
    ProgressSlider *progress_ = nullptr;
    QPushButton *playBtn_ = nullptr;
    QPushButton *backBtn_ = nullptr;
    QToolButton *audioBtn_ = nullptr;
    QToolButton *subtitleBtn_ = nullptr;
    QMenu *audioMenu_ = nullptr;
    QMenu *subtitleMenu_ = nullptr;
    QLabel *posLabel_ = nullptr;
    QLabel *durLabel_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    media::PlayerCore core_;
    SystemVolume systemVolume_;
    QTimer *statusClearTimer_ = nullptr;
};
