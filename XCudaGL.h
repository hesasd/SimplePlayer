#pragma once

// fix_windows.h 必须在 GL.h 之前，解决 WINGDIAPI/APIENTRY 宏冲突
#include "fix_windows.h"

#include <atomic>
#include <mutex>
#include <cstdint>

// Qt OpenGL（Qt6 中 QtOpenGL 仍在原位置）
#include <QtOpenGL/QOpenGLShaderProgram>
#include <QtOpenGLWidgets/QOpenGLWidget>
#include <QtGui/QOpenGLFunctions>

// ============================================================
// XCudaGL — CUDA / OpenGL 零拷贝互操作封装
//
// 两条路径：
//   USE_CUDA=1  → 完整 CUDA 零拷贝路径（需要兼容的 CUDA Toolkit）
//   未定义        → 空实现，所有方法返回 false/nullptr
// ============================================================

#ifdef USE_CUDA
#include <cuda.h>
#include <cuda_runtime_api.h>
#include <cuda_gl_interop.h>

class XCudaGL
{
public:
    XCudaGL()  = default;
    ~XCudaGL() { Destroy(); }

    bool Init(int cuda_device = -1);
    void Destroy();
    bool RegisterTextures(GLuint tex_y, GLuint tex_u, GLuint tex_v,
                          int width, int height);
    void UnregisterTextures();
    bool UploadFromCuda(const void *cuda_y, const void *cuda_uv,
                       int pitch_y, int pitch_uv,
                       int w, int h);
    bool IsAvailable() const { return cuda_ctx_ != nullptr && initialized_; }

private:
    CUcontext  cuda_ctx_  = nullptr;
    CUdevice   cuda_dev_  = 0;
    bool       initialized_ = false;

    struct TextureResource {
        GLuint          tex_id    = 0;
        cudaGraphicsResource *cuda_res = nullptr;
        int             width      = 0;
        int             height     = 0;
    };
    TextureResource res_y_;
    TextureResource res_u_;
    TextureResource res_v_;

    std::mutex mtx_;

    bool RegisterOne(cudaGraphicsResource **cuda_res, GLuint tex_id,
                     int width, int height);
    void UnregisterOne(cudaGraphicsResource *&cuda_res);
};

inline bool XCudaGL::Init(int cuda_device)
{
    if (initialized_) return true;

    QOpenGLContext *gl_ctx = QOpenGLContext::currentContext();
    if (!gl_ctx) {
        qWarning("XCudaGL::Init: no current OpenGL context");
        return false;
    }

    CUresult err = cuInit(0);
    if (err != CUDA_SUCCESS) {
        qWarning("XCudaGL::Init: cuInit failed");
        return false;
    }

    int dev = cuda_device >= 0 ? cuda_device : 0;
    err = cuDeviceGet(&cuda_dev_, dev);
    if (err != CUDA_SUCCESS) {
        qWarning("XCudaGL::Init: cuDeviceGet failed");
        return false;
    }

    int major = 0, minor = 0;
    cuDeviceGetAttribute(&major, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MAJOR, cuda_dev_);
    cuDeviceGetAttribute(&minor, CU_DEVICE_ATTRIBUTE_COMPUTE_CAPABILITY_MINOR, cuda_dev_);

    err = cuCtxCreate_v2(&cuda_ctx_,
                         CU_CTX_SCHED_BLOCKING_SYNC | CU_CTX_MAP_HOST,
                         cuda_dev_);
    if (err != CUDA_SUCCESS) {
        qWarning("XCudaGL::Init: cuCtxCreate failed");
        cuda_ctx_ = nullptr;
        return false;
    }

    initialized_ = true;
    qDebug("XCudaGL::Init: CUDA %d.%d context created", major, minor);
    return true;
}

inline void XCudaGL::Destroy()
{
    if (!initialized_) return;
    UnregisterTextures();

    if (cuda_ctx_) {
        cuCtxDestroy(cuda_ctx_);
        cuda_ctx_ = nullptr;
    }
    initialized_ = false;
}

inline bool XCudaGL::RegisterOne(cudaGraphicsResource **cuda_res,
                                  GLuint tex_id,
                                  int width, int height)
{
    if (!cuda_res || !tex_id || !initialized_) return false;

    CUresult err = cudaGraphicsGLRegisterImage(
        cuda_res,
        tex_id,
        GL_TEXTURE_2D,
        cudaGraphicsMapFlagsNone);
    if (err != CUDA_SUCCESS) {
        qWarning("XCudaGL: cudaGraphicsGLRegisterImage failed for tex=%u", tex_id);
        *cuda_res = nullptr;
        return false;
    }
    qDebug("XCudaGL: registered tex=%u (%dx%d)", tex_id, width, height);
    return true;
}

inline void XCudaGL::UnregisterOne(cudaGraphicsResource *&cuda_res)
{
    if (!cuda_res) return;
    cudaGraphicsUnregisterResource(cuda_res);
    cuda_res = nullptr;
}

inline bool XCudaGL::RegisterTextures(GLuint tex_y, GLuint tex_u, GLuint tex_v,
                                      int width, int height)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!IsAvailable()) return false;

    UnregisterTextures();

    bool ok = true;
    ok &= RegisterOne(&res_y_.cuda_res, tex_y, width, height);
    res_y_.tex_id = tex_y; res_y_.width = width; res_y_.height = height;

    ok &= RegisterOne(&res_u_.cuda_res, tex_u, width / 2, height / 2);
    res_u_.tex_id = tex_u; res_u_.width = width / 2; res_u_.height = height / 2;

    ok &= RegisterOne(&res_v_.cuda_res, tex_v, width / 2, height / 2);
    res_v_.tex_id = tex_v; res_v_.width = width / 2; res_v_.height = height / 2;

    if (!ok) {
        UnregisterTextures();
        qWarning("XCudaGL::RegisterTextures: partially failed, falling back to CPU path");
    } else {
        qDebug("XCudaGL::RegisterTextures: all 3 planes registered for %dx%d", width, height);
    }
    return ok;
}

inline void XCudaGL::UnregisterTextures()
{
    std::lock_guard<std::mutex> lk(mtx_);
    UnregisterOne(res_y_.cuda_res); res_y_.tex_id = 0;
    UnregisterOne(res_u_.cuda_res); res_u_.tex_id = 0;
    UnregisterOne(res_v_.cuda_res); res_v_.tex_id = 0;
}

inline bool XCudaGL::UploadFromCuda(const void *cuda_y, const void *cuda_uv,
                                    int pitch_y, int pitch_uv,
                                    int w, int h)
{
    if (!IsAvailable()) return false;
    if (!cuda_y || !cuda_uv) return false;
    if (!res_y_.cuda_res || !res_u_.cuda_res || !res_v_.cuda_res) return false;

    std::lock_guard<std::mutex> lk(mtx_);

    cudaArray_t dev_arr_y = nullptr;
    cudaArray_t dev_arr_u = nullptr;
    cudaArray_t dev_arr_v = nullptr;

    cudaGraphicsMapResources(1, &res_y_.cuda_res, 0);
    cudaGraphicsSubResourceGetMappedArray(&dev_arr_y, res_y_.cuda_res, 0, 0);

    cudaGraphicsMapResources(1, &res_u_.cuda_res, 0);
    cudaGraphicsSubResourceGetMappedArray(&dev_arr_u, res_u_.cuda_res, 0, 0);

    cudaGraphicsMapResources(1, &res_v_.cuda_res, 0);
    cudaGraphicsSubResourceGetMappedArray(&dev_arr_v, res_v_.cuda_res, 0, 0);

    CUDA_MEMCPY2D copy_y = {};
    copy_y.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    copy_y.srcDevice     = reinterpret_cast<CUdeviceptr>(cuda_y);
    copy_y.srcPitch      = pitch_y;
    copy_y.dstMemoryType = CU_MEMORYTYPE_ARRAY;
    copy_y.dstArray      = dev_arr_y;
    copy_y.dstPitch      = 0;
    copy_y.WidthInBytes  = w;
    copy_y.Height        = h;
    cuMemcpy2D_v2(&copy_y);

    const int uv_w = w;
    const int uv_h = h / 2;

    CUDA_MEMCPY2D copy_u = {};
    copy_u.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    copy_u.srcDevice     = reinterpret_cast<CUdeviceptr>(cuda_uv);
    copy_u.srcPitch      = pitch_uv;
    copy_u.dstMemoryType = CU_MEMORYTYPE_ARRAY;
    copy_u.dstArray      = dev_arr_u;
    copy_u.dstPitch      = 0;
    copy_u.WidthInBytes  = uv_w;
    copy_u.Height        = uv_h;
    cuMemcpy2D_v2(&copy_u);

    CUDA_MEMCPY2D copy_v = {};
    copy_v.srcMemoryType = CU_MEMORYTYPE_DEVICE;
    copy_v.srcDevice     = reinterpret_cast<CUdeviceptr>(static_cast<const char*>(cuda_uv) + uv_w);
    copy_v.srcPitch      = pitch_uv;
    copy_v.dstMemoryType = CU_MEMORYTYPE_ARRAY;
    copy_v.dstArray      = dev_arr_v;
    copy_v.dstPitch      = 0;
    copy_v.WidthInBytes  = uv_w;
    copy_v.Height        = uv_h;
    cuMemcpy2D_v2(&copy_v);

    cudaGraphicsUnmapResources(1, &res_v_.cuda_res, 0);
    cudaGraphicsUnmapResources(1, &res_u_.cuda_res, 0);
    cudaGraphicsUnmapResources(1, &res_y_.cuda_res, 0);

    return true;
}

#else // #ifdef USE_CUDA — 空实现（CPU 渲染路径）

class XCudaGL
{
public:
    XCudaGL()  = default;
    ~XCudaGL() = default;

    bool Init(int = -1)              { return false; }
    void Destroy()                   {}
    bool RegisterTextures(GLuint, GLuint, GLuint, int, int) { return false; }
    void UnregisterTextures()        {}
    bool UploadFromCuda(const void*, const void*, int, int, int, int) { return false; }
    bool IsAvailable() const         { return false; }
};

#endif // #ifdef USE_CUDA
