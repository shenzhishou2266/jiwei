#include "dictation/Resampler.h"

#include <QVector>

#include <cmath>
#include <cstring>

namespace jiwei
{
namespace dictation
{

namespace
{

qint16 sampleAt(const QByteArray &pcm, int frame, int channel, int channels)
{
    const int index = (frame * channels + channel) * 2;
    qint16 value = 0;
    std::memcpy(&value, pcm.constData() + index, sizeof(qint16));
    return value;
}

void appendSample(QByteArray &out, float value)
{
    const int rounded = static_cast<int>(std::lround(value));
    const qint16 clamped = static_cast<qint16>(qBound(-32768, rounded, 32767));
    const char *bytes = reinterpret_cast<const char *>(&clamped);
    out.append(bytes, sizeof(qint16));
}

} // namespace

QByteArray resampleTo16k(const QByteArray &pcm, int inputRate, int channels)
{
    if (pcm.isEmpty() || inputRate <= 0 || channels <= 0) {
        return QByteArray();
    }
    const int frameBytes = 2 * channels;
    const int frames = pcm.size() / frameBytes;
    if (frames <= 0) {
        return QByteArray();
    }

    // 已经是目标格式：原样交出去，不做无意义的拷贝/取整。
    if (inputRate == 16000 && channels == 1) {
        return pcm.left(frames * frameBytes);
    }

    QVector<float> mono;
    mono.reserve(frames);
    for (int frame = 0; frame < frames; ++frame) {
        int sum = 0;
        for (int channel = 0; channel < channels; ++channel) {
            sum += sampleAt(pcm, frame, channel, channels);
        }
        mono.append(static_cast<float>(sum) / static_cast<float>(channels));
    }

    if (inputRate == 16000) {
        QByteArray out;
        out.reserve(frames * 2);
        for (float value : mono) {
            appendSample(out, value);
        }
        return out;
    }

    const int outFrames =
        qMax(1, static_cast<int>(std::lround(frames * 16000.0 / static_cast<double>(inputRate))));
    QByteArray out;
    out.reserve(outFrames * 2);
    for (int i = 0; i < outFrames; ++i) {
        const double source = i * static_cast<double>(inputRate) / 16000.0;
        const int left = static_cast<int>(source);
        const int right = qMin(left + 1, frames - 1);
        const float fraction = static_cast<float>(source - left);
        const float value = mono.at(left) * (1.0F - fraction) + mono.at(right) * fraction;
        appendSample(out, value);
    }
    return out;
}

} // namespace dictation
} // namespace jiwei
