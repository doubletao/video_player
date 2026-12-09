#include "vlc/VlcProcess.h"

#include <QDir>
#include <QHostAddress>
#include <QTcpServer>

namespace vlc {

namespace {
constexpr int kPollIntervalMs = 500;
constexpr int kPollTimeoutMs = 2000; // 本轮应答超时：丢弃未凑齐的应答并重发
constexpr int kRetryIntervalMs = 400;
constexpr int kMaxRetryCount = 40; // ~16s 连不上 rc 视为失败
constexpr int kOpenGraceMs = 5000; // 起播宽限：此前 is_playing=0 不判失败
constexpr int kKillFallbackMs = 5000;
} // namespace

VlcProcess::VlcProcess(QObject *parent)
    : QObject(parent)
{
    pollTimer_.setInterval(kPollIntervalMs);
    retryTimer_.setInterval(kRetryIntervalMs);

    connect(&proc_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, &VlcProcess::onProcessFinished);
    connect(&proc_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        cleanupTimers();
        emit failed(tr("无法启动 VLC，请检查 VLC 路径设置：%1").arg(proc_.errorString()));
    });
    // 排空子进程输出，避免管道写满阻塞 VLC
    connect(&proc_, &QProcess::readyReadStandardOutput, this,
            [this] { proc_.readAllStandardOutput(); });
    connect(&proc_, &QProcess::readyReadStandardError, this,
            [this] { proc_.readAllStandardError(); });

    connect(&sock_, &QTcpSocket::connected, this, &VlcProcess::onConnected);
    connect(&sock_, &QTcpSocket::disconnected, this, &VlcProcess::onDisconnected);
    connect(&sock_, &QTcpSocket::readyRead, this, [this] {
        rxBuffer_.append(sock_.readAll());
        int nl = -1;
        while ((nl = rxBuffer_.indexOf('\n')) >= 0) {
            const QByteArray raw = rxBuffer_.left(nl);
            rxBuffer_.remove(0, nl + 1);
            handleLine(QString::fromUtf8(raw).trimmed());
        }
    });
    connect(&sock_, &QAbstractSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
                // 连接失败由 retryTimer 继续重试（状态回到 Unconnected）
                if (proc_.state() == QProcess::Running && !quitRequested_ &&
                    sock_.state() == QAbstractSocket::UnconnectedState &&
                    !retryTimer_.isActive())
                    retryTimer_.start(kRetryIntervalMs);
            });

    connect(&retryTimer_, &QTimer::timeout, this, &VlcProcess::tryConnect);
    connect(&pollTimer_, &QTimer::timeout, this, &VlcProcess::sendPoll);
    connect(&killTimer_, &QTimer::timeout, this, [this] {
        if (proc_.state() != QProcess::NotRunning)
            proc_.kill();
    });
}

VlcProcess::~VlcProcess()
{
    disconnect(&proc_, nullptr, this, nullptr);
    disconnect(&sock_, nullptr, this, nullptr);
    if (proc_.state() == QProcess::NotRunning)
        return;
    if (sock_.state() == QAbstractSocket::ConnectedState) {
        sock_.write("quit\n");
        sock_.flush();
    } else {
        proc_.terminate();
    }
    if (!proc_.waitForFinished(1500))
        proc_.kill();
    proc_.waitForFinished(500);
}

bool VlcProcess::isRunning() const
{
    return proc_.state() != QProcess::NotRunning;
}

bool VlcProcess::start(const QString &vlcPath, const QString &file, int startSec)
{
    if (proc_.state() != QProcess::NotRunning)
        return false;

    QTcpServer probe;
    if (!probe.listen(QHostAddress::LocalHost, 0)) {
        emit failed(tr("无法分配 rc 监听端口"));
        return false;
    }
    rcPort_ = probe.serverPort();
    probe.close();

    pendingCmds_.clear();
    values_.clear();
    rxBuffer_.clear();
    pollSentAt_.invalidate();
    quitRequested_ = false;
    sawPlaying_ = false;
    endedSignaled_ = false;
    retryCount_ = 0;
    upTime_.start();

    QStringList args;
    args << QStringLiteral("--extraintf=rc") << QStringLiteral("--rc-quiet")
         << QStringLiteral("--rc-host=127.0.0.1:%1").arg(rcPort_)
         << QStringLiteral("--no-one-instance");
    if (startSec > 0)
        args << QStringLiteral("--start-time=%1").arg(startSec);
    // VLC 打不开正斜杠路径（D:/... 会被当成 URL scheme），必须用原生分隔符
    args << QDir::toNativeSeparators(file);

    const QString prog = vlcPath.isEmpty() ? QStringLiteral("vlc") : vlcPath;
    proc_.start(prog, args);
    retryTimer_.start(kRetryIntervalMs);
    return true;
}

void VlcProcess::stop()
{
    if (quitRequested_ || proc_.state() == QProcess::NotRunning)
        return;
    quitRequested_ = true;
    retryTimer_.stop();
    killTimer_.start(kKillFallbackMs);
    if (sock_.state() == QAbstractSocket::ConnectedState) {
        sock_.write("quit\n");
        sock_.flush();
    } else {
        proc_.terminate();
    }
}

void VlcProcess::tryConnect()
{
    if (quitRequested_ || proc_.state() == QProcess::NotRunning) {
        retryTimer_.stop();
        return;
    }
    if (sock_.state() != QAbstractSocket::UnconnectedState)
        return;
    if (++retryCount_ > kMaxRetryCount) {
        retryTimer_.stop();
        stop();
        emit failed(tr("连接 VLC 控制接口超时"));
        return;
    }
    sock_.connectToHost(QHostAddress::LocalHost, rcPort_);
}

void VlcProcess::onConnected()
{
    retryTimer_.stop();
    retryCount_ = 0;
    emit started();
    pollTimer_.start(kPollIntervalMs);
    sendPoll();
}

void VlcProcess::onDisconnected()
{
    pollTimer_.stop();
    pendingCmds_.clear();
    values_.clear();
    if (quitRequested_ || proc_.state() != QProcess::Running)
        return;
    // 意外断开：尝试重连
    retryCount_ = 0;
    retryTimer_.start(kRetryIntervalMs);
}

void VlcProcess::sendPoll()
{
    if (sock_.state() != QAbstractSocket::ConnectedState)
        return;
    if (!pendingCmds_.isEmpty()) {
        // 应答丢失/半截数据会让 pending 永远非空，超时后丢弃本轮重发，
        // 避免进度、看完判定、自动下一集静默停摆
        if (!pollSentAt_.isValid() || pollSentAt_.elapsed() < kPollTimeoutMs)
            return;
        pendingCmds_.clear();
        values_.clear();
    }
    pendingCmds_ << QStringLiteral("is_playing") << QStringLiteral("get_time")
                 << QStringLiteral("get_length");
    pollSentAt_.start();
    sock_.write("is_playing\nget_time\nget_length\n");
}

void VlcProcess::handleLine(const QString &line)
{
    if (line.isEmpty() || pendingCmds_.isEmpty())
        return;
    bool ok = false;
    const qint64 v = line.toLongLong(&ok);
    if (!ok)
        return; // 状态事件行（status change: ...），忽略

    const QString cmd = pendingCmds_.takeFirst();
    values_[cmd] = v;
    if (!pendingCmds_.isEmpty())
        return;

    const qint64 playing = values_.value(QStringLiteral("is_playing"));
    const qint64 posSec = values_.value(QStringLiteral("get_time"));
    const qint64 durSec = values_.value(QStringLiteral("get_length"));
    values_.clear();

    if (playing == 1)
        sawPlaying_ = true;

    emit progress(posSec * 1000, durSec * 1000);

    if (quitRequested_ || endedSignaled_)
        return;
    const bool naturalEnd = playing == 0 && sawPlaying_;
    const bool openFailed =
        playing == 0 && !sawPlaying_ && upTime_.elapsed() > kOpenGraceMs;
    if (naturalEnd || openFailed) {
        endedSignaled_ = true;
        emit mediaEnded();
        stop();
    }
}

void VlcProcess::onProcessFinished()
{
    cleanupTimers();
    pendingCmds_.clear();
    values_.clear();
    if (sock_.state() != QAbstractSocket::UnconnectedState)
        sock_.abort();
    emit finished();
}

void VlcProcess::cleanupTimers()
{
    pollTimer_.stop();
    retryTimer_.stop();
    killTimer_.stop();
}

} // namespace vlc
