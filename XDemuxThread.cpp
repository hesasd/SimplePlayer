#include "fix_windows.h"
#include "XDemuxThread.h"
#include "XDemux.h"
#include "XVideoThread.h"
#include "XAudioThread.h"
#include <QAudioFormat>
#include <iostream>
#include <mutex>

extern "C"{
    #include <libavcodec/packet.h>
    #include <libavcodec/codec_par.h>
}

XDemuxThread::XDemuxThread()
{

}

XDemuxThread::~XDemuxThread()
{
    isExit_ = true;
    Clear();
    if(vt_) {
        delete vt_;
    }
    if(at_) {
        delete at_;
    }
    if(demux_) {
        delete demux_;
    }

    wait();
}

void XDemuxThread::run()
{
    while(!isExit_){
        if(!demux_){
            msleep(5);
            continue;
        }

        // Handle pause
        if(isPause_) {
            msleep(5);
            continue;
        }

        if(vt_&&at_){
           vt_->synpts_.store(at_->pts_.load());
           pts_.store(at_->pts_.load());
        }
        std::unique_lock<std::mutex> lk(mtx_);
        AVPacket *pkt = demux_->Read();
        if(!pkt){
            lk.unlock();
            msleep(5);
            continue;
        }
        if(demux_->isVideo(pkt)){
            // Video
            vt_->Push(pkt);
        }else if(demux_->isAudio(pkt)){
            // Audio
            at_->Push(pkt);
        }else {
            av_packet_free(&pkt);
        }
    }
}

bool XDemuxThread::Open(const char *url,IVideoCall *call)
{
    if(url==0 || url[0]==0){
        return false;
    }

    // Close previous resources first
    Clear();
    SetPause(false);

    std::lock_guard<std::mutex> lk(mtx_);
    if(!demux_){
        demux_ = new XDemux();
    }
    if(!vt_) vt_ = new XVideoThread();
    if(!at_) at_ = new XAudioThread();

    // Open demuxer
    if(!demux_->Open(url)){
        std::cout << "XDemuxThread::Open() failed" << std::endl;
        return false;
    }
    totalMs_ = demux_->totalMs_;

    // Open decoder and processing threads
    AVCodecParameters *vpara = demux_->CopyVPara();
    if(!vt_->Open(vpara, call, demux_->GetVTimeBase())){
        std::cout << "XVideoThread::Open() failed" << std::endl;
        avcodec_parameters_free(&vpara);
        demux_->Close();
        return false;
    }
    avcodec_parameters_free(&vpara);

    // destroyPara must be false: XAudioThread::Open(..., true) already frees para on success;
    // XDemuxThread was also calling avcodec_parameters_free -> double-free / heap corruption.
    AVCodecParameters *apara = demux_->CopyAPara();
    if(!at_->Open(apara, 44100, 2, QAudioFormat::Int16, false, demux_->GetATimeBase())){
        std::cout << "XAudioThread::Open() failed" << std::endl;
        avcodec_parameters_free(&apara);
        demux_->Close();
        return false;
    }
    avcodec_parameters_free(&apara);

    std::cout << "XDemuxThread::Open() success" << std::endl;
    return true;
}

// Clear resources only
void XDemuxThread::Clear()
{
    std::lock_guard<std::mutex> lk(mtx_);

    if(vt_) {
        vt_->Clear();
    }
    if(at_) {
        at_->Clear();
    }
    if(demux_) {
        demux_->Clear();
    }
}

void XDemuxThread::Start()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!demux_){
        demux_ = new XDemux();
    }
    if(!vt_) vt_ = new XVideoThread();
    if(!at_) at_ = new XAudioThread();

    vt_->start();
    at_->start();

    // Start this thread
    QThread::start();

}

void XDemuxThread::SetPause(bool isPause)
{
    isPause_ = isPause;
    {
        std::lock_guard<std::mutex> lk(mtx_);

        // Sync pause state for audio and video threads
        if(at_) at_->SetPause(isPause);
        if(vt_) vt_->SetPause(isPause);
    }

}

bool XDemuxThread::IsPaused()
{
    return isPause_;
}

void XDemuxThread::Seek(double pos)
{
    if (!demux_) return;

    // Pause playback first
    SetPause(true);
    std::cout << "seek start" << std::endl;
    Clear();
    std::cout << "seek pos:" << pos << std::endl;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        // Execute actual seek operation
        demux_->Seek(pos);
    }

    std::cout << "seek end" << std::endl;
    // Resume previous state
    SetPause(false);
}
