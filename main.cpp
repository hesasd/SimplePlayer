#include "fix_windows.h"
#include "XAudioThread.h"
#include "XDecode.h"
#include "XDemux.h"
#include "XDemuxThread.h"
#include "XVideoThread.h"
#include "XVideoWidget.h"
#include "widget.h"

#include <QApplication>
#include <iostream>
#include <qdebug.h>
#include <QThread>
#include <qlogging.h>
#include "XResample.h"
#include "XAudioPlay.h"

extern "C"{
    #include <libavutil/frame.h>
    #include <libavcodec/packet.h>
    #include <libavutil/log.h>
}

// FFmpeg log callback - redirect FFmpeg logs to Qt
static void FFmpegLogCallback(void *avcl, int level, const char *fmt, va_list vl)
{
    if (level > av_log_get_level()) return;
    if (level < 0) level = AV_LOG_WARNING;

    char buf[1024];
    vsnprintf(buf, sizeof(buf), fmt, vl);

    QString str = QString::fromUtf8(buf).trimmed();
    if (str.isEmpty()) return;

    switch (level) {
        case AV_LOG_PANIC:
        case AV_LOG_FATAL:
        case AV_LOG_ERROR:
            qDebug() << "[FFmpeg Error]" << str;
            break;
        case AV_LOG_WARNING:
            qDebug() << "[FFmpeg Warning]" << str;
            break;
        default:
            qDebug() << "[FFmpeg]" << str;
            break;
    }
}

// Windows console UTF-8 support initialization
#ifdef _WIN32
#include <windows.h>
static void InitConsoleUTF8() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
}
#else
static void InitConsoleUTF8() {}
#endif

int main(int argc, char *argv[])
{
    // Initialize console UTF-8 support
    InitConsoleUTF8();

    // Set FFmpeg log callback
    av_log_set_callback(FFmpegLogCallback);
    av_log_set_level(AV_LOG_INFO);

    QApplication a(argc, argv);
    Widget w;
    w.show();

    return a.exec();
}
