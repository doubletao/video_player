#pragma once

#include <QHash>
#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;
class QPushButton;

namespace playlist {
struct MediaNode;
struct HistoryEntry;
} // namespace playlist

class HistoryWindow : public QWidget {
    Q_OBJECT
public:
    explicit HistoryWindow(QWidget *parent = nullptr);

    void refresh();

signals:
    void continuePlayRequested(const QString &folderPath);
    void playFileRequested(const QString &folderPath, const QString &relPath);
    void openFileRequested();
    void openFolderRequested();

private:
    void setupUi();
    void updateSettingsButton();
    void updateButtons();
    void continueCurrentItem();
    void playFolderItem(QTreeWidgetItem *item);
    void playFileItem(QTreeWidgetItem *fileItem);
    void moveCurrentItem(int delta);
    void renumberSiblings(QTreeWidgetItem *parent);
    void persistOrder(QTreeWidgetItem *item);
    void buildChildren(QTreeWidgetItem *parentItem, const playlist::MediaNode &node,
                       const playlist::HistoryEntry &entry,
                       const QString &parentRel, bool &currentMarked);
    static QString nodeText(const QString &name, int index, bool current);
    static QString relPathOf(const QTreeWidgetItem *item);
    static QTreeWidgetItem *topLevelOf(const QTreeWidgetItem *item);
    static QTreeWidgetItem *findChildByRel(QTreeWidgetItem *root,
                                           const QString &relPath);

    QTreeWidget *tree_ = nullptr;
    QPushButton *continueBtn_ = nullptr;
    QPushButton *deleteBtn_ = nullptr;
    QPushButton *upBtn_ = nullptr;
    QPushButton *downBtn_ = nullptr;
    QPushButton *openFileBtn_ = nullptr;
    QPushButton *openFolderBtn_ = nullptr;
    QPushButton *settingsBtn_ = nullptr;
    // 目录绝对路径 → 是否展开（记录用户显式操作，refresh 后恢复）
    QHash<QString, bool> expandedState_;
};
