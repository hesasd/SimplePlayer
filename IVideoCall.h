#pragma once

class AVFrame;
class XVideoFrame;

// 图像显示接口
class IVideoCall
{
public:
    virtual ~IVideoCall() = default;
    virtual void Init(int width, int height) = 0;
    /** CPU 软件路径 */
    virtual void Repaint(AVFrame *frame) = 0;
    /** CUDA 零拷贝路径（优先使用） */
    virtual void RepaintCuda(XVideoFrame *frame) = 0;
};
