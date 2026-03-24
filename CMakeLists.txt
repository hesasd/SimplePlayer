cmake_minimum_required(VERSION 3.16)

project(xplay VERSION 0.1 LANGUAGES CXX)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt6 路径
list(APPEND CMAKE_PREFIX_PATH "C:/qt6/6.7.3/msvc2019_64/lib/cmake")

# MSVC 编译器特殊配置
if(MSVC)
    add_compile_options(/Zc:__cplusplus)
    add_compile_options(/utf-8)
    add_compile_options(/FS)  # 强制使用串行 PDB 写入，避免多进程并发写 vc143.pdb
    # 解决 GL.h / cuda_gl_interop.h 与 windows.h 的 WINGDIAPI/APIENTRY 宏冲突
    add_compile_options(/DWIN32_LEAN_AND_MEAN /DNOMINMAX /DNOGDI)
endif()

find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets OpenGLWidgets Multimedia)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets OpenGLWidgets Multimedia)

# CUDA 路径：已禁用，播放器使用 CPU 渲染
# XCudaGL.h 的 CUDA 代码（cuCtxCreate / cuGLInit / cuMemcpy2DUnmanaged 等）
# 与当前 D:/CUDA 版本不兼容，启用 CUDA 需要更新这些 API 调用。
# 如需启用，将下一行取消注释即可：
# if(CUDA_PATH)
#     message(STATUS "CUDA Toolkit found at: ${CUDA_PATH}")
#     add_compile_definitions(USE_CUDA=1)
#     include_directories("${CUDA_PATH}/include")
#     include_directories("${CUDA_PATH}/samples/common/inc")
#     if(MSVC)
#         link_directories("${CUDA_PATH}/lib/x64")
#     endif()
# endif()

set(PROJECT_SOURCES
    main.cpp
    widget.cpp
    widget.h
    MPMCQueue.h
    XDecode.cpp
    XDecode.h
    XDecodeCuda.cpp
    XDecodeCuda.h
    XDemux.cpp
    XDemux.h
    XVideoWidget.cpp
    XVideoWidget.h
    XCudaGL.h
    XResample.cpp
    XResample.h
    XAudioPlay.cpp
    XAudioPlay.h
    XAudioThread.cpp
    XAudioThread.h
    XVideoThread.cpp
    XVideoThread.h
    XVideoFrame.h
    XVideoFrame.cpp
    IVideoCall.h
    XDemuxThread.cpp
    XDemuxThread.h
    XDecodeThread.cpp
    XDecodeThread.h
)

include_directories(${PROJECT_SOURCE_DIR})

if(${QT_VERSION_MAJOR} GREATER_EQUAL 6)
    qt_add_executable(xplay
        MANUAL_FINALIZATION
        ${PROJECT_SOURCES}
    )
else()
    if(ANDROID)
        add_library(xplay SHARED
            ${PROJECT_SOURCES}
        )
    else()
        add_executable(xplay
            ${PROJECT_SOURCES}
        )
    endif()
endif()

# FFmpeg 配置
set(FFMPEG_ROOT_DIR "D:/ffmpeg8.01/ffmpeg-8.0.1-full_build-shared")
set(FFMPEG_LIB_DIR "${FFMPEG_ROOT_DIR}/lib")
set(FFMPEG_INCLUDE_DIR "${FFMPEG_ROOT_DIR}/include")
set(FFMPEG_BIN_DIR "${FFMPEG_ROOT_DIR}/bin")

target_include_directories(xplay PRIVATE ${FFMPEG_INCLUDE_DIR})

if(MSVC)
    target_link_libraries(xplay PRIVATE
        "${FFMPEG_LIB_DIR}/avcodec.lib"
        "${FFMPEG_LIB_DIR}/avformat.lib"
        "${FFMPEG_LIB_DIR}/avutil.lib"
        "${FFMPEG_LIB_DIR}/swscale.lib"
        "${FFMPEG_LIB_DIR}/swresample.lib"
    )

    # 自动复制 DLL 到输出目录
    add_custom_command(TARGET xplay POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${FFMPEG_BIN_DIR}"
            $<TARGET_FILE_DIR:xplay>
        COMMENT "Copying FFmpeg DLLs to output directory"
    )

    # 将 Qt 运行库（含 Qt6OpenGLWidgetsd.dll 等）部署到 exe 同目录，避免双击运行缺 DLL
    if(QT_VERSION_MAJOR EQUAL 6)
        set(_qt_bindir_hint "${Qt6_DIR}/../../../bin")
    else()
        set(_qt_bindir_hint "${Qt5_DIR}/../../../bin")
    endif()
    find_program(WINDEPLOYQT_EXECUTABLE
        NAMES windeployqt6 windeployqt
        HINTS "${_qt_bindir_hint}"
        DOC "Qt Windows deployment tool"
    )
    if(WINDEPLOYQT_EXECUTABLE)
        add_custom_command(TARGET xplay POST_BUILD
            COMMAND "${WINDEPLOYQT_EXECUTABLE}"
                "$<TARGET_FILE:xplay>"
            COMMENT "Deploying Qt runtime DLLs (windeployqt)"
        )
    else()
        message(WARNING "windeployqt not found; add Qt's bin directory to PATH or run windeployqt manually on xplay.exe")
    endif()
else()
    target_link_directories(xplay PRIVATE "${FFMPEG_LIB_DIR}")
    target_link_libraries(xplay PRIVATE
        avcodec
        avformat
        avutil
        swscale
        swresample
    )
endif()

target_link_libraries(xplay PRIVATE
    Qt${QT_VERSION_MAJOR}::Widgets
    Qt${QT_VERSION_MAJOR}::OpenGLWidgets
    Qt${QT_VERSION_MAJOR}::Multimedia
)

if(${QT_VERSION} VERSION_LESS 6.1.0)
    set(BUNDLE_ID_OPTION MACOSX_BUNDLE_GUI_IDENTIFIER com.example.xplay)
endif()

set_target_properties(xplay PROPERTIES
    ${BUNDLE_ID_OPTION}
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
    MACOSX_BUNDLE TRUE
    WIN32_EXECUTABLE TRUE
)

include(GNUInstallDirs)
install(TARGETS xplay
    BUNDLE DESTINATION .
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(QT_VERSION_MAJOR EQUAL 6)
    qt_finalize_executable(xplay)
endif()

if(WIN32)
    set_target_properties(xplay PROPERTIES
        WIN32_EXECUTABLE OFF
    )
endif()
