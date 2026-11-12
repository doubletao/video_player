#pragma once

#include <QSlider>

// 进度条：拖动中仅预览，松手才发 seekRequested
class ProgressSlider : public QSlider {
    Q_OBJECT
public:
    explicit ProgressSlider(QWidget *parent = nullptr);

    // 播放中程序化更新位置（用户拖动时不覆盖）
    void setPosition(int ms);
    void setDuration(int ms);
    int durationMs() const { return durationMs_; }

signals:
    void seekRequested(int ms);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;

private:
    int durationMs_ = 0;
    bool dragging_ = false;
};
