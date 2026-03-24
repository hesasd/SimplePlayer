#pragma once
/**
 * XDecodeCuda — XDecode CUDA 扩展
 *
 * 在软件路径（XDecode::Recv）之外，额外提供零拷贝路径：
 *   RecvCuda() 从 cuvid 解码器直接取出 CUDA device pointer，
 *   XVideoWidget 通过 XCudaGL::UploadFromCuda 上传到 OpenGL 纹理。
 *
 * 全程无 CPU-GPU 往返：cuvid → CUDA VRAM → OpenGL VRAM → GPU shader → 显示。
 */

#include "XDecode.h"

struct XVideoFrame; // 前向声明，避免循环 include

class XDecodeCuda : public XDecode
{
public:
    /** 从解码器取出 CUDA 硬件帧（不执行 CPU 拷贝，返回 device pointer）
     *
     * 返回 XVideoFrame*（所有者为调用方，需在适当时机 delete）：
     *  - is_cuda() == true  → cuda_y_/cuda_uv_ 为 CUDA device pointer
     *                          可通过 XCudaGL::UploadFromCuda 上传到 OpenGL 纹理
     *  - frame_             → 可为空（零拷贝路径不需要软件帧）
     *
     * 返回 nullptr 表示当前无帧可取。
     *
     * 备注：device pointer 由 FFmpeg/cuvid 管理生命周期，
     *       必须在同一帧内完成 UploadFromCuda，不能跨帧持有。
     */
    XVideoFrame *RecvCuda();

    /** 释放上一次 RecvCuda 返回的硬件帧引用（如果需要）
     *  通常在 UploadFromCuda 完成后由 XVideoWidget 调用 */
    void FreeLastCudaFrame();
};
