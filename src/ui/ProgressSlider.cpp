#include "ui/ProgressSlider.h"

#include <QMouseEvent>

ProgressSlider::ProgressSlider(QWidget *parent)
    : QSlider(Qt::Horizontal, parent)
{
    setRange(0, 0);
    setTracking(true);
}

void ProgressSlider::setPosition(int ms)
{
    if (dragging_)
        return;
    setValue(ms);
}

void ProgressSlider::setDuration(int ms)
{
    durationMs_ = ms;
    setRange(0, ms);
}

void ProgressSlider::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && durationMs_ > 0) {
        dragging_ = true;
        const double ratio = static_cast<double>(event->pos().x()) / width();
        const int ms = static_cast<int>(ratio * durationMs_);
        setValue(qBound(0, ms, durationMs_));
        event->accept();
        return;
    }
    QSlider::mousePressEvent(event);
}

void ProgressSlider::mouseMoveEvent(QMouseEvent *event)
{
    if (dragging_ && durationMs_ > 0) {
        const double ratio = static_cast<double>(event->pos().x()) / width();
        const int ms = static_cast<int>(ratio * durationMs_);
        setValue(qBound(0, ms, durationMs_));
        event->accept();
        return;
    }
    QSlider::mouseMoveEvent(event);
}

void ProgressSlider::mouseReleaseEvent(QMouseEvent *event)
{
    if (dragging_ && event->button() == Qt::LeftButton) {
        dragging_ = false;
        emit seekRequested(value());
        event->accept();
        return;
    }
    QSlider::mouseReleaseEvent(event);
}
