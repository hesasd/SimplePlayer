# SimplePlayer - 轻量级 FFmpeg 视频播放器

基于 FFmpeg + Qt6 的跨平台视频播放器，支持 CUDA 硬件加速（可选）。

## 项目架构

```
┌─────────────────────────────────────────────────────────────────┐
│                         Widget (UI层)                           │
│  - 打开文件 / 暂停播放 / 进度条拖动 / 双击全屏                    │
└─────────────────────────┬───────────────────────────────────────┘
                          │
┌─────────────────────────▼───────────────────────────────────────┐
│                     XDemuxThread (解封装线程)                     │
│  - 读取媒体文件，分离视频/音频 packet                              │
│  - 管理 XVideoThread 和 XAudioThread                             │
│  - Seek 跳转                                                    │
└──────┬──────────────────────────────┬─────────────────────────────┘
       │                              │
┌──────▼──────────────────────────────▼─────────────────────────────┐
│                   XVideoThread (视频解码线程)                      │
│  - 解码视频帧                                                     │
│  - 音视频同步 (pts 比较)                                          │
│  - 支持 CUDA 零拷贝路径 (cuvid → CUDA VRAM → OpenGL)             │
│  - CPU 回退路径 (软解 → CPU upload)                              │
└────────────────────────────┬──────────────────────────────────────┘
                           │
┌──────────────────────────▼──────────────────────────────────────┐
│                   XAudioThread (音频播放线程)                     │
│  - 解码音频帧                                                     │
│  - 音频重采样 (XResample)                                        │
│  - Qt AudioOutput 播放                                           │
│  - 音频时钟作为主时钟                                             │
└─────────────────────────────────────────────────────────────────┘
```

## 核心模块

| 文件 | 职责 |
|------|------|
| `XDecode.cpp/h` | 视频解码器封装，支持 CUDA 硬解和软解自动回退 |
| `XDecodeCuda.cpp/h` | CUDA 解码扩展，零拷贝路径提取 cuvid 显存指针 |
| `XVideoFrame.cpp/h` | 帧数据封装，支持 CUDA 和 CPU 两种模式 |
| `XVideoWidget.cpp/h` | Qt OpenGL 渲染，支持 CUDA-OpenGL 互操作上传 |
| `XCudaGL.h` | CUDA/OpenGL 零拷贝互操作封装 |
| `XDemux.cpp/h` | FFmpeg 解封装，读取音视频流 |
| `XResample.cpp/h` | 音频重采样，转换为 Int16 S16 |
| `XAudioPlay.cpp/h` | Qt 音频播放封装 |
| `MPMCQueue.h` | 无锁多生产者多消费者队列 |

## 编译依赖

- **Qt6** (>= 6.0) + QtOpenGLWidgets + QtMultimedia
- **FFmpeg** (>= 8.0) - avcodec, avformat, avutil, swscale, swresample
- **CUDA Toolkit** (可选) - 如需启用 CUDA 硬解

## 编译说明

### 1. 配置 FFmpeg 路径

编辑 `CMakeLists.txt` 中的路径：

```cmake
set(FFMPEG_ROOT_DIR "D:/ffmpeg8.01/ffmpeg-8.0.1-full_build-shared")
```

### 2. 编译

```bash
cd build
cmake ..
cmake --build . --config Debug
```

### 3. 运行

```bash
./Debug/xplay.exe
```

## CUDA 加速 (可选)

当前版本 **默认禁用 CUDA**，使用 CPU 软解 + OpenGL 渲染。

如需启用 CUDA 硬解，取消注释 `CMakeLists.txt` 中的：

```cmake
if(CUDA_PATH)
    message(STATUS "CUDA Toolkit found at: ${CUDA_PATH}")
    add_compile_definitions(USE_CUDA=1)
    include_directories("${CUDA_PATH}/include")
    # ...
endif()
```

### CUDA 数据流

```
cuvid 解码 → CUDA VRAM (NV12)
              ↓ 零拷贝
         OpenGL VRAM → 显示
```

## 注意事项

### 1. 线程安全

- 所有 FFmpeg 解封装/解码操作使用 `std::mutex` 保护
- `MPMCQueue` 提供无锁队列用于 packet/frame 传递
- 音视频同步使用 `std::atomic<long long>` pts

### 2. 内存管理

- **AVPacket**: 谁 `Push` 谁负责释放（`Send` 后内部释放）
- **AVFrame**: `XVideoFrame` 析构时自动 `av_frame_free`
- **CUDA 显存**: 由 FFmpeg cuvid buffer pool 管理，**不要手动释放**

### 3. 音视频同步

- **音频时钟作为主时钟**
- `XAudioThread` 通过 `ap_->GetPlayPositionMs()` 获取当前播放位置
- `XVideoThread` 比较视频 pts 与音频 pts，超过 500ms 的帧会被丢弃

### 4. Seek 行为

```cpp
Seek(pos) → 暂停 → Clear() → demux_->Seek() → 恢复播放
```

Seek 时会清空所有 packet 队列和 decode buffer。

### 5. OpenGL 纹理格式

- YUV420P (Y: width×height, U/V: width/2×height/2)
- Shader 使用 BT.601 Full Range YUV→RGB 转换

### 6. 常见问题

| 问题 | 解决方案 |
|------|----------|
| 编译错误找不到标识符 | 确认 FFmpeg 头文件路径正确 |
| 播放卡顿 | 检查 CPU/GPU 负载，降低视频分辨率测试 |
| Seek 后花屏 | 正常现象，解码器需要几帧重建 |
| CUDA 初始化失败 | 检查 CUDA Toolkit 安装，当前代码可能需要更新 API |

## 目录结构

```
SimplePlayer/
├── CMakeLists.txt          # CMake 配置
├── main.cpp                # 程序入口
├── widget.cpp/h            # UI 主窗口
├── XDecode.cpp/h           # 解码器基类
├── XDecodeCuda.cpp/h       # CUDA 解码扩展
├── XDemux.cpp/h            # 解封装
├── XDemuxThread.cpp/h      # 解封装线程
├── XVideoThread.cpp/h      # 视频解码线程
├── XVideoWidget.cpp/h      # OpenGL 渲染
├── XVideoFrame.cpp/h       # 帧数据封装
├── XCudaGL.h               # CUDA-OpenGL 互操作
├── XAudioThread.cpp/h      # 音频线程
├── XAudioPlay.cpp/h        # 音频播放
├── XResample.cpp/h         # 音频重采样
├── MPMCQueue.h             # 无锁队列
├── IVideoCall.h            # 视频回调接口
└── fix_windows.h           # Windows 兼容性修复
```
