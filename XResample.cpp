#include "fix_windows.h"
#include "XResample.h"
#include <cstdint>
#include <mutex>

extern "C"{
    #include <libswresample/swresample.h>
    #include <libavcodec/avcodec.h>
    #include <libavutil/samplefmt.h>
    #include <libavutil/frame.h>
}

XResample::XResample(void)
{

}

XResample::~XResample(void)
{

}

// Return resampled data size
int XResample::Resample(AVFrame *in,unsigned char *out)
{
    if(!in) return 0;
    if(!out){
        av_frame_free(&in);
    }
    uint8_t *out_data[2] = {0};
    out_data[0] = out;
    int re = swr_convert(swr_ctx_,
        out_data,in->nb_samples,
        in->data,in->nb_samples
    );
    int bytes_per_sample = av_get_bytes_per_sample(AV_SAMPLE_FMT_S16);
    int size = re*in->ch_layout.nb_channels * bytes_per_sample;
    av_frame_free(&in);
    return size;
}

// Output parameters same as input except sample format, output is S16
bool XResample::Open(AVCodecParameters *para,bool destroyPara)
{
    if(!para) return false;

    std::lock_guard<std::mutex> lck(mtx_);

    // Free previous context if exists
    if(swr_ctx_) {
        swr_free(&swr_ctx_);
        swr_ctx_ = nullptr;
    }

    // Allocate and initialize resample context
    int ret = swr_alloc_set_opts2(
        &swr_ctx_,
        &para->ch_layout,
        out_sample_fmt_,
        para->sample_rate,
        &para->ch_layout,
        (AVSampleFormat)para->format,
        para->sample_rate,
        0,
        NULL
    );

    if (!swr_ctx_ || ret < 0) {
        char err_buf[1024] = {0};
        av_strerror(ret, err_buf, sizeof(err_buf));
        fprintf(stderr, "swr_alloc_set_opts2 failed: %s\n", err_buf);
        if(destroyPara)
            avcodec_parameters_free(&para);
        return false;
    }

    // Initialize resample context
    ret = swr_init(swr_ctx_);
    if (ret < 0) {
        char err_buf[1024] = {0};
        av_strerror(ret, err_buf, sizeof(err_buf));
        fprintf(stderr, "swr_init failed: %s\n", err_buf);
        swr_free(&swr_ctx_);
        if(destroyPara)
            avcodec_parameters_free(&para);
        return false;
    }

    // Free para after success
    if(destroyPara)
        avcodec_parameters_free(&para);

    return true;
}

void XResample::Close()
{
    std::lock_guard<std::mutex> lck(mtx_);

    if(swr_ctx_) {
        swr_free(&swr_ctx_);
        swr_ctx_ = nullptr;
    }
}
