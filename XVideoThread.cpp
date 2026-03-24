#include "fix_windows.h"
#include "XVideoThread.h"
#include "XDecodeCuda.h"
#include "XVideoWidget.h"
#include <cstdint>
#include <iostream>
#include <mutex>
#include <QElapsedTimer>

extern "C"{
    #include "libavcodec/avcodec.h"
    #include "libavformat/avformat.h"
    #include "libswscale/swscale.h"
    #include "libavutil/imgutils.h"
    #include "libavutil/frame.h"
    #include "libavutil/time.h"
    #include "libavutil/pixfmt.h"
    #include "libavutil/pixdesc.h"
    #include "libavutil/avutil.h"
    #include <libavcodec/packet.h>
}

XVideoThread::XVideoThread()
{
    frame_timer_.restart();
}

XVideoThread::~XVideoThread()
{
    // 防止 ~XDecodeThread() 先 delete decode_ 后，decode_cuda_ 成为悬垂指针
    // 注意：必须先于 ~XDecodeThread 执行 delete（由派生类析构顺序保证）
    if (decode_cuda_) {
        // decode_cuda_ 与 decode_ 指向同一对象，
        // XDecodeThread::~XDecodeThread 会 delete decode_，
        // 此处提前置空避免 double-delete
        decode_cuda_ = nullptr;
    }
}

void XVideoThread::run()
{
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

        if(!decode_){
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

            // ================================================================
            // 优先 CUDA 零拷贝路径
            // ================================================================
            if (decode_cuda_) {
                XVideoFrame *vf = decode_cuda_->RecvCuda();
                if (vf) {
                    // FPS 统计
                    static int frame_count = 0;
                    static qint64 last_fps_time = 0;
                    frame_count++;
                    qint64 elapsed = frame_timer_.elapsed();
                    if (elapsed - last_fps_time >= 1000) {
                        double fps = frame_count * 1000.0 / (elapsed - last_fps_time);
                        qDebug() << "[Decode FPS]" << fps << "  frames:" << frame_count
                                 << (vf->is_cuda() ? "[CUDA ZeroCopy]" : "[CPU]");
                        frame_count = 0;
                        last_fps_time = elapsed;
                    }

                    // 音频同步
                    long long syn = synpts_.load();
                    if (syn > 0) {
                        long long diff = decode_cuda_->pts_ - syn;
                        if (diff < -500) {
                            delete vf;
                            continue;
                        }
                    }

                    if (vf->is_cuda()) {
                        // 零拷贝路径：直接推送 CUDA XVideoFrame
                        call_->RepaintCuda(vf);
                    } else {
                        // CPU 回退：Repaint(AVFrame*) 会再包一层 XVideoFrame 并接管 frame。
                        // 必须先让本 vf 放弃 frame_，否则 delete vf 会 av_frame_free，
                        // Repaint 里拿到的已是悬空指针，随后二次释放会触发堆损坏 / __debugbreak。
                        AVFrame *sw = vf->frame_;
                        vf->frame_ = nullptr;
                        delete vf;
                        call_->Repaint(sw);
                    }
                    continue;
                }
            }

            // ================================================================
            // CPU 软件路径（无 CUDA 时）
            // ================================================================
            AVFrame *frame = decode_->Recv();
            if(!frame) break;

            static int frame_count = 0;
            static qint64 last_fps_time = 0;
            frame_count++;
            qint64 elapsed = frame_timer_.elapsed();
            if (elapsed - last_fps_time >= 1000) {
                double fps = frame_count * 1000.0 / (elapsed - last_fps_time);
                qDebug() << "[Decode FPS]" << fps << "  frames:" << frame_count
                         << "[CPU]";
                frame_count = 0;
                last_fps_time = elapsed;
            }

            long long syn = synpts_.load();
            if (syn > 0) {
                long long diff = decode_->pts_ - syn;
                if (diff < -500) {
                    av_frame_free(&frame);
                    continue;
                }
            }

            call_->Repaint(frame);
        }
    }
}

bool XVideoThread::Open(AVCodecParameters *para, IVideoCall *call, AVRational timeBase)
{
    if(!para) return false;
    Clear();
    synpts_.store(0);
    this->call_ = call;
    if(call){
        call->Init(para->width, para->height);
    }

    // 使用 XDecodeCuda（继承自 XDecode，自动回退到软件路径）
    if(!decode_cuda_) decode_cuda_ = new XDecodeCuda();

    // 父类的 decode_ 保持与 decode_cuda_ 同步（用于 CPU 路径共享）
    decode_ = decode_cuda_;

    if(!decode_cuda_->Open(para, false, timeBase)){
        std::cout << "XVideoThread::Open() failed" << std::endl;
        return false;
    }
    std::cout << "XVideoThread::Open() ok" << std::endl;
    frame_timer_.restart();
    return true;
}
