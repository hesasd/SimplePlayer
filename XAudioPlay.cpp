#include "fix_windows.h"
#include "XAudioPlay.h"
#include <QDebug>
#include <iostream>
#include <mutex>
#include <qdebug.h>
#include <qlogging.h>
#include <QAudioSink>

XAudioPlay::XAudioPlay(){

}

XAudioPlay::~XAudioPlay() {
    Stop();
}

XAudioPlay* XAudioPlay::Get()
{
    static XAudioPlay ap;
    return &ap;
}

// Initialize device and format
bool XAudioPlay::Open(int sampleRate, int channels, QAudioFormat::SampleFormat sampleFormat)
{
    if(is_initialized_){
        Stop();
    }

    // Set audio format
    format_.setSampleRate(sampleRate);
    format_.setChannelCount(channels);
    format_.setSampleFormat(sampleFormat);

    // Check device support
    device_ = QMediaDevices::defaultAudioOutput();
    if (!device_.isFormatSupported(format_)) {
        qWarning() << "Format not supported";
        return false;
    }

    std::lock_guard<std::mutex> lk(mtx_);

    is_initialized_ = true;

    return true;
}

void XAudioPlay::InitSink()
{
     // Create QAudioSink and QIODevice in advance
    if (!audio_sink_) {
        audio_sink_ = new QAudioSink(device_, format_);
        audio_io_ = audio_sink_->start();
        if (!audio_io_) {
            qCritical() << "Cannot initialize audio device";
            Stop();
        }
    }
}

// Caller must ensure enough space before writing
bool XAudioPlay::Play(unsigned char *data, int len) {

    if (!is_initialized_) {
        qWarning() << "Not initialized, please call Init() first";
        return false;
    }

    if(!audio_sink_){
        InitSink();
    }

    if(!data || len <= 0) return false;

    std::lock_guard<std::mutex> lk(mtx_);

    // Write data through QIODevice
    if (audio_io_ && audio_sink_->state() != QAudio::StoppedState) {
        qint64 written = audio_io_->write(reinterpret_cast<const char*>(data), len);
        if (written != len) {
            qWarning() << "Failed to write all data (expected:" << len << "actual:" << written << ")";
            return false;
        }
        totalBytesSent_ += len;
    }

    return true;
}

void XAudioPlay::Stop() {
    std::lock_guard<std::mutex> lk(mtx_);

    if (audio_sink_) {
        audio_sink_->stop();

        if (audio_io_) {
            audio_io_->reset();
        }

        delete audio_sink_;
        audio_sink_ = nullptr;
        audio_io_ = nullptr;
    }

    is_initialized_ = false;
    totalBytesSent_ = 0;

    format_ = QAudioFormat();
    device_ = QAudioDevice();
}

void XAudioPlay::Pause(bool isPause)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (audio_sink_) {
        if (isPause) {
            audio_sink_->suspend();
        } else {
            audio_sink_->resume();
        }
    }
}

void XAudioPlay::SetVolume(float volume) {

    std::lock_guard<std::mutex> lk(mtx_);

    if (audio_sink_) {
        audio_sink_->setVolume(qBound(0.0f, volume, 1.0f));
    }
}

int XAudioPlay::GetState(){
    return audio_sink_ ? static_cast<int>(audio_sink_->state()) : 0;
}

int XAudioPlay::GetFree()
{
    if(!audio_io_ || !audio_sink_){
        InitSink();
    }
    return audio_sink_->bytesFree();
}

long long XAudioPlay::GetNoPlayMs() const {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!audio_sink_ || !is_initialized_) return 0;

    // 未播放字节数（缓冲中的数据量）
    int unplayed_bytes = audio_sink_->bufferSize() - audio_sink_->bytesFree();
    if (unplayed_bytes < 0) unplayed_bytes = 0;

    double bytes_per_second = static_cast<double>(format_.sampleRate())
                              * format_.channelCount()
                              * format_.bytesPerSample();
    if (bytes_per_second <= 0) return 0;

    return static_cast<long long>(unplayed_bytes / bytes_per_second * 1000);
}

long long XAudioPlay::GetPlayPtsMs() const {
    // 已发送字节数 / 每秒字节数 = 已发送秒数 * 1000
    double bytes_per_second = static_cast<double>(format_.sampleRate())
                              * format_.channelCount()
                              * format_.bytesPerSample();
    if (bytes_per_second <= 0) return 0;
    return static_cast<long long>(totalBytesSent_.load() / bytes_per_second * 1000);
}

long long XAudioPlay::GetPlayPositionMs() const {
    // 实际播放位置 = 已发送时间 - 缓冲中未播的时间
    long long played_ms = GetPlayPtsMs();
    long long buffered_ms = GetNoPlayMs();
    return played_ms - buffered_ms;
}
