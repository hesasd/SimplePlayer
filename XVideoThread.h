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

private:
    XDecodeCuda *decode_cuda_ = nullptr;
};
