// 假采集（票 03）：给会话测试/探针一个不开麦克风的 `Capture`。
#pragma once

#include "dictation/Capture.h"

#include <QByteArray>

namespace jiwei
{
namespace dictation
{

class FakeCapture : public Capture
{
public:
    bool startResult = true;
    int starts = 0;
    int stops = 0;
    /// 背压的观察值：Session 调了几次暂停 / 恢复（C3）。
    int pauses = 0;
    int resumes = 0;

    bool start() override
    {
        ++starts;
        if (!startResult) {
            m_running = false;
            emit failed(microphone::Failure::NoInputDevice, QString());
            return false;
        }
        m_running = true;
        m_paused = false;
        emit started();
        return true;
    }

    void stop() override
    {
        ++stops;
        if (!m_running) {
            return;
        }
        m_running = false;
        m_paused = false;
        emit stopped();
    }

    /// 与真采集同一条：暂停时设备还开着（`isRunning()` 仍为真），只是不再来数据。
    void setPaused(bool paused) override
    {
        if (!m_running || m_paused == paused) {
            return;
        }
        m_paused = paused;
        ++(paused ? pauses : resumes);
    }

    bool isRunning() const override { return m_running; }
    bool paused() const { return m_paused; }

    /// 测试喂一段 16k/单声道/int16 PCM（只有"在跑且没暂停"时才交出去，与真采集同一条约束）。
    void feed(const QByteArray &pcm16)
    {
        if (m_running && !m_paused) {
            emit dataReady(pcm16);
        }
    }

    /// 模拟设备中途坏掉。
    void fail(microphone::Failure failure, const QString &detail = QString())
    {
        m_running = false;
        m_paused = false;
        emit failed(failure, detail);
    }

private:
    bool m_running = false;
    bool m_paused = false;
};

} // namespace dictation
} // namespace jiwei
