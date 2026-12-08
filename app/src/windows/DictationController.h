// 一个窗口的**听写编排**（C4）：采集 + 会话 + 目标/锚点/插入 + 提示回调 + 按钮状态。
//
// 两个窗口此前各写一份“开始/停止/取锚点/插入/提示/按钮状态”，差异只在提示落点。这里把
// 那一段收成一个 module：
//   - 目标就是 QTextEdit（两个窗口的输入都是 TimelineTextEdit 子类）；
//   - 提示怎么画由窗口给的回调决定（时间线窗有输入面板/编辑卡两处，快速窗只有一处）；
//   - 按钮的摆放仍归窗口；这里只回答“这个输入框现在该是哪个状态”。
//
// 它**不认识窗口**，也不认识按钮控件；`DictationButton::State` 是它与调用方的共同词表。
// 探针也有正式入口（`startWithoutCaptureForProbe` / `feedForProbe` + `finished` 信号），
// 走的是与生产同一条插入路径。
#pragma once

#include "controls/DictationButton.h"
#include "dictation/DictationCapture.h"
#include "dictation/ModelStore.h"
#include "dictation/Session.h"

#include <QObject>
#include <QPointer>
#include <QTextCursor>
#include <QTextEdit>

#include <functional>

namespace jiwei
{

class DictationController : public QObject
{
    Q_OBJECT

public:
    /// 提示往哪画：由窗口在 `start` 时给出，结果回来时仍在同一个落点。
    using HintSink = std::function<void(const QString &)>;
    /// 模型状态来源：生产是 `Service::modelState()`（每次看盘），测试注入 Ready。
    using ModelStateProvider = std::function<dictation::ModelState()>;

    DictationController(dictation::DictationEngine *engine, ModelStateProvider modelState,
                        QObject *parent = nullptr);
    ~DictationController() override;

    /// 开始。目标为空 / 已忙 / 模型没就绪 → false（模型那句走 hint）。采集合规由 Session 管。
    bool start(QTextEdit *edit, HintSink hint);
    /// 停止并等结果：锚点取**这一刻**的光标；目标已销毁则取消（没有落点）。
    void stop();
    /// 取消：丢掉采集与已识别的字，回到空闲。
    void cancel();

    bool isBusy() const { return m_session.isBusy(); }
    bool isBusyFor(const QTextEdit *edit) const;
    bool isRecording() const;
    bool isTranscribing() const;
    dictation::DictationSession::State state() const { return m_session.state(); }

    /// 这个输入框现在该显示哪个按钮状态；`reason` 是不可用时的提示。
    DictationButton::State stateFor(const QTextEdit *edit, QString *reason = nullptr) const;
    /// 当前落点（结果回来前可能被销毁；用 QPointer 判空）。
    QTextEdit *target() const { return m_target.data(); }

    /// 点保存但还在听写：先停、等文字落完再跑。失败/空结果不跑。
    void finishThenRun(std::function<void()> run);

    // ---- 探针（不开麦克风）----
    bool startWithoutCaptureForProbe(QTextEdit *edit, HintSink hint);
    void feedForProbe(const QByteArray &pcm);
    QString lastFailure() const { return m_session.lastFailure(); }
    int segmentsSubmitted() const { return m_session.segmentsSubmitted(); }

signals:
    void stateChanged();
    /// 文字已经落进目标（或目标已变、没落上）；探针据此读输入框。
    void finished(const QString &text, const QString &warning);
    void empty();
    void failed(const QString &message);
    void cancelled();

private:
    void onFinished(const QString &text, const QString &warning);
    void onEmpty();
    void onFailed(const QString &message);
    void onCancelled();
    void clearTarget();
    void showHint(const QString &text);

    dictation::DictationCapture m_capture;
    dictation::DictationSession m_session;
    QPointer<QTextEdit> m_target;
    QTextCursor m_anchor;
    HintSink m_hint;
    ModelStateProvider m_modelState;
};

} // namespace jiwei
