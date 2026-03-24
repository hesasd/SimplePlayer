#include "fix_windows.h"
#include "XDemux.h"
#include <mutex>
#include <iostream>
#include <qdebug.h>
#include <qlogging.h>

extern "C" {
    #include <libavutil/error.h>
    #include <libavcodec/codec.h>
    #include "libavcodec/avcodec.h"
    #include "libavformat/avformat.h"
    #include <libavcodec/packet.h>
    #include <libavutil/avutil.h>
    #include <libavformat/avio.h>
    #include <libavcodec/codec_par.h>
    #include <libavutil/frame.h>
    #include <libswscale/swscale.h>
    #include <libavutil/pixfmt.h>
    #include <libswresample/swresample.h>
    #include <libavutil/channel_layout.h>
}

// Windows console UTF-8 support
#ifdef _WIN32
#include <windows.h>
static void InitConsoleUTF8() {
    SetConsoleOutputCP(CP_UTF8);
}
#else
static void InitConsoleUTF8() {}
#endif

XDemux::XDemux()
{
    InitConsoleUTF8();
    static bool isInit = true;
    std::lock_guard<std::mutex> initLock(mtx_);
    if(isInit){
        // Initialize network library
        avformat_network_init();
        isInit = false;
    }
}

XDemux::~XDemux()
{

}
bool XDemux::Open(const char *url)
{

    Close();

    AVDictionary *opts = NULL;
    av_dict_set(&opts, "rtsp_transport", "tcp", 0);
    av_dict_set(&opts, "max_delay", "500", 0);

    std::unique_lock<std::mutex> lk(mtx_);
    // Initialize demuxer
    int re = avformat_open_input(
        &ic_,
        url,
        0,
        &opts
    );
    if (!ic_) {
        lk.unlock();
        char buf[1024] = {0};
        av_strerror(re, buf, sizeof(buf)-1);
        qDebug() << "open input failed:" << buf;
        return false;
    }
    qDebug() << "open input success";

    // Get stream info
    re = avformat_find_stream_info(ic_, 0);
    totalMs_ = ic_->duration / (AV_TIME_BASE / 1000);
    qDebug() << "totalMs:" << totalMs_;
    // Print stream details
    av_dump_format(ic_, 0, url, 0);

    // Get video stream
    videoStream_ = av_find_best_stream(ic_, AVMEDIA_TYPE_VIDEO, -1, -1, NULL,0);
    if (videoStream_ >= 0) {
        AVStream *as = ic_->streams[videoStream_];
        width_ = as->codecpar->width;
        height_ = as->codecpar->height;
        qDebug() << "Video - width:" << width_ << "height:" << height_;
        qDebug() << "codec:" << avcodec_get_name(as->codecpar->codec_id);
        qDebug() << "fps:" << av_q2d(as->avg_frame_rate);
    } else {
        qDebug() << "No video stream found";
    }

    // Get audio stream
    audioStream_ = av_find_best_stream(ic_, AVMEDIA_TYPE_AUDIO, -1, -1, NULL,0);
    if (audioStream_ >= 0) {
        AVStream *as = ic_->streams[audioStream_];
        qDebug() << "Audio - sample_rate:" << as->codecpar->sample_rate
                 << "channels:" << as->codecpar->ch_layout.nb_channels
                 << "codec:" << avcodec_get_name(as->codecpar->codec_id);
    } else {
        qDebug() << "No audio stream found";
    }

    return true;
}

// Space needs caller to free, free AVPacket object space and data space
AVPacket* XDemux::Read()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!ic_) return nullptr;
    AVPacket *pkt = av_packet_alloc();
    int re = av_read_frame(ic_, pkt);
    if(re != 0) {
        av_packet_free(&pkt);
        return nullptr;
    }
    // Convert pts to milliseconds using stream's timebase
    AVStream *st = ic_->streams[pkt->stream_index];
    if (st->time_base.num > 0) {
        pkt->pts = av_rescale_q(pkt->pts, st->time_base, {1, AV_TIME_BASE}) / 1000;
        pkt->dts = av_rescale_q(pkt->dts, st->time_base, {1, AV_TIME_BASE}) / 1000;
    }

    return pkt;
}

// Get video parameters, returned space needs cleanup
AVCodecParameters* XDemux::CopyVPara()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!ic_){
        return nullptr;
    }
    AVCodecParameters *pa = avcodec_parameters_alloc();
    avcodec_parameters_copy(pa, ic_->streams[videoStream_]->codecpar);
    return pa;
}

AVCodecParameters* XDemux::CopyAPara()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!ic_){
        return nullptr;
    }
    AVCodecParameters *pa = avcodec_parameters_alloc();
    avcodec_parameters_copy(pa, ic_->streams[audioStream_]->codecpar);
    return pa;
}

// Seek position pos 0.0 ~ 1.0
bool XDemux::Seek(double pos)
{
    if(!ic_)
        return false;

    std::lock_guard<std::mutex> lk(mtx_);

    int seekPos = ic_->streams[videoStream_]->duration * pos;

    int re = av_seek_frame(ic_, videoStream_, seekPos, AVSEEK_FLAG_BACKWARD|AVSEEK_FLAG_FRAME);
    if(re<0){
        qDebug() << "seek error";
        return false;
    }

    avformat_flush(ic_);

    return true;
}

// Clear buffer
void XDemux::Clear()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!ic_)
        return;
    avformat_flush(ic_);
}

// Close ic
void XDemux::Close()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if(!ic_) return;
    avformat_close_input(&ic_);
}
bool XDemux::isAudio(AVPacket *pkt)
{
    if(!pkt || audioStream_ < 0) return false;
    return pkt->stream_index == audioStream_;
}

bool XDemux::isVideo(AVPacket *pkt)
{
    if(!pkt || videoStream_ < 0) return false;
    return pkt->stream_index == videoStream_;
}

double XDemux::GetVideoFPS()
{
    if (ic_ == nullptr || videoStream_ < 0) return 0.0;
    AVStream *stream = ic_->streams[videoStream_];
    return av_q2d(stream->avg_frame_rate);
}

AVRational XDemux::GetVTimeBase() const
{
    if (ic_ == nullptr || videoStream_ < 0) return {1, 1000};
    return ic_->streams[videoStream_]->time_base;
}

AVRational XDemux::GetATimeBase() const
{
    if (ic_ == nullptr || audioStream_ < 0) return {1, 1000};
    return ic_->streams[audioStream_]->time_base;
}
