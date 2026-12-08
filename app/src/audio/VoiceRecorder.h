// 应用内录音（票 09 / 需求第 6 条）：把**系统默认麦克风**录进数据目录 `recordings/` 下的
// m4a（AAC）。
//
// 三件事只有这一处实现（时间线窗的两个入口与探针都调它）：
//
//   1. **开始**：`<数据目录>/recordings/<uuid>.m4a`。没有麦克风 / 后端不支持 m4a / 目录建不出来
//      → **同步**报失败（用户不必等）；设备被占用、权限被拒、目录写不进去这些只有后端知道 →
//      异步（`errorOccurred`）报失败，并把那一小段已经写出去的文件**丢掉**（"不产生坏附件"）。
//   2. **停止**：必须等后端把文件**收尾**（`StoppedState`）之后才把相对路径交回去。实测
//      `stop()` 那一瞬间文件只有 44 字节（头部占位）**而且删不掉**（后端还占着它），几毫秒后
//      才是完整的 m4a——不等就直接把路径挂成附件，用户点开就是"文件坏了"。
//   3. **取消**：丢掉文件。同样是收尾之后才删得掉（理由同上），所以取消是"立刻回到空闲、文件
//      稍后真的没了"，而不是"当场 remove 一下就以为删了"（那样在文件被占用时会静默留下孤儿）。
//
// **失败的那句话**由纯口径 `voice_recording::failureText` 给（探针与端到端脚本读同一份），
// 这一层只负责把 Qt 的报错号端过去。真麦克风与真编码器不进单元测试（规格明写），所以
// "用哪个麦克风"这一步留了一个**可注入**的口子：探针注入一个空设备，于是"没有麦克风"那一档
// 在真机上也能走到（与 `data/SoundSources` 注入 `fileExists` 同一条做法）。
#pragma once

#include "windows/VoiceRecording.h"

#include <QAudioDevice>
#include <QObject>
#include <QString>

#include <functional>

class QAudioInput;
class QMediaCaptureSession;
class QMediaRecorder;

namespace jiwei
{

class VoiceRecorder : public QObject
{
public:
    /// 录不成时的一句话（已经按 `voice_recording::Failure` 归过档）。
    using FailureHandler = std::function<void(const QString &message)>;
    /// 录完了：相对路径（`recordings/<id>.m4a`）。**空串 = 没录成**（后端没写出文件 / 0 字节）。
    using FinishedHandler = std::function<void(const QString &relativePath)>;
    /// 状态变了（开始录 / 收尾完成）→ 调用方刷新那一栏的呈现。
    using StateHandler = std::function<void()>;
    /// "用哪个麦克风"：默认是系统默认输入设备（生产路径）。探针把它换成别的，用来走失败那一档。
    using InputDeviceProvider = std::function<QAudioDevice()>;

    explicit VoiceRecorder(QObject *parent = nullptr);
    /// 析构时若还在录（用户关了窗口）：等收尾、把文件删掉——数据目录里不留没人引用的录音。
    ~VoiceRecorder() override;

    void setFailureHandler(FailureHandler handler) { m_onFailure = std::move(handler); }
    void setFinishedHandler(FinishedHandler handler) { m_onFinished = std::move(handler); }
    void setStateHandler(StateHandler handler) { m_onState = std::move(handler); }
    void setInputDeviceProvider(InputDeviceProvider provider) { m_inputDevice = std::move(provider); }

    /// 开始录一段（`dataPath` = 数据目录）。已在录 / 正在收尾时不重复开（返回 false，
    /// 也不报失败：那不是用户的错，只是那一下按空了）。
    bool start(const QString &dataPath);
    /// 停止并**保留**文件：收尾之后用 `finished(相对路径)` 交回。
    void stop();
    /// 取消：收尾之后**删掉**文件，`finished` 不触发。
    void cancel();

    /// 录着（含正在收尾的那几毫秒）。
    bool isRecording() const;
    /// 后端报的已录时长（毫秒）。它才是"这段音频有多长"的真相（不是我们自己掐的表）。
    qint64 elapsedMs() const { return m_elapsedMs; }
    /// 这一段录音在条目里的相对路径（取消之后为空）。失败时也是空。
    QString relativePath() const { return m_relativePath; }

    /// 后端最后一次报错的号与原文（**给探针看**）：失败路径第一版不写单测（规格明写），
    /// 靠探针在真机上验——而"哪一档失败"要与后端真报的东西对得上，报告里就得有这两样。
    int lastErrorCode() const { return m_lastErrorCode; }
    QString lastBackendMessage() const { return m_lastBackendMessage; }

    /// 录音后端（`QMediaCaptureSession` / `QAudioInput` / `QMediaRecorder`）**建出来了没有**。
    ///
    /// 构造时是 false；第一次 `start()` 才建（ADR-0082：窗口不该为“可能录一次”常驻
    /// ~26MB 的音频后端）。探针与单测读它证明“没按录音就不开后端”。
    bool backendLoaded() const { return m_recorder != nullptr; }

private:
    enum class State
    {
        Idle,
        Recording,
        Finishing, // 已经 stop() 了，等后端收尾（文件此刻还锁着）
    };

    void onRecorderStateChanged(int state);
    void onRecorderError(int errorCode, const QString &message);
    /// 建起录音后端（`QMediaCaptureSession` / `QAudioInput` / `QMediaRecorder`）。
    ///
    /// **只在第一次 `start()` 时调**（ADR-0082）：窗口构造时不该为“可能录一次”常驻
    /// ~26MB 的 QtMultimedia 后端与设备栈。幂等。
    void ensureStack();
    /// 收尾结束之后的收摊：留着就交回路径、要丢就删文件，然后回到空闲。
    void settle();
    /// 把当前这一段丢掉（取消 / 后端报错 / 析构）：文件删掉、路径清空。
    void discard();
    /// 同步收尾：跑一个有上限的局部事件循环等 `StoppedState`（只给析构用——那时没有外层循环）。
    void finishSynchronously();
    void setState(State state);

    QMediaCaptureSession *m_session = nullptr;
    QAudioInput *m_input = nullptr;
    QMediaRecorder *m_recorder = nullptr;

    State m_state = State::Idle;
    QString m_relativePath; // 这一段录音的相对路径（`recordings/<id>.m4a`）
    /// 这一段录音**交给后端写**的绝对位置（开始那一刻定下来）：收尾时按它删文件 / 核大小，
    /// 不必再各处拼一次"数据目录 + '/' + 相对路径"。
    QString m_outputPath;
    qint64 m_elapsedMs = 0;
    /// 后端最后一次报错的号与原文（探针读；见 `lastErrorCode`）。
    int m_lastErrorCode = 0;
    QString m_lastBackendMessage;
    /// 收尾之后要不要把文件删掉（取消 / 报错 / 析构）。
    bool m_discardWhenSettled = false;
    bool m_failureReported = false; // 一次录音只报一次失败（errorOccurred 可能连着来几声）

    FailureHandler m_onFailure;
    FinishedHandler m_onFinished;
    StateHandler m_onState;
    InputDeviceProvider m_inputDevice;
};

} // namespace jiwei
