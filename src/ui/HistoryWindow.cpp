#include "ui/HistoryWindow.h"

#include <QHBoxLayout>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

HistoryWindow::HistoryWindow(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
}

void HistoryWindow::setupUi()
{
    auto *root = new QVBoxLayout(this);

    list_ = new QListWidget(this);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);
    root->addWidget(list_, 1);

    auto *btnRow = new QHBoxLayout;
    continueBtn_ = new QPushButton(tr("继续播放"), this);
    deleteBtn_ = new QPushButton(tr("删除记录"), this);
    openFileBtn_ = new QPushButton(tr("打开文件"), this);
    openFolderBtn_ = new QPushButton(tr("打开文件夹"), this);
    btnRow->addWidget(continueBtn_);
    btnRow->addWidget(deleteBtn_);
    btnRow->addStretch(1);
    btnRow->addWidget(openFileBtn_);
    btnRow->addWidget(openFolderBtn_);
    root->addLayout(btnRow);

    connect(continueBtn_, &QPushButton::clicked, this, [this] {
        const auto *item = list_->currentItem();
        if (item)
            emit continuePlayRequested(item->data(Qt::UserRole).toString());
    });
    connect(deleteBtn_, &QPushButton::clicked, this, [this] {
        delete list_->currentItem();
    });
    connect(openFileBtn_, &QPushButton::clicked, this,
            &HistoryWindow::openFileRequested);
    connect(openFolderBtn_, &QPushButton::clicked, this,
            &HistoryWindow::openFolderRequested);
}
