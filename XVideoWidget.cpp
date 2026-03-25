#include "fix_windows.h"
#include "XVideoWidget.h"

#include <QOpenGLShaderProgram>
#include <QOpenGLContext>
#include <QMetaObject>
#include <algorithm>
#include <cstdio>
#include <qdebug.h>

extern "C" {
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
}

// 自动加双引号
#define GET_STR(x) #x
#define A_VER 3
#define T_VER 4

// 顶点 shader
const char* vString = GET_STR(
    attribute vec4 vertexIn;
    attribute vec2 textureIn;
    varying vec2 textureOut;

    void main() {
        gl_Position = vertexIn;
        textureOut = textureIn;
    }
);

// 片元 shader — BT.601 Full Range YUV→RGB（与 CPU 路径完全相同，shader 无感知数据来源）
const char* tString = GET_STR(
    varying highp vec2 textureOut;
    uniform sampler2D tex_y;
    uniform sampler2D tex_u;
    uniform sampler2D tex_v;

    void main() {
        float y = texture2D(tex_y, textureOut).r;
        float u = texture2D(tex_u, textureOut).r;
        float v = texture2D(tex_v, textureOut).r;

        y = 1.164 * (y - 0.0625);
        u = u - 0.5;
        v = v - 0.5;

        float r = y + 1.596 * v;
        float g = y - 0.391 * u - 0.813 * v;
        float b = y + 2.018 * u;

        gl_FragColor = vec4(r, g, b, 1.0);
    }
);

XVideoWidget::XVideoWidget(QWidget *parent)
    : QOpenGLWidget(parent)
{
    program_ = new QOpenGLShaderProgram(this);
}

XVideoWidget::~XVideoWidget()
{
    makeCurrent();
    cuda_gl_.UnregisterTextures();
    if (tex_y_) glDeleteTextures(1, &tex_y_);
    if (tex_u_) glDeleteTextures(1, &tex_u_);
    if (tex_v_) glDeleteTextures(1, &tex_v_);
    delete render_timer_;
    doneCurrent();
}

void XVideoWidget::Init(int width, int height)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (width_ == width && height_ == height && tex_y_ != 0)
        return;

    width_ = width;
    height_ = height;

    frame_queue_.Clear();
    delete render_frame_;
    render_frame_ = nullptr;

    // 尺寸变化：重建 OpenGL 纹理
    if (width_ > 0 && height_ > 0) {
        makeCurrent();
        if (isValid()) {
            initializeOpenGLFunctions();
            if (tex_y_) {
                glDeleteTextures(1, &tex_y_);
                glDeleteTextures(1, &tex_u_);
                glDeleteTextures(1, &tex_v_);
            }
            glGenTextures(1, &tex_y_);
            glGenTextures(1, &tex_u_);
            glGenTextures(1, &tex_v_);

            // 初始化纹理存储（一次分配，每帧更新）
            initTextures();

            // 若 CUDA 可用，重新注册纹理
            if (cuda_gl_.IsAvailable()) {
                cuda_gl_.UnregisterTextures();
                cuda_gl_.RegisterTextures(tex_y_, tex_u_, tex_v_, width_, height_);
                cuda_tex_registered_ = true;
            }
        }
        doneCurrent();
    } else if (tex_y_) {
        makeCurrent();
        if (isValid()) {
            glDeleteTextures(1, &tex_y_);
            glDeleteTextures(1, &tex_u_);
            glDeleteTextures(1, &tex_v_);
        }
        tex_y_ = tex_u_ = tex_v_ = 0;
        doneCurrent();
    }
}

void XVideoWidget::Repaint(AVFrame *frame)
{
    if (!frame) return;

    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (width_ <= 0 || height_ <= 0) {
            av_frame_free(&frame);
            return;
        }
    }

    XVideoFrame *vf = new XVideoFrame(frame, 0);
    frame_queue_.Push(vf);
    QMetaObject::invokeMethod(this, "onFrameReady", Qt::QueuedConnection);
}

// ============================================================
// 零拷贝路径：XVideoThread 解码线程直接推送 CUDA XVideoFrame
// ============================================================
void XVideoWidget::RepaintCuda(XVideoFrame *frame)
{
    if (!frame) return;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (width_ <= 0 || height_ <= 0) {
            delete frame;
            return;
        }
    }

    frame_queue_.Push(frame);
    QMetaObject::invokeMethod(this, "onFrameReady", Qt::QueuedConnection);
}

void XVideoWidget::onFrameReady()
{
    update();
}

void XVideoWidget::initTextures()
{
    if (!tex_y_ || width_ <= 0 || height_ <= 0) return;

    const int cw = width_ / 2;
    const int ch = height_ / 2;

    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

    // Y plane
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex_y_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, width_, height_, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);

    // U plane
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, tex_u_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, cw, ch, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);

    // V plane
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, tex_v_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, cw, ch, 0, GL_RED, GL_UNSIGNED_BYTE, nullptr);
}

void XVideoWidget::initializeGL()
{
    initializeOpenGLFunctions();

    // --- CUDA / OpenGL 零拷贝初始化（必须在 GL context 激活时执行）---
    if (cuda_gl_.Init()) {
        qDebug("CUDA-OpenGL interop: initialized successfully");
        // 如果纹理已存在则注册；否则等 Init() 回调时再注册
        if (tex_y_ != 0 && width_ > 0 && height_ > 0) {
            if (cuda_gl_.RegisterTextures(tex_y_, tex_u_, tex_v_, width_, height_)) {
                cuda_tex_registered_ = true;
                qDebug("CUDA-OpenGL: textures registered at initializeGL");
            }
        }
    } else {
        qDebug("CUDA-OpenGL interop: unavailable — will use CPU upload path");
    }

    // 垂直同步（由 Qt 内部 swapInterval 控制）
    glClearColor(0.1f, 0.1f, 0.1f, 1.0f);

    // 顶点 / 纹理坐标
    static const GLfloat verts[] = {
        -1.0f, -1.0f,
         1.0f, -1.0f,
        -1.0f,  1.0f,
         1.0f,  1.0f,
    };
    static const GLfloat texCoords[] = {
        0.0f, 1.0f,
        1.0f, 1.0f,
        0.0f, 0.0f,
        1.0f, 0.0f,
    };

    glVertexAttribPointer(A_VER, 2, GL_FLOAT, 0, 0, verts);
    glEnableVertexAttribArray(A_VER);

    glVertexAttribPointer(T_VER, 2, GL_FLOAT, 0, 0, texCoords);
    glEnableVertexAttribArray(T_VER);

    // Shader
    program_->addShaderFromSourceCode(QOpenGLShader::Vertex, vString);
    program_->addShaderFromSourceCode(QOpenGLShader::Fragment, tString);

    program_->bindAttributeLocation("vertexIn",   A_VER);
    program_->bindAttributeLocation("textureIn",  T_VER);

    if (!program_->link()) {
        qCritical() << "Shader program link failed:" << program_->log();
    }
    program_->bind();

    uni_tex_y_ = program_->uniformLocation("tex_y");
    uni_tex_u_ = program_->uniformLocation("tex_u");
    uni_tex_v_ = program_->uniformLocation("tex_v");

    render_timer_ = new QElapsedTimer();
    render_timer_->start();
    render_frame_count_ = 0;

    // 生成 3 个 YUV 纹理并初始化存储
    if (tex_y_ == 0) {
        glGenTextures(1, &tex_y_);
        glGenTextures(1, &tex_u_);
        glGenTextures(1, &tex_v_);
    }
    // 初始化纹理存储（分配 GPU 内存）
    initTextures();
}

// ============================================================
// paintGL — 核心渲染函数
//   优先 CUDA 零拷贝路径：XCudaGL::UploadFromCuda（GPU→GPU）
//   回退 CPU 路径：glTexImage2D（CPU→GPU 单次上传，带 linesize 处理）
// ============================================================
void XVideoWidget::paintGL()
{
    // 首次 expose 时补建纹理
    if (width_ > 0 && height_ > 0 && tex_y_ == 0 && isValid()) {
        initializeOpenGLFunctions();
        glGenTextures(1, &tex_y_);
        glGenTextures(1, &tex_u_);
        glGenTextures(1, &tex_v_);
        if (cuda_gl_.IsAvailable() && !cuda_tex_registered_) {
            cuda_gl_.RegisterTextures(tex_y_, tex_u_, tex_v_, width_, height_);
            cuda_tex_registered_ = true;
        }
    }

    // Render FPS 统计（每 30 帧打印一次，避免频繁输出影响性能）
    if (render_timer_) {
        render_frame_count_++;
        if (render_frame_count_ >= 30) {
            qint64 elapsed = render_timer_->elapsed();
            if (elapsed > 0) {
                double fps = render_frame_count_ * 1000.0 / elapsed;
                qDebug() << "[Render FPS]" << fps << "frames:" << render_frame_count_;
            }
            render_frame_count_ = 0;
            render_timer_->restart();
        }
    }

    // 取最新帧（跳帧策略，只显示最新）
    XVideoFrame *frame = nullptr;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        frame = frame_queue_.Pop();
        if (frame) {
            delete render_frame_;
            render_frame_ = frame;
        }
    }

    XVideoFrame *vf = render_frame_;
    if (!vf || tex_y_ == 0) {
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }

    // ========================================================
    // 零拷贝 CUDA 路径：GPU VRAM copy，无需 CPU 拷贝
    // ========================================================
    if (vf->is_cuda() && cuda_tex_registered_) {
        bool ok = cuda_gl_.UploadFromCuda(
            vf->cuda_y_, vf->cuda_uv_,
            vf->pitch_y_, vf->pitch_uv_,
            vf->width_, vf->height_
        );
        if (!ok) {
            // 静默回退到 CPU 路径
            glClear(GL_COLOR_BUFFER_BIT);
            return;
        }

    // ========================================================
    // CPU 回退路径：glTexSubImage2D 更新 YUV420P 软件帧（避免每帧分配 GPU 内存）
    // ========================================================
    } else if (vf->frame_) {
        AVFrame *avframe = vf->frame_;
        if (avframe->format != AV_PIX_FMT_YUV420P &&
            avframe->format != AV_PIX_FMT_YUVJ420P) {
            glClear(GL_COLOR_BUFFER_BIT);
            return;
        }

        program_->bind();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        // Y plane
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex_y_);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, avframe->linesize[0]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                        avframe->width, avframe->height,
                        GL_RED, GL_UNSIGNED_BYTE, avframe->data[0]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glUniform1i(uni_tex_y_, 0);

        const int cw = avframe->width / 2;
        const int ch = avframe->height / 2;

        // U plane
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, tex_u_);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, avframe->linesize[1]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                        cw, ch,
                        GL_RED, GL_UNSIGNED_BYTE, avframe->data[1]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glUniform1i(uni_tex_u_, 1);

        // V plane
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, tex_v_);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, avframe->linesize[2]);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                        cw, ch,
                        GL_RED, GL_UNSIGNED_BYTE, avframe->data[2]);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glUniform1i(uni_tex_v_, 2);
    } else {
        glClear(GL_COLOR_BUFFER_BIT);
        return;
    }

    // 绘制（全路径共用 shader）
    program_->bind();
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void XVideoWidget::resizeGL(int w, int h)
{
    glViewport(0, 0, w, h);
}
