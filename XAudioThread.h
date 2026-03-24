#pragma once

#include <QThread>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <QAudioSink>
#include "XDecodeThread.h"

extern "C" {
#include <libavcodec/packet.h>
}

class AVCodecParameters;
class XResample;
class XAudioPlay;

// 音频解码播放线程
// 负责音频解码，重采样，播放
class XAudioThread : public XDecodeThread 
{ 
public:
    XAudioThread();
    virtual ~XAudioThread();

    void run() override;
    // 打开解码/重采样/播放。destroyPara: 为 true 时由本函数释放 para；为 false 时由调用者释放（避免与外层重复 free）
    // timeBase: 音频流时间基，用于把 frame->pts 转为毫秒
    bool Open(AVCodecParameters *para, int sampleRate = 44100, int channels = 2, QAudioFormat::SampleFormat sampleFormat = QAudioFormat::Int16, bool destroyPara = false, AVRational timeBase = {1, 1000});
    std::atomic<long long> pts_ = 0; // 当前音频播放的pts (毫秒)
    void SetPause(bool isPause) override;
protected:
    XAudioPlay *ap_ = nullptr;
    XResample *resample_ = nullptr;
};
