// 采集的接口（票 03/04）：会话只认识 start/stop/setPaused 与这四个信号，不认识 QAudioSource。
//
// 真实现是 `DictationCapture`（QtMultimedia）；测试与探针用 `FakeCapture`。
// 于是"开始/停止/失败/来数据"这条状态机不必开真麦克风就能钉住。
#pragma once

#include "dictation/Microphone.h"

#include <QByteArray>
#include <QObject>

namespace jiwei
{
namespace dictation
{

class Capture : public QObject
{
    Q_OBJECT

public:
    explicit Capture(QObject *parent = nullptr)
        : QObject(parent)
    {
    }
    ~Capture() override = default;

    virtual bool start() = 0;
    virtual void stop() = 0;
    /// 暂停 / 恢复取数（C3 的背压）：暂停时**仍占着麦克风**（`isRunning()` 仍为真），
    /// 只是不再有新的 `dataReady`。真实现是 `QAudioSource::suspend/resume`；假实现只记状态。
    virtual void setPaused(bool paused) = 0;
    virtual bool isRunning() const = 0;

signals:
    void started();
    void stopped();
    /// 已经转成 16 kHz / 单声道 / int16 的一段 PCM。
    void dataReady(const QByteArray &pcm16);
    void failed(jiwei::microphone::Failure failure, const QString &detail);
};

} // namespace dictation
} // namespace jiwei
