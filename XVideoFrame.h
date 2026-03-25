#pragma once
/**
 * XVideoFrame — GPU-ready frame wrapper (zero-copy path)
 *
 * 支持两条渲染路径：
 * 1. CUDA 零拷贝路径：is_cuda_=true，携带 cuvid 解码后的 device pointer
 *    → XVideoWidget paintGL 中通过 XCudaGL::UploadFromCuda 上传到 OpenGL 纹理
 * 2. CPU 回退路径：is_cuda_=false，携带软件 YUV420P AVFrame
 *    → XVideoWidget paintGL 中直接 glTexImage2D 上传
 *
 * RAII: 所有资源在析构时自动释放。
 */

#include "MPMCQueue.h"
#include <mutex>

extern "C" {
#include <libavutil/frame.h>
}

class XVideoFrame
{
public:
    /** 软件路径构造函数（CPU 回退） */
    explicit XVideoFrame(AVFrame *frame, long long pts);

    /** CUDA 零拷贝路径构造函数
     *  cuda_y / cuda_uv: FFmpeg cuvid 解码后的 CUDA device pointer（data[0]/data[1]）
     *  pitch_y / pitch_uv: FFmpeg frame->linesize[0]/linesize[1]
     *  is_key_frame: 是否为关键帧（用于丢帧保护）
     *  sw_frame: 如果需要也可以附带一份软件帧（可为空） */
    XVideoFrame(void *cuda_y, void *cuda_uv,
                int pitch_y, int pitch_uv,
                int width, int height,
                long long pts,
                bool is_key_frame = false,
                AVFrame *sw_frame = nullptr);

    ~XVideoFrame();

    bool is_cuda() const { return is_cuda_; }
    bool is_keyframe() const { return is_key_frame_; }

    // === CUDA 路径字段 ===
    void *cuda_y_  = nullptr;  // Y plane CUDA device pointer
    void *cuda_uv_ = nullptr;  // UV plane CUDA device pointer (NV12 interleaved)
    int   pitch_y_ = 0;
    int   pitch_uv_ = 0;

    // === 软件路径字段 ===
    AVFrame *frame_ = nullptr; // 软件 YUV420P frame（CPU 路径用，或 CUDA 路径的备份）

    long long pts_ = 0;       // 毫秒
    int width_  = 0;
    int height_ = 0;

private:
    bool is_cuda_ = false;
    bool is_key_frame_ = false;

    XVideoFrame(const XVideoFrame &) = delete;
    XVideoFrame &operator=(const XVideoFrame &) = delete;
};

/// 锁-free MPMC 队列，保持最新帧（跳帧），最大 maxSize 帧
class XVideoFrameQueue
{
public:
    explicit XVideoFrameQueue(int maxSize = 4) : maxSize_(maxSize) {}
    ~XVideoFrameQueue() { Clear(); }

    void Push(XVideoFrame *frame) { queue_.push(frame); }

    XVideoFrame *Pop() {
        XVideoFrame *latest = nullptr;
        XVideoFrame *cur = nullptr;
        while (queue_.Pop(cur)) {
            if (latest) delete latest;
            latest = cur;
        }
        return latest;
    }

    bool IsEmpty() const { return queue_.size() == 0; }
    int  Size()   const { return static_cast<int>(queue_.size()); }

    void Clear() {
        XVideoFrame *f = nullptr;
        while (queue_.Pop(f)) {
            if (f) delete f;
        }
    }

private:
    MPMCQueue<XVideoFrame*> queue_;
    const int maxSize_;
};
