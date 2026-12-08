// 听写的采集（票 04）：QAudioSource 直接拿 PCM，转成 16k/单声道/int16，**不落盘**。
//
// 懒加载：第一次 `start()` 才建音频栈（ADR-0082）；`stop()` 立刻释放设备（麦克风指示灯灭）。
// 设备可注入（探针注入空设备走"没有麦克风"那一档）；"用哪个麦克风"默认是系统默认输入。
#pragma once

#include "dictation/Capture.h"
#include "dictation/Microphone.h"

#include <QAudioDevice>
#include <QAudioFormat>
#include <QByteArray>
#include <QObject>

#include <functional>

class QAudioSource;
class QIODevice;

namespace jiwei
{
namespace dictation
{

class DictationCapture : public Capture
{
    Q_OBJECT

public:
    /// "用哪个麦克风"：默认系统默认输入设备；探针/测试把它换成空设备走失败那一档。
    using DeviceProvider = std::function<QAudioDevice()>;

    explicit DictationCapture(QObject *parent = nullptr);
    ~DictationCapture() override;

    void setDeviceProvider(DeviceProvider provider) { m_deviceProvider = std::move(provider); }

    /// 开始采集。没有设备 / 格式不支持 / 打不开 → `failed` 并返回 false。
    bool start() override;
    /// 停止并释放设备。没在跑时什么都不做。
    void stop() override;
    /// 背压：暂停 / 恢复 `QAudioSource`（设备还开着，麦克风仍被占用）。
    void setPaused(bool paused) override;
    bool isRunning() const override { return m_source != nullptr; }

private:
    QAudioDevice resolveDevice() const;

    DeviceProvider m_deviceProvider;
    QAudioSource *m_source = nullptr;
    QIODevice *m_io = nullptr;
    int m_rate = 16000;
    int m_channels = 1;
    bool m_paused = false;
};

} // namespace dictation
} // namespace jiwei
