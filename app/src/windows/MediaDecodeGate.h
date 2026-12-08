// **唯一一个媒体解码名额**（决定票 07 第 2 条）：播放与抽帧共用同一台解码器。
//
// 进程里同时最多一个媒体解码器：`MediaPlayback` 在"已装视频源且未停止"期间占着名额
// （Playing 与 Paused 都算），抽帧线程在开始一次解码前先拿名额——播放期间新请求**等待**，
// 停播 / 清 source 后自动继续。抽帧的请求表本来就在 UI 线程，等待发生在抽帧线程上，
// 所以 UI 线程永远不会因为这里阻塞。
//
// **已在跑的抽帧不打断**：播放开始只把 `playing` 立起来，不去等抽帧（07 允许一次最多 3 秒的
// 短暂重叠）；抽帧下一次 `acquireThumbnail()` 才会等。
//
// 语音播放不占名额（它没有视频解码器）；只有视频源占用。判定只在这一处，不散到两个控件里。
#pragma once

#include <QElapsedTimer>
#include <QMutex>
#include <QMutexLocker>
#include <QWaitCondition>

#include <functional>

namespace jiwei
{
namespace media_playback
{

class MediaDecodeGate
{
public:
    MediaDecodeGate() = default;
    MediaDecodeGate(const MediaDecodeGate &) = delete;
    MediaDecodeGate &operator=(const MediaDecodeGate &) = delete;

    /// 播放侧：视频源装上时置 true，停播 / 清 source / 出错时置 false。
    /// 只改标志并唤醒等待者，**不等**抽帧（见文件头的"已在跑的不打断"）。
    void setPlaybackActive(bool active)
    {
        QMutexLocker locker(&m_mutex);
        m_playbackActive = active;
        if (!active) {
            m_wait.wakeAll();
        }
    }

    bool playbackActive() const
    {
        QMutexLocker locker(&m_mutex);
        return m_playbackActive;
    }

    /// 抽帧侧：视频在播时阻塞，直到它停下。**只在抽帧线程上调用**。
    ///
    /// `cancelled` 是抽帧请求的取消谓词（可为空）：等待期间定期醒来问一次——窗口/loader
    /// 析构时线程因此不会永远卡在名额上（ADR-0101：关板不等线程，也不留一条卡死的线程）。
    /// 返回 false = 等待中已被取消，不必再解码。
    bool acquireThumbnail(const std::function<bool()> &cancelled = {})
    {
        QMutexLocker locker(&m_mutex);
        if (cancelled && cancelled()) {
            return false;
        }
        if (!m_playbackActive) {
            return true;
        }
        ++m_waiting;
        ++m_waitCount;
        QElapsedTimer waited;
        waited.start();
        bool proceed = true;
        while (m_playbackActive) {
            m_wait.wait(&m_mutex, 200);
            if (cancelled && cancelled()) {
                proceed = false;
                break;
            }
        }
        --m_waiting;
        m_waitMicros += waited.nsecsElapsed() / 1000;
        return proceed;
    }

    void releaseThumbnail() { }

    /// 此刻等在名额上的抽帧请求数（探针用：播放期间它应当大于 0）。
    int waitingThumbnails() const
    {
        QMutexLocker locker(&m_mutex);
        return m_waiting;
    }

    /// 探针（票 07）：从上次 `resetStats()` 起，有多少次抽帧真的在名额上等过，
    /// 一共等了多久。播放期间的请求都该落在这一对数上（`thumbsDecodedDuringPlay` 为 0）。
    int waitCount() const
    {
        QMutexLocker locker(&m_mutex);
        return m_waitCount;
    }

    qint64 waitMicros() const
    {
        QMutexLocker locker(&m_mutex);
        return m_waitMicros;
    }

    double waitMillis() const
    {
        QMutexLocker locker(&m_mutex);
        return double(m_waitMicros) / 1000.0;
    }

    void resetStats()
    {
        QMutexLocker locker(&m_mutex);
        m_waitCount = 0;
        m_waitMicros = 0;
    }

private:
    mutable QMutex m_mutex;
    QWaitCondition m_wait;
    bool m_playbackActive = false;
    int m_waiting = 0;
    int m_waitCount = 0;
    qint64 m_waitMicros = 0;
};

} // namespace media_playback
} // namespace jiwei
