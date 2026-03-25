#pragma once

#include "fix_windows.h"

#include "IVideoCall.h"
#include "XVideoFrame.h"
#include "XCudaGL.h"
#include <QtOpenGL/QOpenGLShaderProgram>
#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QtGui/QOpenGLFunctions>
#include <QElapsedTimer>
#include <mutex>

class AVFrame;

class XVideoWidget : public QOpenGLWidget, protected QOpenGLFunctions, public IVideoCall
{
    Q_OBJECT

public:
    XVideoWidget(QWidget *parent = nullptr);
    ~XVideoWidget() override;

    // IVideoCall
    void Init(int width, int height) override;
    void Repaint(AVFrame *frame) override;
    void RepaintCuda(XVideoFrame *frame) override; // 零拷贝 CUDA 路径

    int Height() const { return height_; }
    int Width() const { return width_; }

private slots:
    void onFrameReady();

protected:
    void initializeGL() override;
    void paintGL() override;
    void resizeGL(int w, int h) override;

private:
    // OpenGL 资源
    QOpenGLShaderProgram *program_ = nullptr;
    int uni_tex_y_ = -1;
    int uni_tex_u_ = -1;
    int uni_tex_v_  = -1;

    GLuint tex_y_ = 0;
    GLuint tex_u_ = 0;
    GLuint tex_v_ = 0;

    int width_  = 600;
    int height_ = 480;

    // GPU 帧队列（解码线程→渲染线程）
    XVideoFrameQueue frame_queue_{4};

    // paintGL 待渲染的帧（软件或 CUDA 路径共享）
    XVideoFrame *render_frame_ = nullptr;

    // CUDA / OpenGL 零拷贝互操作
    XCudaGL cuda_gl_;
    bool cuda_tex_registered_ = false;

    // Render FPS
    QElapsedTimer *render_timer_ = nullptr;
    int render_frame_count_ = 0;

    std::mutex mtx_;

    // 初始化纹理存储（glTexImage2D 一次性分配）
    void initTextures();
};
