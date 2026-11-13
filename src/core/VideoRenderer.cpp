#include "core/VideoRenderer.h"

#include "config/AppConfig.h"

#include <QFontMetrics>
#include <QMutexLocker>
#include <QOpenGLShader>
#include <QPainter>
#include <cstring>

namespace {

const char *kVertexShader = R"(
#version 120
attribute vec2 aPos;
attribute vec2 aTex;
varying vec2 vTex;
void main() {
    vTex = aTex;
    gl_Position = vec4(aPos, 0.0, 1.0);
}
)";

const char *kFragmentShader = R"(
#version 120
varying vec2 vTex;
uniform sampler2D uTexY;
uniform sampler2D uTexU;
uniform sampler2D uTexV;
void main() {
    float y = texture2D(uTexY, vTex).r;
    float u = texture2D(uTexU, vTex).r - 0.5;
    float v = texture2D(uTexV, vTex).r - 0.5;
    // BT.709
    float r = y + 1.5748 * v;
    float g = y - 0.1873 * u - 0.4681 * v;
    float b = y + 1.8556 * u;
    gl_FragColor = vec4(clamp(r, 0.0, 1.0), clamp(g, 0.0, 1.0), clamp(b, 0.0, 1.0), 1.0);
}
)";

} // namespace

VideoRenderer::VideoRenderer(QWidget *parent)
    : QOpenGLWidget(parent)
{
    setUpdateBehavior(QOpenGLWidget::NoPartialUpdate);
}

VideoRenderer::~VideoRenderer()
{
    // 上下文可能已随父窗口销毁，避免 makeCurrent 访问空 context 导致崩溃
    if (context()) {
        makeCurrent();
        if (glReady_) {
            glDeleteTextures(1, &texY_);
            glDeleteTextures(1, &texU_);
            glDeleteTextures(1, &texV_);
            if (vbo_)
                glDeleteBuffers(1, &vbo_);
        }
        doneCurrent();
    }
}

void VideoRenderer::present(const media::SharedFrame &frame)
{
    if (!frame)
        return;

    PendingFrame out;
    out.width = frame->width;
    out.height = frame->height;
    out.yStride = frame->linesize[0];
    out.uStride = frame->linesize[1];
    out.vStride = frame->linesize[2];

    // 仅支持 yuv420p 系；其他格式由上层转换
    out.y.resize(out.yStride * out.height);
    out.u.resize(out.uStride * (out.height / 2));
    out.v.resize(out.vStride * (out.height / 2));
    std::memcpy(out.y.data(), frame->data[0], static_cast<size_t>(out.y.size()));
    std::memcpy(out.u.data(), frame->data[1], static_cast<size_t>(out.u.size()));
    std::memcpy(out.v.data(), frame->data[2], static_cast<size_t>(out.v.size()));

    {
        QMutexLocker lock(&mutex_);
        pending_ = std::move(out);
        hasPending_ = true;
        frameDirty_ = true;
    }
    // 跨线程安全：在 GUI 线程触发重绘
    QMetaObject::invokeMethod(this, "update", Qt::QueuedConnection);
}

void VideoRenderer::setSubtitleText(const QString &text)
{
    {
        QMutexLocker lock(&mutex_);
        if (subtitleText_ == text)
            return;
        subtitleText_ = text;
    }
    QMetaObject::invokeMethod(this, "update", Qt::QueuedConnection);
}

void VideoRenderer::initializeGL()
{
    initializeOpenGLFunctions();
    glClearColor(0.f, 0.f, 0.f, 1.f);

    glGenTextures(1, &texY_);
    glGenTextures(1, &texU_);
    glGenTextures(1, &texV_);
    for (GLuint t : {texY_, texU_, texV_}) {
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    static const GLfloat verts[] = {
        // pos      // tex
        -1.f, -1.f, 0.f, 1.f,
         1.f, -1.f, 1.f, 1.f,
        -1.f,  1.f, 0.f, 0.f,
         1.f,  1.f, 1.f, 0.f,
    };
    glGenBuffers(1, &vbo_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);

    if (!ensureProgram()) {
        glReady_ = false;
        return;
    }
    glReady_ = true;
}

bool VideoRenderer::ensureProgram()
{
    if (program_.isLinked())
        return true;
    if (!program_.addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader))
        return false;
    if (!program_.addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader))
        return false;
    program_.bindAttributeLocation("aPos", 0);
    program_.bindAttributeLocation("aTex", 1);
    return program_.link();
}

void VideoRenderer::resizeGL(int, int)
{
}

void VideoRenderer::uploadPending()
{
    PendingFrame local;
    {
        QMutexLocker lock(&mutex_);
        if (!hasPending_)
            return;
        local = std::move(pending_);
        hasPending_ = false;
        frameDirty_ = false;
    }

    const int w = local.width;
    const int h = local.height;
    if (w <= 0 || h <= 0)
        return;

    if (!texAllocated_ || texW_ != w || texH_ != h) {
        texW_ = w;
        texH_ = h;
        texAllocated_ = true;
        const int cw = (w + 1) / 2;
        const int ch = (h + 1) / 2;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texY_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, w, h, 0, GL_LUMINANCE,
                     GL_UNSIGNED_BYTE, nullptr);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, texU_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, cw, ch, 0, GL_LUMINANCE,
                     GL_UNSIGNED_BYTE, nullptr);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, texV_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, cw, ch, 0, GL_LUMINANCE,
                     GL_UNSIGNED_BYTE, nullptr);
    }

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    // Y 平面可能带 stride padding，用 UNPACK_ROW_LENGTH 匹配
    glPixelStorei(GL_UNPACK_ROW_LENGTH, local.yStride);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texY_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_LUMINANCE, GL_UNSIGNED_BYTE,
                    local.y.constData());
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

    const int cw = (w + 1) / 2;
    const int ch = (h + 1) / 2;
    // linesize 可能带 padding，逐行拷到紧凑缓冲
    QByteArray uCompact(cw * ch, Qt::Uninitialized);
    for (int row = 0; row < ch; ++row)
        std::memcpy(uCompact.data() + row * cw, local.u.constData() + row * local.uStride, cw);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, texU_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, GL_LUMINANCE, GL_UNSIGNED_BYTE,
                    uCompact.constData());

    QByteArray vCompact(cw * ch, Qt::Uninitialized);
    for (int row = 0; row < ch; ++row)
        std::memcpy(vCompact.data() + row * cw, local.v.constData() + row * local.vStride, cw);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, texV_);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, cw, ch, GL_LUMINANCE, GL_UNSIGNED_BYTE,
                    vCompact.constData());
}

void VideoRenderer::drawQuad()
{
    program_.bind();
    program_.setUniformValue("uTexY", 0);
    program_.setUniformValue("uTexU", 1);
    program_.setUniformValue("uTexV", 2);

    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat),
                          reinterpret_cast<void *>(2 * sizeof(GLfloat)));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(0);
    glDisableVertexAttribArray(1);
    program_.release();
}

void VideoRenderer::paintGL()
{
    glClear(GL_COLOR_BUFFER_BIT);
    if (!glReady_)
        return;
    // 先上传再判断：texAllocated_ 由 uploadPending 置位，不能作为前置条件
    uploadPending();
    if (!texAllocated_)
        return;
    drawQuad();

    QString sub;
    {
        QMutexLocker lock(&mutex_);
        sub = subtitleText_;
    }
    if (!sub.isEmpty())
        drawSubtitleOverlay();
}

void VideoRenderer::drawSubtitleOverlay()
{
    const auto &style = config::AppConfig::instance().subtitle;
    QString text;
    {
        QMutexLocker lock(&mutex_);
        text = subtitleText_;
    }
    if (text.isEmpty())
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    QFont font(style.fontFamily, style.fontSize);
    font.setBold(true);
    p.setFont(font);
    const QFontMetrics fm(font);

    const int margin = qMax(16, height() / 20);
    const int maxW = width() - margin * 2;
    // 手动换行（QPainter 不自动 wrap）
    QStringList lines;
    for (const QString &raw : text.split(QLatin1Char('\n'))) {
        QString line;
        for (int i = 0; i < raw.size(); ++i) {
            const QString trial = line + raw.at(i);
            if (fm.horizontalAdvance(trial) > maxW && !line.isEmpty()) {
                lines.append(line);
                line = raw.at(i);
            } else {
                line = trial;
            }
        }
        if (!line.isEmpty())
            lines.append(line);
    }
    if (lines.isEmpty())
        return;

    const int lineH = fm.height() + 2;
    const int blockH = lineH * lines.size();
    const bool top = style.position == QLatin1String("top");
    int y = top ? margin : height() - margin - blockH;

    if (style.background) {
        int maxW2 = 0;
        for (const QString &l : lines)
            maxW2 = qMax(maxW2, fm.horizontalAdvance(l));
        const QRect bg(qMax(0, (width() - maxW2) / 2 - 8), y - 4, qMin(width(), maxW2 + 16),
                       blockH + 8);
        p.fillRect(bg, QColor(0, 0, 0, 160));
    }

    QColor fill(style.color);
    if (!fill.isValid())
        fill = Qt::white;
    QColor outline = style.outline > 0 ? QColor(0, 0, 0, 220) : QColor(0, 0, 0, 0);
    const int ow = qMax(0, style.outline);

    for (const QString &line : lines) {
        const int w = fm.horizontalAdvance(line);
        const int x = (width() - w) / 2;
        if (ow > 0) {
            p.setPen(outline);
            for (int dx = -ow; dx <= ow; ++dx) {
                for (int dy = -ow; dy <= ow; ++dy) {
                    if (dx == 0 && dy == 0)
                        continue;
                    p.drawText(x + dx, y + fm.ascent() + dy, line);
                }
            }
        }
        p.setPen(fill);
        p.drawText(x, y + fm.ascent(), line);
        y += lineH;
    }
}
