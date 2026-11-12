#include "config/AppConfig.h"
#include "ui/HistoryWindow.h"
#include "ui/PlayerWindow.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QStackedWidget>
#include <QTextStream>
#include <QTimer>

#ifdef Q_OS_WIN
#include <Windows.h>
#include <DbgHelp.h>
#include <cstdio>

#pragma comment(lib, "dbghelp.lib")

namespace {

// 主线程 id，便于判断 SEH 哪个线程
DWORD g_mainTid = 0;

void writeStackTrace(EXCEPTION_POINTERS *info, QFile &f)
{
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    static bool symInit = false;
    if (!symInit) {
        SymInitialize(GetCurrentProcess(), nullptr, FALSE);
        symInit = true;
    }

    char line[512];
    snprintf(line, sizeof(line), "  rip=%p rsp=%p rbp=%p\n",
             reinterpret_cast<void *>(info->ContextRecord->Rip),
             reinterpret_cast<void *>(info->ContextRecord->Rsp),
             reinterpret_cast<void *>(info->ContextRecord->Rbp));
    f.write(line);

    // 从异常上下文手工回溯：x64 无统一帧指针，改为扫描返回地址
    // 先走 StackWalk64
    STACKFRAME64 sf = {};
    sf.AddrPC.Offset = info->ContextRecord->Rip;
    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrStack.Offset = info->ContextRecord->Rsp;
    sf.AddrStack.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = info->ContextRecord->Rbp;
    sf.AddrFrame.Mode = AddrModeFlat;

    auto logAddr = [&](DWORD64 pc, int idx) {
        char symBuf[sizeof(SYMBOL_INFO) + 256];
        ZeroMemory(symBuf, sizeof(symBuf));
        auto *si = reinterpret_cast<SYMBOL_INFO *>(symBuf);
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 256;
        DWORD64 disp = 0;
        char mod[MAX_PATH] = "?";
        if (HMODULE hm;
            pc && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     reinterpret_cast<LPCSTR>(pc), &hm)) {
            GetModuleFileNameA(hm, mod, MAX_PATH);
            const char *b = strrchr(mod, '\\');
            if (b)
                memmove(mod, b + 1, strlen(b + 1) + 1);
        }
        if (SymFromAddr(GetCurrentProcess(), pc, &disp, si))
            snprintf(line, sizeof(line), "  #%d %p %s+0x%llX [%s]\n", idx,
                     reinterpret_cast<void *>(pc), si->Name, disp, mod);
        else
            snprintf(line, sizeof(line), "  #%d %p [%s]\n", idx,
                     reinterpret_cast<void *>(pc), mod);
        f.write(line);
    };

    f.write("  StackWalk:\n");
    for (int i = 0; i < 40; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, GetCurrentProcess(), nullptr, &sf,
                         info->ContextRecord, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr))
            break;
        if (sf.AddrPC.Offset == 0)
            break;
        logAddr(sf.AddrPC.Offset, i);
    }

    // 备用：扫描异常线程栈上落在已加载模块代码段的指针
    f.write("  StackScan:\n");
    const auto *stackBase = reinterpret_cast<const BYTE *>(info->ContextRecord->Rsp);
    // 向上扫 8KB（栈向低地址生长，异常时 Rsp 附近是活跃栈）
    // 实际上返回地址在更高地址（调用方），从 Rsp 向高地址扫
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    int found = 0;
    for (DWORD64 p = info->ContextRecord->Rsp;
         p + 8 <= info->ContextRecord->Rsp + 0x4000 && found < 30; p += 8) {
        DWORD64 val = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(p), &val, 8, &got) ||
            got != 8 || val < 0x10000)
            continue;
        HMODULE hm = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(val), &hm))
            continue;
        // 只要代码模块：排除 ntdll 顶层噪音可保留，都打出来
        char mod[MAX_PATH] = "?";
        GetModuleFileNameA(hm, mod, MAX_PATH);
        const char *b = strrchr(mod, '\\');
        if (b)
            memmove(mod, b + 1, strlen(b + 1) + 1);
        // 跳过明显数据指针：要求模块内偏移看起来像代码（简单保留全部）
        logAddr(val, found);
        ++found;
    }
}

LONG WINAPI m2SehHandler(EXCEPTION_POINTERS *info)
{
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    const auto *addr = info->ExceptionRecord->ExceptionAddress;
    char modName[MAX_PATH] = "?";
    HMODULE mod = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                           GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(addr), &mod);
    if (mod)
        GetModuleFileNameA(mod, modName, MAX_PATH);
    const char *base = strrchr(modName, '\\');
    base = base ? base + 1 : modName;

    // 抓 minidump 供离线分析
    const QString dumpPath = QDir::temp().filePath(QStringLiteral("video_player_crash.dmp"));
    HANDLE dump = CreateFileW(reinterpret_cast<LPCWSTR>(dumpPath.utf16()), GENERIC_WRITE, 0,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION mei{};
        mei.ThreadId = GetCurrentThreadId();
        mei.ExceptionPointers = info;
        mei.ClientPointers = FALSE;
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump,
                          static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo |
                                                     MiniDumpWithUnloadedModules),
                          &mei, nullptr, nullptr);
        CloseHandle(dump);
    }

    QFile f(QDir::temp().filePath(QStringLiteral("video_player_m2_diag.txt")));
    f.open(QIODevice::Append);
    char buf[320];
    snprintf(buf, sizeof(buf),
             "SEH code=0x%08lX addr=%p mod=%s tid=%lu mainTid=%lu dump=%s", code, addr, base,
             GetCurrentThreadId(), g_mainTid, qPrintable(dumpPath));
    f.write(buf);
    f.write("\n");
    writeStackTrace(info, f);
    f.close();
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsSet("VIDEO_PLAYER_TEST_M2")) {
        SetUnhandledExceptionFilter(m2SehHandler);
        g_mainTid = GetCurrentThreadId();
    }
#endif
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("video_player"));
    QApplication::setOrganizationName(QStringLiteral("video_player"));

    config::AppConfig::instance().load();

    QStackedWidget stack;
    stack.setWindowTitle(QStringLiteral("video_player"));
    auto *history = new HistoryWindow;
    auto *player = new PlayerWindow;
    stack.addWidget(history);
    stack.addWidget(player);
    stack.resize(1024, 640);
    stack.show();

    auto showPlayer = [&stack, player] {
        stack.setCurrentWidget(player);
        player->setFocus();
    };

    QObject::connect(history, &HistoryWindow::continuePlayRequested, &stack,
                     [showPlayer, player](const QString &folder) {
                         player->setMediaPath(folder);
                         showPlayer();
                     });
    QObject::connect(history, &HistoryWindow::openFileRequested, &stack,
                     [showPlayer, player] {
                         const QString path = QFileDialog::getOpenFileName(
                             player, QStringLiteral("打开视频文件"),
                             QString(),
                             QStringLiteral("视频文件 (*.mp4 *.mkv *.avi *.webm *.mov *.ts *.flv);;所有文件 (*.*)"));
                         if (!path.isEmpty()) {
                             player->open(path);
                             showPlayer();
                         }
                     });
    QObject::connect(history, &HistoryWindow::openFolderRequested, &stack,
                     [showPlayer, player] {
                         const QString dir = QFileDialog::getExistingDirectory(
                             player, QStringLiteral("打开文件夹"));
                         if (!dir.isEmpty()) {
                             player->setMediaPath(dir);
                             showPlayer();
                         }
                     });
    QObject::connect(player, &PlayerWindow::backRequested, &stack, [&stack, history] {
        stack.setCurrentWidget(history);
        history->setFocus();
    });

    // 命令行指定媒体文件，便于测试/快捷打开
    const QStringList args = app.arguments();
    if (args.size() > 1 && QFileInfo::exists(args.at(1))) {
        player->open(args.at(1));
        stack.setCurrentWidget(player);
    }

    // M2 自动化冒烟：VIDEO_PLAYER_TEST_M2=1 <file>
    if (qEnvironmentVariableIsSet("VIDEO_PLAYER_TEST_M2") && args.size() > 1) {
        auto *core = player->core();
        static QFile log(QDir::temp().filePath(QStringLiteral("video_player_m2_test.txt")));
        log.open(QIODevice::WriteOnly | QIODevice::Truncate);
        {
            QTextStream ts(&log);
            ts << "start\n";
            ts.flush();
        }

        auto appendLog = [](const QString &line) {
            QFile f(QDir::temp().filePath(QStringLiteral("video_player_m2_test.txt")));
            f.open(QIODevice::Append);
            QTextStream t(&f);
            t << line << "\n";
        };

        // 阶段1：seek（异步，等 500ms 后读位置）
        QTimer::singleShot(1500, [core, appendLog] {
            const qint64 p0 = core->positionMs();
            core->seekRelative(5000);
            QTimer::singleShot(500, [core, appendLog, p0] {
                const qint64 p1 = core->positionMs();
                core->seek(0);
                QTimer::singleShot(500, [core, appendLog, p0, p1] {
                    const qint64 p2 = core->positionMs();
                    // seek+5s 应接近 p0+5000；seek(0) 应接近 0（允许 500ms 播放漂移）
                    const bool okSeek = p1 > p0 + 4000 && p1 < p0 + 7000 && p2 < 800;
                    appendLog(QStringLiteral("seek pos0=%1 pos+5s=%2 pos0seek=%3 %4")
                                  .arg(p0).arg(p1).arg(p2)
                                  .arg(okSeek ? QStringLiteral("SEEK_PASS")
                                              : QStringLiteral("SEEK_FAIL")));

                    // 阶段2：2 倍速推进 1s 墙钟 ≈ 2s 内容
                    // 用 QElapsedTimer 测墙钟，避免主线程短暂阻塞导致 QTimer 迟到误判
                    const qint64 a = core->positionMs();
                    const qint64 dur = core->durationMs();
                    const double sp0 = core->speed();
                    core->setSpeed(2.0);
                    const double sp1 = core->speed();
                    appendLog(QStringLiteral("setSpeed from=%1 to=%2 posA=%3 dur=%4")
                                  .arg(sp0).arg(sp1).arg(a).arg(dur));
                    auto *wall = new QElapsedTimer;
                    wall->start();
                    for (int i = 1; i <= 5; ++i) {
                        QTimer::singleShot(200 * i, [core, appendLog, i] {
                            appendLog(QStringLiteral("t+%1ms pos=%2 speed=%3")
                                          .arg(200 * i)
                                          .arg(core->positionMs())
                                          .arg(core->speed()));
                        });
                    }
                    QTimer::singleShot(1000, [core, appendLog, a, okSeek, sp0, sp1, wall] {
                        const qint64 wallMs = wall->elapsed();
                        delete wall;
                        const qint64 b = core->positionMs();
                        core->setSpeed(1.0);
                        const qint64 delta = b - a;
                        // 按实际墙钟折算期望推进（2x）：wallMs/1000*2000，留 ±600ms 容差
                        const double expect = wallMs * 2.0;
                        const bool okSpeed = sp1 == 2.0 && delta > expect - 600 &&
                                             delta < expect + 600;
                        appendLog(QStringLiteral("speed posA=%1 posB=%2 delta=%3 wall=%4 %5")
                                      .arg(a).arg(b).arg(delta).arg(wallMs)
                                      .arg(okSpeed ? QStringLiteral("SPEED_PASS")
                                                   : QStringLiteral("SPEED_FAIL")));
                        const bool pass = okSeek && okSpeed;
                        appendLog(pass ? QStringLiteral("M2_TEST PASS")
                                       : QStringLiteral("M2_TEST FAIL"));
                        // 先停播放再退出，缩小析构窗口
                        core->close();
                        QCoreApplication::exit(pass ? 0 : 1);
                    });
                });
            });
        });
    }

    return app.exec();
}
