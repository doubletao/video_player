#pragma once

#include "core/FFmpegUtils.h"

#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLTexture>
#include <QOpenGLWidget>
#include <QMutex>

class VideoRenderer : public QOpenGLWidget, protected QOpenGLFunctions {
    Q_OBJECT
public:
    explicit VideoRenderer(QWidget *parent = nullptr);
    ~VideoRenderer() override;

    // 任意线程调用；内部拷贝帧数据并在 GUI 线程上传
    void present(const media::SharedFrame &frame);
    // 字幕文本（任意线程）；空则清除
    void setSubtitleText(const QString &text);

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

private:
    struct PendingFrame {
        int width = 0;
        int height = 0;
        QByteArray y;
        QByteArray u;
        QByteArray v;
        int yStride = 0;
        int uStride = 0;
        int vStride = 0;
    };

    bool ensureProgram();
    void uploadPending();
    void drawQuad();
    void drawSubtitleOverlay();

    QMutex mutex_;
    PendingFrame pending_;
    QString subtitleText_;
    bool hasPending_ = false;
    bool frameDirty_ = false;
    bool texAllocated_ = false;
    int texW_ = 0;
    int texH_ = 0;

    QOpenGLShaderProgram program_;
    GLuint texY_ = 0;
    GLuint texU_ = 0;
    GLuint texV_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;
    bool glReady_ = false;
};
