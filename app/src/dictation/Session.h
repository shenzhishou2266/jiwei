// 一个窗口的**听写这件事**（票 03）：采集 + 切段 + 引擎 + 文本规则 + 麦克风登记处。
//
// 为什么是窗口级：时间线可以开好几个窗口，而"现在是谁在听写"必须只有一个出处；
// 行内编辑卡会被整批重建，状态住在卡片里就会丢（与录音会话同一条理由）。
//
// 它**不认识输入框**：只把"可以落的那段文字"通过 `finished(text, warning)` 交出去；
// 锚点、选区、撤销、输入法组词都由窗口那一侧做（票 03 的交互）。
#pragma once

#include "dictation/Engine.h"
#include "dictation/Microphone.h"
#include "dictation/Segmenter.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QQueue>
#include <QString>

#include <functional>

namespace jiwei
{
namespace dictation
{

class Capture;

class DictationSession : public QObject
{
    Q_OBJECT

public:
    enum class State
    {
        Idle,
        Recording,
        Transcribing,
    };
    Q_ENUM(State)

    /// 引擎跟不上时，Session 最多再留**一段**（字节；C3）。到线就暂停采集，
    /// 引擎腾出一格再恢复——听写内存因此不再随说话时长增长。
    static constexpr int kMaxQueuedBytes = Segmenter::kMaxSegmentBytes;

    DictationSession(DictationEngine *engine, Capture *capture, QObject *parent = nullptr);
    ~DictationSession() override;

    State state() const { return m_state; }
    bool isBusy() const { return m_state != State::Idle; }
    /// 这一轮提交了几段（探针读）。
    int segmentsSubmitted() const { return m_segmentsSubmitted; }
    /// 最近一次失败的那句话（探针读；界面上也真的给过）。
    QString lastFailure() const { return m_lastFailure; }

    /// 开始。已忙 / 另一个麦克风持有者 → false，并给一句话。
    bool start();
    /// 停止并等结果：麦克风当场释放，识别继续；结果由 `finished`/`empty`/`failed` 交回。
    void stop();
    /// 取消：丢掉采集与已识别的字，回到空闲（晚到的结果按 run 起点丢掉）。
    void cancel();
    /// 点保存时：忙就等文字落完再跑；空闲就直接跑。失败/空结果不跑。
    void finishThenRun(std::function<void()> run);

    /// 探针：**不开麦克风**，直接把一段 16k PCM 喂进会话（真模型/假引擎都能用）。
    bool startWithoutCaptureForProbe();
    void feedForProbe(const QByteArray &pcm);

signals:
    void stateChanged(jiwei::dictation::DictationSession::State state);
    /// 文字准备好了。`warning` 非空 = 中途有段没识别上，前面的话已经保留。
    void finished(const QString &text, const QString &warning);
    /// 一个字都没有（没听清 / 全静音）。
    void empty();
    /// 没有文字可落（采集或引擎失败，且没有前半段）。
    void failed(const QString &message);
    void cancelled();

private:
    void onCaptureData(const QByteArray &pcm);
    void onCaptureFailed(jiwei::microphone::Failure failure, const QString &detail);
    void submit(const QByteArray &pcm);
    void pump();
    void onTranscribed(quint64 seq, const QString &text);
    void onTranscribeFailed(quint64 seq, EngineFailure failure, const QString &detail);
    void finishNow();
    void resetRun();
    void releaseMic();
    void setState(State state);
    /// 背压：暂停 / 恢复采集（`FakeCapture` 与真采集都只记状态或 suspend/resume）。
    void setCapturePaused(bool paused);

    DictationEngine *m_engine = nullptr;
    Capture *m_capture = nullptr;

    State m_state = State::Idle;
    Segmenter m_segmenter;
    QQueue<QByteArray> m_toSubmit;
    QHash<quint64, QString> m_texts;
    /// `m_toSubmit` 里还压着多少字节（C3 的上界；提交 / 出队 / reset 时维护）。
    quint64 m_queuedBytes = 0;
    bool m_capturePaused = false;

    quint64 m_nextSeq = 0;
    quint64 m_runFirstSeq = 0;
    int m_outstanding = 0;
    int m_segmentsSubmitted = 0;

    bool m_stopping = false;
    bool m_submitting = false;
    bool m_hadFailure = false;
    EngineFailure m_failure = EngineFailure::None;
    QString m_failureDetail;
    QString m_lastFailure;
    bool m_claimedMic = false;

    std::function<void()> m_pendingRun;
};

} // namespace dictation
} // namespace jiwei
