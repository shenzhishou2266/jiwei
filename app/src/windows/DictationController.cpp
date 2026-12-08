#include "windows/DictationController.h"

#include "dictation/MicrophoneRegistry.h"
#include "dictation/TextRules.h"

#include <QTextDocument>

namespace jiwei
{

DictationController::DictationController(dictation::DictationEngine *engine,
                                         ModelStateProvider modelState, QObject *parent)
    : QObject(parent)
    , m_session(engine, &m_capture)
    , m_modelState(std::move(modelState))
{
    connect(&m_session, &dictation::DictationSession::stateChanged, this,
            [this](dictation::DictationSession::State) { emit stateChanged(); });
    connect(&m_session, &dictation::DictationSession::finished, this,
            &DictationController::onFinished);
    connect(&m_session, &dictation::DictationSession::empty, this,
            &DictationController::onEmpty);
    connect(&m_session, &dictation::DictationSession::failed, this,
            &DictationController::onFailed);
    connect(&m_session, &dictation::DictationSession::cancelled, this,
            &DictationController::onCancelled);
    // 别的窗口抢/放麦克风时，本窗的按钮状态也要变（与从前两个窗口各连一次同一条广播）。
    connect(&microphone::Registry::instance(), &microphone::Registry::ownerChanged, this,
            [this]() { emit stateChanged(); });
}

DictationController::~DictationController()
{
    // Session 的析构会 release 麦克风、停采集；这里是值成员，顺序由声明决定。
}

bool DictationController::start(QTextEdit *edit, HintSink hint)
{
    if (edit == nullptr || m_session.state() != dictation::DictationSession::State::Idle) {
        return false;
    }
    if (m_modelState && m_modelState() != dictation::ModelState::Ready) {
        if (hint) {
            hint(QStringLiteral("语音模型还没下载好。"));
        }
        return false;
    }
    m_target = edit;
    m_hint = std::move(hint);
    if (!m_session.start()) {
        // Session 已经同步走过 failed（hint 用了这一刻的 target/hint），这里只清状态。
        clearTarget();
        return false;
    }
    return true;
}

void DictationController::stop()
{
    if (m_session.state() != dictation::DictationSession::State::Recording) {
        return;
    }
    if (m_target.isNull()) {
        // 没有落点了：与其让会话一直“录音中”，不如取消（与边界“上下文变了”同一处理）。
        m_session.cancel();
        clearTarget();
        return;
    }
    m_anchor = m_target->textCursor();
    m_session.stop();
}

void DictationController::cancel()
{
    m_session.cancel();
    clearTarget();
}

bool DictationController::isBusyFor(const QTextEdit *edit) const
{
    return m_session.isBusy() && m_target.data() == edit;
}

bool DictationController::isRecording() const
{
    return m_session.state() == dictation::DictationSession::State::Recording;
}

bool DictationController::isTranscribing() const
{
    return m_session.state() == dictation::DictationSession::State::Transcribing;
}

DictationButton::State DictationController::stateFor(const QTextEdit *edit,
                                                     QString *reason) const
{
    if (m_modelState && m_modelState() != dictation::ModelState::Ready) {
        if (reason != nullptr) {
            *reason = QStringLiteral("语音模型还没下载好。");
        }
        return DictationButton::State::Unavailable;
    }
    const auto state = m_session.state();
    if (state == dictation::DictationSession::State::Recording && m_target.data() == edit) {
        return DictationButton::State::Recording;
    }
    if (state == dictation::DictationSession::State::Transcribing && m_target.data() == edit) {
        return DictationButton::State::Transcribing;
    }
    if (m_session.isBusy()) {
        if (reason != nullptr) {
            *reason = QStringLiteral("正在听写…");
        }
        return DictationButton::State::Unavailable;
    }
    const void *owner = microphone::Registry::instance().owner();
    if (owner != nullptr && owner != &m_session) {
        if (reason != nullptr) {
            *reason = QStringLiteral("另一个窗口正在录音或听写。");
        }
        return DictationButton::State::Unavailable;
    }
    return DictationButton::State::Idle;
}

void DictationController::finishThenRun(std::function<void()> run)
{
    // 与 `stop()` 同一件事：锚点取**这一刻**的光标（保存触发的停止也走这里）。
    if (m_session.state() == dictation::DictationSession::State::Recording
        && !m_target.isNull()) {
        m_anchor = m_target->textCursor();
    }
    m_session.finishThenRun(std::move(run));
}

bool DictationController::startWithoutCaptureForProbe(QTextEdit *edit, HintSink hint)
{
    if (edit == nullptr || m_session.state() != dictation::DictationSession::State::Idle) {
        return false;
    }
    // 探针不预检模型：真缺模型时由 Session/Engine 的失败档报出来（报告里要看 modelState）。
    m_target = edit;
    m_hint = std::move(hint);
    if (!m_session.startWithoutCaptureForProbe()) {
        clearTarget();
        return false;
    }
    return true;
}

void DictationController::feedForProbe(const QByteArray &pcm)
{
    m_session.feedForProbe(pcm);
}

void DictationController::onFinished(const QString &text, const QString &warning)
{
    QTextEdit *edit = m_target.data();
    if (edit != nullptr) {
        QTextCursor cursor = m_anchor;
        if (cursor.isNull() || cursor.document() != edit->document()) {
            showHint(QStringLiteral("听写结果没有落上（输入框已经变了）。"));
        } else {
            const bool hadSelection = cursor.hasSelection();
            cursor.beginEditBlock();
            if (hadSelection) {
                cursor.removeSelectedText();
            }
            QString insertion = text;
            if (!hadSelection) {
                const int pos = cursor.position();
                QTextDocument *doc = edit->document();
                const QChar before = pos > 0 ? doc->characterAt(pos - 1) : QChar();
                const QChar after = pos < doc->characterCount() - 1 ? doc->characterAt(pos) : QChar();
                insertion = dictation::text_rules::insertionFor(QString(before), text,
                                                               QString(after));
            }
            cursor.insertText(insertion);
            cursor.endEditBlock();
            edit->setTextCursor(cursor);
            edit->setFocus();
            if (!warning.isEmpty()) {
                showHint(warning);
            }
        }
    }
    clearTarget();
    emit finished(text, warning);
}

void DictationController::onEmpty()
{
    if (!m_target.isNull()) {
        showHint(QStringLiteral("没听清，再说一次。"));
    }
    clearTarget();
    emit empty();
}

void DictationController::onFailed(const QString &message)
{
    if (!m_target.isNull()) {
        showHint(message);
    }
    clearTarget();
    emit failed(message);
}

void DictationController::onCancelled()
{
    clearTarget();
    emit cancelled();
}

void DictationController::clearTarget()
{
    m_target = nullptr;
    m_anchor = QTextCursor();
    m_hint = {};
}

void DictationController::showHint(const QString &text)
{
    if (m_hint) {
        m_hint(text);
    }
}

} // namespace jiwei
