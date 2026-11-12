#pragma once

#include <QWidget>

class QListWidget;
class QPushButton;

class HistoryWindow : public QWidget {
    Q_OBJECT
public:
    explicit HistoryWindow(QWidget *parent = nullptr);

signals:
    void continuePlayRequested(const QString &folderPath);
    void openFileRequested();
    void openFolderRequested();

private:
    void setupUi();

    QListWidget *list_ = nullptr;
    QPushButton *continueBtn_ = nullptr;
    QPushButton *deleteBtn_ = nullptr;
    QPushButton *openFileBtn_ = nullptr;
    QPushButton *openFolderBtn_ = nullptr;
};
