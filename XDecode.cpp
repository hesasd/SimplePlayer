#include "fix_windows.h"
#include "XDecode.h"
#include <mutex>
#include <ostream>
#include <qdebug.h>
#include <qlogging.h>

extern "C" {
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

XDecode::XDecode()
{
}

XDecode::~XDecode()
{
    Close();
}

bool XDecode::Open(AVCodecParameters *para, bool destroyPara, AVRational timeBase)
{
    if (!para) return false;
    Close();

    std::lock_guard<std::mutex> lk(mtx_);
    timeBase_ = timeBase;

#ifdef USE_CUDA
    int ret = av_hwdevice_ctx_create(&hw_device_ctx_, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0);
    if (ret < 0) {
        qDebug() << "CUDA hwdevice create failed, will use CPU decoding";
        hw_device_ctx_ = nullptr;
    } else {
        qDebug() << "CUDA hwdevice created successfully";
    }
#endif

    bool is_video = (para->codec_type == AVMEDIA_TYPE_VIDEO);
#ifdef USE_CUDA
    if (is_video && hw_device_ctx_) {
        static const char *hw_decoder_names[] = {
            "h264_cuvid", "hevc_cuvid", "mjpeg_cuvid",
            "mpeg1_cuvid", "mpeg2_cuvid", "mpeg4_cuvid",
            "vc1_cuvid", "vp8_cuvid", "vp9_cuvid", "av1_cuvid",
        };

        codec_ = nullptr;
        for (const char *name : hw_decoder_names) {
            codec_ = avcodec_find_decoder_by_name(name);
            if (codec_ && codec_->id == para->codec_id) {
                qDebug() << "Found CUDA hardware decoder:" << name;
                break;
            }
            codec_ = nullptr;
        }

        if (!codec_) {
            qDebug() << "No specific CUDA decoder, using default with CUDA device";
            codec_ = avcodec_find_decoder(para->codec_id);
        }
    } else {
        codec_ = avcodec_find_decoder(para->codec_id);
    }
#else
    codec_ = avcodec_find_decoder(para->codec_id);
#endif

    if (!codec_) {
        qDebug() << "avcodec_find_decoder failed, codec_id:" << para->codec_id;
        if (destroyPara) avcodec_parameters_free(&para);
#ifdef USE_CUDA
        if (hw_device_ctx_) { av_buffer_unref(&hw_device_ctx_); hw_device_ctx_ = nullptr; }
#endif
        return false;
    }

    codecCtx_ = avcodec_alloc_context3(codec_);
    avcodec_parameters_to_context(codecCtx_, para);
    codecCtx_->thread_count = 0;

#ifdef USE_CUDA
    if (hw_device_ctx_ && is_video) {
        codecCtx_->hw_device_ctx = av_buffer_ref(hw_device_ctx_);
        is_hw_ = true;
        qDebug() << "Hardware decoding enabled, pix_fmt: CUDA";
    }
#endif

    AVDictionary *opts = nullptr;
    int re = avcodec_open2(codecCtx_, codec_, &opts);
    av_dict_free(&opts);
    if (re < 0) {
        char buf[1024] = {0};
        av_strerror(re, buf, sizeof(buf)-1);
        qDebug() << "avcodec_open2 failed:" << buf;
        avcodec_free_context(&codecCtx_);
        codecCtx_ = nullptr;
#ifdef USE_CUDA
        if (hw_device_ctx_) { av_buffer_unref(&hw_device_ctx_); hw_device_ctx_ = nullptr; }
#endif
        is_hw_ = false;
        if (destroyPara) avcodec_parameters_free(&para);
        return false;
    }

    qDebug() << "avcodec_open2 success, codec:" << codec_->name;
    if (destroyPara) avcodec_parameters_free(&para);
    return true;
}

bool XDecode::Send(AVPacket *pkt)
{
    if (!pkt || pkt->size <= 0 || !pkt->data) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!codecCtx_) return false;
    int re = avcodec_send_packet(codecCtx_, pkt);
    av_packet_free(&pkt);
    return (re == 0);
}

// Recv: always returns a software frame.
// Caller receives ownership; hardware frames are transferred to CPU memory.
AVFrame* XDecode::Recv()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!codecCtx_) return nullptr;

    AVFrame *frame = av_frame_alloc();
    int re = avcodec_receive_frame(codecCtx_, frame);
    if (re != 0) {
        av_frame_free(&frame);
        return nullptr;
    }

    if (is_hw_ && frame->format == hw_pix_fmt_) {
        AVFrame *sw = av_frame_alloc();
        sw->format = AV_PIX_FMT_YUV420P;
        sw->width  = frame->width;
        sw->height = frame->height;

        re = av_frame_get_buffer(sw, 0);
        if (re < 0) {
            qDebug() << "Failed to allocate software frame buffer";
            av_frame_free(&sw);
            av_frame_free(&frame);
            return nullptr;
        }

        re = av_hwframe_transfer_data(sw, frame, 0);
        if (re < 0) {
            char buf[1024] = {0};
            av_strerror(re, buf, sizeof(buf)-1);
            qDebug() << "Hardware frame transfer failed:" << buf;
            av_frame_free(&sw);
            av_frame_free(&frame);
            return nullptr;
        }

        sw->pts      = frame->pts;
        sw->pkt_dts  = frame->pkt_dts;
        sw->duration = frame->duration;
        av_frame_free(&frame);
        frame = sw;
    }

    if (frame->pts != AV_NOPTS_VALUE) {
        pts_ = av_rescale_q(frame->pts, timeBase_, {1, AV_TIME_BASE});
    }
    return frame;
}

void XDecode::Close()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (codecCtx_) {
        avcodec_free_context(&codecCtx_);
        codecCtx_ = nullptr;
    }
#ifdef USE_CUDA
    if (hw_device_ctx_) {
        av_buffer_unref(&hw_device_ctx_);
        hw_device_ctx_ = nullptr;
    }
#endif
    is_hw_ = false;
    hw_pix_fmt_ = AV_PIX_FMT_NONE;
    pts_ = 0;
}

void XDecode::Clear()
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (codecCtx_) {
        avcodec_flush_buffers(codecCtx_);
    }
}
