#pragma once

#include <mutex>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/codec_par.h>
#include <libavutil/rational.h>
}

/*
    解封装类 XDemux
        --> 解码 XDecode
*/ 

class XDemux
{
public:
    XDemux();
    virtual ~XDemux();

    // 打开媒体文件，或者流媒体 rtmp http rstp
    virtual bool Open(const char *url);
    // 空间需要调用者释放，释放AVPacket对象空间，和数据空间 av_packet_free
    virtual AVPacket *Read();

    // 获取视频参数,返回的空间需要清理 avcodec_parameters_free
    AVCodecParameters *CopyVPara();
    // 获取音频参数
    AVCodecParameters *CopyAPara();

    // seek 位置 pos 0.0 - 1.0
    virtual bool Seek(double pos);

    // 清空读取缓存
    virtual void Clear();
    virtual void Close();

    // pkt携带流索引，而索引类型需要从解封装器判断
    bool isAudio(AVPacket *pkt);
    bool isVideo(AVPacket *pkt);

    // 同步
    double GetVideoFPS();

    // 获取流时间基（用于解码器 PTS 转换）
    AVRational GetVTimeBase() const;
    AVRational GetATimeBase() const;

    int totalMs_ = 0;
    int width_ = 0;
    int height_ = 0;
    
private:
    // 解封装上下文
    AVFormatContext *ic_ = NULL; // 解封装上下文指针
    
    int videoStream_ = -1;
    int audioStream_ = -1;
    std::mutex mtx_; // 对ic的操作需要互斥

};