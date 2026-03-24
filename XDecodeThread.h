#pragma once

#include "IVideoCall.h"
#include "XVideoWidget.h"
#include "MPMCQueue.h"
#include <QThread>
#include <atomic>
#include <mutex>
#include <QAudioSink>

class AVCodecParameters;
class XDecode;
class XResample;
class XAudioPlay;
class AVPacket;

// 视频解码播放线程
// 负责视频解码，播放
class XDecodeThread : public QThread 
{ 
public:
    XDecodeThread();
    virtual ~XDecodeThread();

    virtual void Push(AVPacket *pkt);
    virtual AVPacket *Pop();
    virtual void Clear();
    virtual void SetPause(bool isPause);
    std::atomic<bool> isExit_ = false;
protected:
    MPMCQueue<AVPacket*> packets_;
    int maxList_ = 100; // 最大缓存个数限制
    XDecode *decode_ = nullptr;
    std::atomic<bool> isPause_ = false;
public:
    std::mutex mtx_; // 子类 run() 中保护音频设备操作等
};

