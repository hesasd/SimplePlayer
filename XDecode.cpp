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
    bool is_video = (para->codec_type == AVMEDIA_TYPE_VIDEO);

#ifdef USE_CUDA
    // 尝试创建 CUDA 硬件设备
    bool use_hw = false;
    int ret = av_hwdevice_ctx_create(&hw_device_ctx_, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0);
    if (ret < 0) {
        qDebug() << "CUDA hwdevice create failed, will use CPU decoding";
        hw_device_ctx_ = nullptr;
    } else {
        qDebug() << "CUDA hwdevice created successfully";
        use_hw = true;
    }

    // 尝试查找 CUDA 硬件解码器
    codec_ = nullptr;
    if (is_video && use_hw) {
        static const char *hw_decoder_names[] = {
            "h264_cuvid", "hevc_cuvid", "mjpeg_cuvid",
            "mpeg1_cuvid", "mpeg2_cuvid", "mpeg4_cuvid",
            "vc1_cuvid", "vp8_cuvid", "vp9_cuvid", "av1_cuvid",
        };

        for (const char *name : hw_decoder_names) {
            codec_ = avcodec_find_decoder_by_name(name);
            if (codec_ && codec_->id == para->codec_id) {
                qDebug() << "Found CUDA hardware decoder:" << name;
                break;
            }
            codec_ = nullptr;
        }
    }

    // 如果没有找到 CUDA 解码器，使用软件解码器
    if (!codec_) {
        if (use_hw) {
            qDebug() << "No CUDA decoder for" << avcodec_get_name(para->codec_id)
                     << ", falling back to CPU decoding";
        }
        codec_ = avcodec_find_decoder(para->codec_id);
    }
#else
    codec_ = avcodec_find_decoder(para->codec_id);
#endif

    if (!codec_) {
        qDebug() << "avcodec_find_decoder failed, codec_id:" << para->codec_id;
        if (destroyPara) avcodec_parameters_free(&para);
        return false;
    }

    // ============================================================
    // 创建解码器上下文
    // ============================================================
    codecCtx_ = avcodec_alloc_context3(codec_);
    avcodec_parameters_to_context(codecCtx_, para);

    // 多线程设置
    codecCtx_->thread_count = 0;  // 自动选择线程数
    codecCtx_->thread_type = FF_THREAD_SLICE | FF_THREAD_FRAME;

    // ============================================================
    // 硬件解码设置
    // ============================================================
#ifdef USE_CUDA
    if (use_hw && is_video) {
        // 使用 avcodec_get_hw_config 获取正确的像素格式
        const AVCodecHWConfig *hw_config = nullptr;
        for (int i = 0; (hw_config = avcodec_get_hw_config(codec_, i)) != nullptr; i++) {
            if (hw_config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX &&
                hw_config->device_type == AV_HWDEVICE_TYPE_CUDA) {
                hw_pix_fmt_ = hw_config->pix_fmt;
                qDebug() << "CUDA hw_pix_fmt:" << av_get_pix_fmt_name(hw_pix_fmt_);
                break;
            }
        }

        if (hw_pix_fmt_ != AV_PIX_FMT_NONE) {
            codecCtx_->hw_device_ctx = av_buffer_ref(hw_device_ctx_);
            is_hw_ = true;
        }
    }
#else
    (void)is_video;  // 避免警告
#endif

    // ============================================================
    // 解码选项优化
    // ============================================================

    // 尝试设置低延迟和快速解码选项
    AVDictionary *opts = nullptr;
    av_dict_set(&opts, "threads", "auto", 0);
    av_dict_set(&opts, "fast", "1", 0);  // 启用快速解码

    // H.264 特定优化
    if (para->codec_id == AV_CODEC_ID_H264) {
        // refs: 参考帧数量，越少解码越快（1=无B帧参考，最快）
        av_dict_set(&opts, "refs", "1", 0);
        // noavx: 禁用 AVX 指令集（兼容性更好）
        // av_dict_set(&opts, "noavx", "1", 0);
    }
    // HEVC 特定优化
    else if (para->codec_id == AV_CODEC_ID_HEVC) {
        av_dict_set(&opts, "threads", "0", 0);
    }
    // VP9 特定优化
    else if (para->codec_id == AV_CODEC_ID_VP9) {
        av_dict_set(&opts, "row_mt", "1", 0);  // 行级多线程
    }

    // 打开解码器
    int re = avcodec_open2(codecCtx_, codec_, &opts);
    av_dict_free(&opts);

    if (re < 0) {
        char buf[1024] = {0};
        av_strerror(re, buf, sizeof(buf)-1);
        qDebug() << "avcodec_open2 failed:" << buf;

        // 硬件解码失败，尝试软件解码
#ifdef USE_CUDA
        if (is_hw_) {
            qDebug() << "Hardware decoding failed, retrying with CPU...";
            av_buffer_unref(&hw_device_ctx_);
            hw_device_ctx_ = nullptr;
            is_hw_ = false;
            hw_pix_fmt_ = AV_PIX_FMT_NONE;

            // 重新创建上下文（软解）
            avcodec_free_context(&codecCtx_);
            codecCtx_ = avcodec_alloc_context3(codec_);
            avcodec_parameters_to_context(codecCtx_, para);
            codecCtx_->thread_count = 0;
            codecCtx_->thread_type = FF_THREAD_SLICE | FF_THREAD_FRAME;

            // 软解优化选项
            AVDictionary *sw_opts = nullptr;
            av_dict_set(&sw_opts, "threads", "auto", 0);
            if (para->codec_id == AV_CODEC_ID_H264) {
                av_dict_set(&sw_opts, "flags2", "+fast", 0);
                av_dict_set(&sw_opts, "refs", "1", 0);
            }
            re = avcodec_open2(codecCtx_, codec_, &sw_opts);
            av_dict_free(&sw_opts);

            if (re < 0) {
                av_strerror(re, buf, sizeof(buf)-1);
                qDebug() << "Software decoding also failed:" << buf;
                avcodec_free_context(&codecCtx_);
                codecCtx_ = nullptr;
                if (destroyPara) avcodec_parameters_free(&para);
                return false;
            }
            qDebug() << "Software decoding enabled as fallback";
        } else
#endif
        {
            avcodec_free_context(&codecCtx_);
            codecCtx_ = nullptr;
            if (destroyPara) avcodec_parameters_free(&para);
            return false;
        }
    }

    if (is_hw_) {
        qDebug() << "Hardware decoding enabled, pix_fmt: cuda";
    } else {
        qDebug() << "Software decoding enabled, codec:" << codec_->name;
    }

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
