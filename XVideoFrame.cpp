#include "fix_windows.h"
#include "XVideoFrame.h"
#include <qdebug.h>

extern "C" {
#include <libavutil/frame.h>
}

XVideoFrame::XVideoFrame(AVFrame *frame, long long pts)
    : is_cuda_(false)
    , frame_(frame)
    , pts_(pts)
    , is_key_frame_(frame ? (frame->flags & AV_FRAME_FLAG_KEY) != 0 : false)
{
    if (frame_) {
        width_  = frame->width;
        height_ = frame->height;
    }
}

XVideoFrame::XVideoFrame(void *cuda_y, void *cuda_uv,
                         int pitch_y, int pitch_uv,
                         int width, int height,
                         long long pts,
                         bool is_key_frame,
                         AVFrame *sw_frame)
    : is_cuda_(true)
    , cuda_y_(cuda_y)
    , cuda_uv_(cuda_uv)
    , pitch_y_(pitch_y)
    , pitch_uv_(pitch_uv)
    , frame_(sw_frame) // 附带软件帧（可为空，CUDA 路径通常不需要）
    , pts_(pts)
    , width_(width)
    , height_(height)
    , is_key_frame_(is_key_frame)
{
}

XVideoFrame::~XVideoFrame()
{
    if (frame_) {
        av_frame_free(&frame_);
        frame_ = nullptr;
    }
    // CUDA device pointers 由 FFmpeg/cuvid 管理，XDecode 在下一帧会覆盖/释放它们
    // XVideoFrame 只保存指针引用，不负责释放 CUDA 显存
}
