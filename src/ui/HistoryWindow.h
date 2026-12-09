#pragma once

#include <QSet>
#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;
class QPushButton;

class HistoryWindow : public QWidget {
    Q_OBJECT
public:
    explicit HistoryWindow(QWidget *parent = nullptr);

    void refresh();

signals:
    void continuePlayRequested(const QString &folderPath);
    void playFileRequested(const QString &folderPath, const QString &fileName);
    void openFileRequested();
    void openFolderRequested();

private:
    void setupUi();
    void updateSettingsButton();
    void updateButtons();
    void loadChildren(QTreeWidgetItem *root);
    void continueCurrentItem();
    void playFolderItem(QTreeWidgetItem *item);
    void playChildItem(QTreeWidgetItem *child);
    void moveCurrentChild(int delta);
    void renumberChildren(QTreeWidgetItem *root);
    void persistOrder(QTreeWidgetItem *root);
    static QString childText(const QString &fileName, int index, bool current);

    QTreeWidget *tree_ = nullptr;
    QPushButton *continueBtn_ = nullptr;
    QPushButton *deleteBtn_ = nullptr;
    QPushButton *upBtn_ = nullptr;
    QPushButton *downBtn_ = nullptr;
    QPushButton *openFileBtn_ = nullptr;
    QPushButton *openFolderBtn_ = nullptr;
    QPushButton *settingsBtn_ = nullptr;
    QSet<QString> expanded_; // refresh 重建后恢复展开的文件夹
};
