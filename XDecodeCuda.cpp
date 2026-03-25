#include "fix_windows.h"
#include "XDecodeCuda.h"
#include "XVideoFrame.h"
#include <qdebug.h>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

#ifdef USE_CUDA
#include <cuda.h>
#include <cuda_runtime_api.h>
#endif

XVideoFrame* XDecodeCuda::RecvCuda()
{
#ifdef USE_CUDA
    if (!is_hw_) {
        // 非 CUDA 路径，回退到普通 Recv
        AVFrame *frame = Recv();
        if (!frame) return nullptr;
        return new XVideoFrame(frame, pts_);
    }

    std::lock_guard<std::mutex> lk(mtx_);
    if (!codecCtx_) return nullptr;

    AVFrame *frame = av_frame_alloc();
    int re = avcodec_receive_frame(codecCtx_, frame);
    if (re != 0) {
        av_frame_free(&frame);
        return nullptr;
    }

    // 仅当确实是 CUDA 硬件帧时才走零拷贝路径
    if (frame->format != AV_PIX_FMT_CUDA) {
        // 非 CUDA 格式（回退），走普通软件路径
        long long pts = 0;
        if (frame->pts != AV_NOPTS_VALUE) {
            pts = av_rescale_q(frame->pts, GetTimeBase(), {1, AV_TIME_BASE});
        }
        bool is_key = (frame->flags & AV_FRAME_FLAG_KEY) != 0;
        XVideoFrame *vf = new XVideoFrame(frame, pts);
        (void)is_key; // 已在构造函数中自动设置
        return vf;
    }

    // --- 零拷贝路径：提取 CUDA device pointer ---
    // FFmpeg cuvid 解码后的帧：
    //   data[0] = Y plane CUDA device pointer
    //   data[1] = UV plane CUDA device pointer (NV12 交错格式)
    //   linesize[0] = Y plane pitch（字节对齐的行跨度）
    //   linesize[1] = UV plane pitch
    void *cuda_y  = frame->data[0];
    void *cuda_uv = frame->data[1];
    int   pitch_y  = frame->linesize[0];
    int   pitch_uv = frame->linesize[1];
    int   w = frame->width;
    int   h = frame->height;

    if (!cuda_y || !cuda_uv) {
        qWarning("XDecodeCuda::RecvCuda: CUDA device pointers are null, falling back to CPU");
        av_frame_free(&frame);
        return nullptr;
    }

    // 更新 pts_
    if (frame->pts != AV_NOPTS_VALUE) {
        pts_ = av_rescale_q(frame->pts, GetTimeBase(), {1, AV_TIME_BASE});
    }

    // 记录关键帧标记
    bool is_key = (frame->flags & AV_FRAME_FLAG_KEY) != 0;

    // 创建 CUDA XVideoFrame（不持有 AVFrame，cuvid 内部管理显存）
    XVideoFrame *vf = new XVideoFrame(
        cuda_y, cuda_uv,
        pitch_y, pitch_uv,
        w, h,
        pts_,
        is_key,
        nullptr // CUDA 路径不需要软件帧
    );

    // 注意：此时 frame 仍持有 cuvid device pointer 的引用。
    // av_frame_unref 会释放 FFmpeg 对该帧的引用，但不会释放 CUDA 显存。
    // cuvid 内部 buffer pool 会在需要时复用显存。
    // 因此：
    //   1. XVideoFrame 持有 cuda_y/cuda_uv 指针引用
    //   2. 我们需要释放 frame 的 FFmpeg 引用，但保留其 data 数组（只读无害）
    //   3. 下一次 avcodec_receive_frame 时，cuvid 可能复用同一块显存
    //      （因为 FFmpeg 的 hw_frames_ctx 维护着 buffer pool）
    //
    // 正确做法：立即释放 frame 的 AVFrame 对象包装，但保留 cuvid 显存引用。
    // cuvid 显存在 buffer pool 中，在下一帧解码完成前一直有效。
    av_frame_free(&frame); // 仅释放 AVFrame 包装，不释放 CUDA 显存（cuvid pool 管理）

    return vf;
#else
    // 无 CUDA 支持，回退到软件路径
    AVFrame *frame = Recv();
    if (!frame) return nullptr;
    return new XVideoFrame(frame, pts_);
#endif
}

void XDecodeCuda::FreeLastCudaFrame()
{
    // cuvid 显存由 FFmpeg hw_frames_ctx buffer pool 管理，
    // 释放时机由 FFmpeg 内部决定，这里无需额外操作。
    // 如果未来需要主动管理，可以在 XDecodeCuda 中缓存 cuda_frames_ctx_。
}
