#include "dictation/DictationCapture.h"

#include "dictation/Resampler.h"

#include <QAudioSource>
#include <QIODevice>
#include <QMediaDevices>

namespace jiwei
{
namespace dictation
{

namespace
{

microphone::Failure mapAudioError(QAudio::Error error)
{
    switch (error) {
    case QAudio::NoError: return microphone::Failure::None;
    // Windows 上"打不开"最常见的是被独占；权限被拒也走这一档（后端不给更细的话）。
    case QAudio::OpenError: return microphone::Failure::DeviceInUse;
    case QAudio::IOError:
    case QAudio::UnderrunError:
    case QAudio::FatalError: return microphone::Failure::Unknown;
    }
    return microphone::Failure::Unknown;
}

} // namespace

DictationCapture::DictationCapture(QObject *parent)
    : Capture(parent)
{
}

DictationCapture::~DictationCapture()
{
    if (m_source == nullptr) {
        return;
    }
    m_source->disconnect(this);
    if (m_io != nullptr) {
        m_io->disconnect(this);
        m_io = nullptr;
    }
    m_source->stop();
    m_source->deleteLater();
    m_source = nullptr;
}

QAudioDevice DictationCapture::resolveDevice() const
{
    if (m_deviceProvider) {
        return m_deviceProvider();
    }
    return QMediaDevices::defaultAudioInput();
}

bool DictationCapture::start()
{
    if (m_source != nullptr) {
        return false;
    }

    const QAudioDevice device = resolveDevice();
    if (device.isNull()) {
        emit failed(microphone::Failure::NoInputDevice, QString());
        return false;
    }

    QAudioFormat format;
    format.setSampleRate(16000);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    if (!device.isFormatSupported(format)) {
        // 设备不认 16k：用它的首选格式采，回来再重采样。
        format = device.preferredFormat();
        format.setSampleFormat(QAudioFormat::Int16);
        if (!device.isFormatSupported(format)) {
            emit failed(microphone::Failure::UnsupportedFormat, QString());
            return false;
        }
    }
    m_rate = format.sampleRate();
    m_channels = format.channelCount();
    m_paused = false;

    m_source = new QAudioSource(device, format, this);
    connect(m_source, &QAudioSource::stateChanged, this, [this](QAudio::State state) {
        if (state != QAudio::StoppedState || m_source == nullptr) {
            return;
        }
        const QAudio::Error error = m_source->error();
        if (error == QAudio::NoError) {
            return;
        }
        stop();
        emit failed(mapAudioError(error), QString());
    });

    m_io = m_source->start();
    if (m_io == nullptr || m_source->error() != QAudio::NoError) {
        const QAudio::Error error = m_source->error();
        stop();
        emit failed(mapAudioError(error), QString());
        return false;
    }

    connect(m_io, &QIODevice::readyRead, this, [this]() {
        if (m_io == nullptr || m_paused) {
            return;
        }
        const QByteArray chunk = m_io->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        emit dataReady(resampleTo16k(chunk, m_rate, m_channels));
    });

    emit started();
    return true;
}

void DictationCapture::stop()
{
    if (m_source == nullptr) {
        return;
    }
    m_source->disconnect(this);
    if (m_io != nullptr) {
        m_io->disconnect(this);
        m_io = nullptr;
    }
    m_paused = false;
    m_source->stop();
    m_source->deleteLater();
    m_source = nullptr;
    emit stopped();
}

void DictationCapture::setPaused(bool paused)
{
    if (m_source == nullptr || m_paused == paused) {
        return;
    }
    m_paused = paused;
    if (paused) {
        m_source->suspend();
    } else {
        m_source->resume();
    }
}

} // namespace dictation
} // namespace jiwei
