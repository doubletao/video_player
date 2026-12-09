#pragma once

#include "vlc/VlcProcess.h"

#include <QWidget>

class QLabel;
class QProgressBar;
class QPushButton;

// 控制面板：我们只负责媒体队列、进度记忆与自动下一集，
// 播放本身完全交给外部 VLC（完整 VLC 界面与快捷键）。
class PlayerWindow : public QWidget {
    Q_OBJECT
public:
    explicit PlayerWindow(QWidget *parent = nullptr);
    ~PlayerWindow() override;

    // path 为文件夹或单文件（单文件时入队其所在文件夹）
    // relPath 非空时从指定文件起播（相对 path 的路径），否则从上次记录起播
    void setMediaPath(const QString &path, const QString &relPath = QString());
    void open(const QString &path);

signals:
    void backRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;

private:
    enum class ExitAction { None, SwitchTo, Back };

    void openFileInternal(const QString &file);
    void loadQueue(const QString &folder);
    int findIndex(const QString &target) const;
    QString relPathOf(int index) const;
    void startEpisode(int index);
    void onProgress(qint64 positionMs, qint64 durationMs);
    void onVlcStarted();
    void onVlcMediaEnded();
    void onVlcFailed(const QString &reason);
    void onVlcFinished();
    void persist(bool force);
    void requestExit(ExitAction action, int index = 0);
    void showStatus(const QString &text);
    void setupUi();
    static QString formatTime(qint64 ms);

    vlc::VlcProcess vlc_;
    QStringList files_;
    QString folder_;
    int index_ = -1;

    ExitAction pending_ = ExitAction::None;
    int pendingIndex_ = 0;
    bool startFailed_ = false;

    qint64 lastPosMs_ = 0;
    qint64 lastDurMs_ = 0;
    qint64 lastSavedPosMs_ = 0;

    QProgressBar *progress_ = nullptr;
    QLabel *titleLabel_ = nullptr;
    QLabel *posLabel_ = nullptr;
    QLabel *durLabel_ = nullptr;
    QLabel *statusLabel_ = nullptr;
    QPushButton *backBtn_ = nullptr;
    QPushButton *prevBtn_ = nullptr;
    QPushButton *nextBtn_ = nullptr;
};
