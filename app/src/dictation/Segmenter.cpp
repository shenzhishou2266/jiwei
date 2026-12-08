#include "dictation/Segmenter.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace jiwei
{
namespace dictation
{

namespace
{

constexpr int kFrameBytes = Segmenter::kFrameMs * 32; // 50ms @ 16k/int16
constexpr int kHistoryFrames = 10000 / Segmenter::kFrameMs;

int peakOf(const QByteArray &pcm)
{
    const int count = pcm.size() / 2;
    int peak = 0;
    for (int i = 0; i < count; ++i) {
        qint16 sample = 0;
        std::memcpy(&sample, pcm.constData() + i * 2, sizeof(qint16));
        peak = std::max(peak, std::abs(static_cast<int>(sample)));
    }
    return peak;
}

} // namespace

void Segmenter::setHardLimitMs(int milliseconds)
{
    // 软上限之后才可能切；硬上限不能比它小，也不能超过 30 秒的采集背压口径。
    if (milliseconds < kSoftLimitMs) {
        milliseconds = kSoftLimitMs;
    }
    if (milliseconds > kHardLimitMs) {
        milliseconds = kHardLimitMs;
    }
    m_hardLimitMs = milliseconds;
}

void Segmenter::reset()
{
    m_pending.clear();
    m_frame.clear();
    m_peaks.clear();
    m_quietRunMs = 0;
    m_hasSpeech = false;
}

QList<QByteArray> Segmenter::append(const QByteArray &pcm)
{
    QList<QByteArray> out;
    m_frame.append(pcm);
    while (m_frame.size() >= kFrameBytes) {
        const QByteArray frame = m_frame.left(kFrameBytes);
        m_frame.remove(0, kFrameBytes);
        processFrame(frame, out);
    }
    return out;
}

QList<QByteArray> Segmenter::flush()
{
    QList<QByteArray> out;
    if (!m_frame.isEmpty()) {
        const QByteArray frame = m_frame;
        m_frame.clear();
        processFrame(frame, out);
    }
    if (m_hasSpeech && !m_pending.isEmpty()) {
        out.append(std::move(m_pending)); // 整段交出去，不再复制一遍（C3）
    }
    reset();
    return out;
}

void Segmenter::processFrame(const QByteArray &frame, QList<QByteArray> &out)
{
    const int peak = peakOf(frame);
    m_peaks.enqueue(peak);
    while (m_peaks.size() > kHistoryFrames) {
        m_peaks.dequeue();
    }
    const int noiseFloor = *std::min_element(m_peaks.cbegin(), m_peaks.cend());
    // 安静 = 绝对够轻，且不高于噪声底的两倍（风扇/增益拉高时不会把停顿吞掉）。
    const bool quiet = peak < kSilencePeak && peak <= noiseFloor * 2;

    if (peak >= kSilencePeak) {
        m_hasSpeech = true;
    }
    m_quietRunMs = quiet ? (m_quietRunMs + kFrameMs) : 0;

    m_pending.append(frame);
    const int durationMs = pendingMs();
    if ((durationMs >= kSoftLimitMs && m_quietRunMs >= kPauseMs) || durationMs >= m_hardLimitMs) {
        cut(out);
    }
}

void Segmenter::cut(QList<QByteArray> &out)
{
    if (m_hasSpeech && !m_pending.isEmpty()) {
        // 整段交出去，不再复制一遍（C3）：移动之后 `m_pending` 是空的，下一段重新长。
        out.append(std::move(m_pending));
    }
    m_pending.clear();
    m_peaks.clear();
    m_quietRunMs = 0;
    m_hasSpeech = false;
}

} // namespace dictation
} // namespace jiwei
