#include "fix_windows.h"
#include "XDecodeThread.h"
#include "XDecode.h"

extern "C"{
    #include <libavcodec/packet.h>
}

XDecodeThread::XDecodeThread()
{
}

XDecodeThread::~XDecodeThread()
{
    isExit_ = true;
    Clear();
    if (decode_) {
        delete decode_;
        decode_ = nullptr;
    }
    wait();
}

void XDecodeThread::Push(AVPacket *pkt)
{
    if (!pkt) return;
    while (!isExit_ && packets_.size() >= static_cast<size_t>(maxList_)) {
        // spin wait, woken by Pop
    }
    if (isExit_) {
        av_packet_free(&pkt);
        return;
    }
    packets_.push(pkt);
}

AVPacket* XDecodeThread::Pop()
{
    while (!isExit_) {
        AVPacket* pkt = nullptr;
        if (packets_.Pop(pkt)) {
            return pkt;
        }
    }
    return nullptr;
}

// 清理队列
void XDecodeThread::Clear()
{
    if(decode_)
        decode_->Clear();

    AVPacket* pkt = nullptr;
    while (packets_.Pop(pkt)) {
        if (pkt) av_packet_free(&pkt);
    }
}

void XDecodeThread::SetPause(bool isPause)
{
    isPause_ = isPause;
}
