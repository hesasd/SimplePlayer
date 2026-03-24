#include "fix_windows.h"
#include "XAudioThread.h"
#include "XAudioPlay.h"
#include "XDecode.h"
#include "XResample.h"
#include <iostream>
#include <memory>
#include <qdebug.h>

extern "C"{
    #include <libavcodec/codec_par.h>
    #include <libavcodec/avcodec.h>
    #include <libavcodec/packet.h>
}

XAudioThread::XAudioThread()
{
}

XAudioThread::~XAudioThread()
{
}


void XAudioThread::run() {

    auto pcm = std::make_unique<unsigned char[]>(1024 * 1024 * 10);
    while (!isExit_) {

        if(isPause_){
            msleep(5);
            continue;
        }

        AVPacket *pkt = Pop();

        if(!pkt){
            msleep(1);
            continue;
        }

        if(!decode_||!resample_||!ap_) {
            msleep(1);
            continue;
        }

        bool re = decode_->Send(pkt);
        if(!re){
            msleep(1);
            continue;
        }
        // One send, multiple recv
        while(!isExit_){
            if(isPause_){
                msleep(5);
                continue;
            }

            AVFrame *frame = decode_->Recv();
            if(!frame) break;

            // Audio resample
            int size = resample_->Resample(frame,pcm.get());
            if(size<=0) break;

            // Play audio
            while(!isExit_){
                if(ap_->GetFree() < size){
                    msleep(1);
                    continue;
                }
                ap_->Play(pcm.get(),size);
                break;
            }

            // 当前实际播放位置（毫秒）= 已发送时间 - 缓冲中未播时间
            // 使用原子读取保证跨线程一致性
            pts_ = ap_->GetPlayPositionMs();
        }
    }
}

bool XAudioThread::Open(AVCodecParameters *para, int sampleRate, int channels, QAudioFormat::SampleFormat sampleFormat, bool destroyPara, AVRational timeBase)
{
    if(!para) return false;

    // Clear previous state first
    Clear();
    std::lock_guard<std::mutex> lk(mtx_);
    pts_.store(0);
    if(!decode_)
        decode_ = new XDecode();
    if(!resample_)
        resample_ = new XResample();
    if(!ap_)
        ap_ = XAudioPlay::Get();

    // Save para pointers for subsequent free
    AVCodecParameters *para_for_decode = para;
    AVCodecParameters *para_for_resample = para;

    if(!decode_->Open(para_for_decode,false, timeBase)){
        std::cout << "XDecode open failed" << std::endl;
        if(destroyPara)
            avcodec_parameters_free(&para_for_decode);
        return false;
    }
    if(!resample_->Open(para_for_resample,false)){
        std::cout << "XResample open failed" << std::endl;
        if(destroyPara)
            avcodec_parameters_free(&para_for_resample);
        return false;
    }
    if(!ap_->Open(sampleRate,channels,sampleFormat)){
        std::cout << "XAudioPlay open failed" << std::endl;
        if(destroyPara)
            avcodec_parameters_free(&para);
        return false;
    }

    if(destroyPara)
        avcodec_parameters_free(&para);

    std::cout << "XAudioThread open success" << std::endl;

    return true;
}

void XAudioThread::SetPause(bool isPause)
{
    std::lock_guard<std::mutex> lk(mtx_);

    XDecodeThread::SetPause(isPause);
    if(ap_){
        ap_->Pause(isPause);
    }
}
