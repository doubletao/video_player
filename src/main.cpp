#include "config/AppConfig.h"
#include "ui/HistoryWindow.h"
#include "ui/PlayerWindow.h"

#include <QApplication>
#include <QFileDialog>
#include <QFileInfo>
#include <QStackedWidget>

int main(int argc, char *argv[])
{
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

    return app.exec();
}
