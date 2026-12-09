#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTcpSocket>
#include <QTimer>

namespace vlc {

// 拉起外部 VLC（完整 GUI），通过 rc 接口轮询进度并可程序化退出。
// 不干涉 VLC 自身的播放控制（seek/暂停/快捷键均由 VLC 处理）。
class VlcProcess : public QObject {
    Q_OBJECT
public:
    explicit VlcProcess(QObject *parent = nullptr);
    ~VlcProcess() override;

    bool isRunning() const;

    // startSec > 0 时通过 --start-time 从指定秒数起播
    bool start(const QString &vlcPath, const QString &file, int startSec = 0);
    // 请求退出：已连接时发 rc quit，否则 terminate；兜底 kill
    void stop();

signals:
    void started(); // rc 连接就绪，开始轮询
    void progress(qint64 positionMs, qint64 durationMs);
    void mediaEnded(); // 播放自然结束（已请求 quit）
    void failed(const QString &reason);
    void finished(); // VLC 进程已退出

private:
    void tryConnect();
    void sendPoll();
    void handleLine(const QString &line);
    void onConnected();
    void onDisconnected();
    void onProcessFinished();
    void cleanupTimers();

    QProcess proc_;
    QTcpSocket sock_;
    QTimer pollTimer_;
    QTimer retryTimer_;
    QTimer killTimer_;
    QStringList pendingCmds_;
    QHash<QString, qint64> values_;
    QByteArray rxBuffer_;
    quint16 rcPort_ = 0;
    int retryCount_ = 0;
    bool quitRequested_ = false;
    bool sawPlaying_ = false;
    bool endedSignaled_ = false;
    QElapsedTimer upTime_;
    QElapsedTimer pollSentAt_; // 本轮轮询发送时刻，用于丢弃迟到的半截应答
};

} // namespace vlc
