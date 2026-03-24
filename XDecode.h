#pragma once
#include <mutex>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/codec_par.h>
#include <libavutil/avutil.h>
#include <libavutil/rational.h>
}

struct AVPacket;
struct AVFrame;

// 解码器
class XDecode {
public:
    XDecode();
    virtual ~XDecode();

    virtual bool Open(AVCodecParameters *para, bool destroyPara = true, AVRational timeBase = {1, 1000});
    virtual bool Send(AVPacket *pkt);
    virtual AVFrame *Recv();

    virtual void Close();
    virtual void Clear();

    const AVCodec* codec_ = nullptr;
    AVCodecContext *codecCtx_ = nullptr;

    long long pts_ = 0;

    bool is_hw_ = false;
    AVBufferRef *hw_device_ctx_ = nullptr;
    AVPixelFormat hw_pix_fmt_ = AV_PIX_FMT_NONE;

    std::mutex mtx_;

private:
    AVRational timeBase_ = {1, 1000};

protected:
    AVRational GetTimeBase() const { return timeBase_; }
};
