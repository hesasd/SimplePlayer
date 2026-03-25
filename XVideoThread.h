#pragma once

#include "IVideoCall.h"
#include "XDecodeThread.h"
#include "XDecodeCuda.h"
#include "XVideoFrame.h"
#include <cstdint>
#include <atomic>
#include <QElapsedTimer>

extern "C" {
#include <libavcodec/packet.h>
#include <libavutil/rational.h>
}

class AVCodecParameters;
class AVPacket;

// 视频解码播放线程
// 支持 CUDA 零拷贝路径：cuvid → CUDA VRAM → OpenGL VRAM → 显示
class XVideoThread : public XDecodeThread
{
public:
    XVideoThread();
    ~XVideoThread() override; // 防止 base 析构二次 delete

    void run() override;
    bool Open(AVCodecParameters *para, IVideoCall *call, AVRational timeBase = {1, 1000});

    std::atomic<long long> synpts_ = 0;
    IVideoCall *call_ = nullptr;
    QElapsedTimer frame_timer_;

    // 动态丢帧阈值
    std::atomic<int> drop_threshold_ms_{200};  // 基础阈值 200ms
    QElapsedTimer render_fps_timer_;
    std::atomic<int> rendered_frames_{0};
    std::atomic<double> current_fps_{0.0};

private:
    XDecodeCuda *decode_cuda_ = nullptr;

    // 计算动态丢帧阈值
    int calcDropThreshold();
};
