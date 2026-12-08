#include "dictation/Session.h"

#include "dictation/Capture.h"
#include "dictation/MicrophoneRegistry.h"
#include "dictation/TextRules.h"

namespace jiwei
{
namespace dictation
{

DictationSession::DictationSession(DictationEngine *engine, Capture *capture, QObject *parent)
    : QObject(parent)
    , m_engine(engine)
    , m_capture(capture)
{
    if (m_capture != nullptr) {
        connect(m_capture, &Capture::dataReady, this, &DictationSession::onCaptureData);
        connect(m_capture, &Capture::failed, this, &DictationSession::onCaptureFailed);
    }
    if (m_engine != nullptr) {
        connect(m_engine, &DictationEngine::transcribed, this, &DictationSession::onTranscribed);
        connect(m_engine, &DictationEngine::transcribeFailed, this,
                &DictationSession::onTranscribeFailed);
    }
}

DictationSession::~DictationSession()
{
    // 析构第一步：出麦克风表；随后停采集、摘回调——收尾里再回调进来也不会碰一个正在拆的会话。
    releaseMic();
    if (m_capture != nullptr) {
        m_capture->disconnect(this);
        if (m_capture->isRunning()) {
            m_capture->stop();
        }
    }
    if (m_engine != nullptr) {
        m_engine->disconnect(this);
    }
}

bool DictationSession::start()
{
    if (m_state != State::Idle) {
        return false;
    }
    if (m_engine == nullptr || m_capture == nullptr) {
        m_lastFailure = QStringLiteral("听写没有接好。");
        emit failed(m_lastFailure);
        return false;
    }
    if (!microphone::Registry::instance().claim(this, microphone::OwnerKind::Dictation)) {
        m_lastFailure = QStringLiteral("另一个窗口正在录音或听写。");
        emit failed(m_lastFailure);
        return false;
    }
    m_claimedMic = true;
    m_lastFailure.clear();
    m_pendingRun = nullptr;
    // 单段上限跟着当前模型走：Qwen3 的 KV 只留得下约 20 秒（ADR-0160）。
    m_segmenter.setHardLimitMs(m_engine->maxSegmentMs());
    resetRun();
    m_runFirstSeq = m_nextSeq;

    if (!m_capture->start()) {
        // 采集已经同步报过 failed，`onCaptureFailed` 收尾了；这里不再重复。
        return false;
    }
    // 第一次按下就开始装载（票 06 的“首次按下懒加载”）：装载在 worker 上，与用户说话并行；
    // 停止时通常已经装好，不必等完整 1–2.5 秒（ADR-0093）。装失败由 transcribe 的失败档报。
    m_engine->ensureLoaded();
    setState(State::Recording);
    return true;
}

void DictationSession::stop()
{
    if (m_state != State::Recording) {
        return;
    }
    m_stopping = true;
    setCapturePaused(false); // 暂停着也要先恢复再停（真采集的 stop 不依赖它，但状态要清干净）
    m_capture->stop();
    // 停止听写即释放麦克风：识别还要跑，但麦克风已经空了（04）。
    releaseMic();

    m_submitting = true;
    for (const QByteArray &segment : m_segmenter.flush()) {
        submit(segment);
    }
    m_submitting = false;

    setState(State::Transcribing);
    if (m_outstanding == 0 && m_toSubmit.isEmpty()) {
        finishNow();
    }
}

void DictationSession::cancel()
{
    if (m_state == State::Idle) {
        return;
    }
    setCapturePaused(false);
    m_capture->stop();
    releaseMic();
    // 这一轮作废：晚到的结果序号 < 新起点，直接丢。
    m_runFirstSeq = m_nextSeq;
    m_pendingRun = nullptr;
    resetRun();
    setState(State::Idle);
    emit cancelled();
}

void DictationSession::finishThenRun(std::function<void()> run)
{
    if (!run) {
        return;
    }
    if (m_state == State::Idle) {
        run();
        return;
    }
    m_pendingRun = std::move(run);
    if (m_state == State::Recording) {
        stop();
    }
}

bool DictationSession::startWithoutCaptureForProbe()
{
    if (m_state != State::Idle) {
        return false;
    }
    m_lastFailure.clear();
    m_pendingRun = nullptr;
    if (m_engine != nullptr) {
        m_segmenter.setHardLimitMs(m_engine->maxSegmentMs());
    }
    resetRun();
    m_runFirstSeq = m_nextSeq;
    // 探针不抢麦克风、不开采集：只走"切段 → 引擎 → 文本"这一段。
    setState(State::Recording);
    return true;
}

void DictationSession::feedForProbe(const QByteArray &pcm)
{
    onCaptureData(pcm);
}

void DictationSession::onCaptureData(const QByteArray &pcm)
{
    if (m_state != State::Recording) {
        return;
    }
    for (const QByteArray &segment : m_segmenter.append(pcm)) {
        submit(segment);
    }
}

void DictationSession::onCaptureFailed(microphone::Failure failure, const QString &detail)
{
    if (m_state == State::Idle && !m_claimedMic) {
        return; // 已经收过尾了
    }
    m_lastFailure = failureText(failure, detail);
    m_pendingRun = nullptr; // 没听上就不保存
    releaseMic();
    resetRun();
    setState(State::Idle);
    emit failed(m_lastFailure);
}

void DictationSession::submit(const QByteArray &pcm)
{
    m_toSubmit.enqueue(pcm);
    m_queuedBytes += quint64(pcm.size());
    pump();

    // 引擎已经满、Session 这一段也还在队里：**暂停采集**，不再继续攒（C3）。
    // 先 pump 再判断：刚被引擎接走的那一段不该触发暂停；`stop()` 收尾时已经没有
    // 可暂停的采集了，别把状态又置回暂停。
    if (!m_capturePaused && !m_stopping && m_queuedBytes >= quint64(kMaxQueuedBytes)) {
        setCapturePaused(true);
    }
}

void DictationSession::pump()
{
    while (!m_toSubmit.isEmpty() && m_engine->canAccept()) {
        const QByteArray pcm = m_toSubmit.dequeue();
        m_queuedBytes -= quint64(pcm.size());
        const quint64 seq = m_nextSeq++;
        ++m_outstanding;
        ++m_segmentsSubmitted;
        m_engine->transcribe(seq, pcm);
    }

    // 引擎腾出一格、Session 也空了：恢复采集。暂停只该覆盖“引擎满”的那一段，
    // 不要求引擎完全空闲——否则每段都要等它排空，麦克风会一直停着。
    if (m_capturePaused && m_toSubmit.isEmpty() && m_engine->canAccept()) {
        setCapturePaused(false);
    }
}

void DictationSession::onTranscribed(quint64 seq, const QString &text)
{
    if (seq < m_runFirstSeq) {
        return; // 上一轮晚到的结果
    }
    m_texts.insert(seq, text_rules::cleanSegment(text));
    if (m_outstanding > 0) {
        --m_outstanding;
    }
    pump();
    if (m_stopping && !m_submitting && m_outstanding == 0 && m_toSubmit.isEmpty()) {
        finishNow();
    }
}

void DictationSession::onTranscribeFailed(quint64 seq, EngineFailure failure, const QString &detail)
{
    if (seq < m_runFirstSeq) {
        return;
    }
    m_hadFailure = true;
    m_failure = failure;
    m_failureDetail = detail;
    if (m_outstanding > 0) {
        --m_outstanding;
    }
    pump();
    if (m_stopping && !m_submitting && m_outstanding == 0 && m_toSubmit.isEmpty()) {
        finishNow();
    }
}

void DictationSession::finishNow()
{
    QString text;
    for (quint64 seq = m_runFirstSeq; seq < m_nextSeq; ++seq) {
        if (m_texts.contains(seq)) {
            text = text_rules::joinSegments(text, m_texts.value(seq));
        }
    }

    const bool hadFailure = m_hadFailure;
    const EngineFailure failure = m_failure;
    const QString failureDetail = m_failureDetail;
    auto run = m_pendingRun;
    m_pendingRun = nullptr;

    resetRun();
    setState(State::Idle);

    if (text.isEmpty()) {
        if (hadFailure) {
            m_lastFailure = engineFailureText(failure, failureDetail);
            emit failed(m_lastFailure);
        } else {
            emit empty();
        }
        return;
    }

    emit finished(text, hadFailure ? QStringLiteral("这一段没识别上，前面的话已经保留。")
                                   : QString());
    if (run) {
        run();
    }
}

void DictationSession::resetRun()
{
    m_segmenter.reset();
    m_toSubmit.clear();
    m_queuedBytes = 0;
    m_capturePaused = false;
    m_texts.clear();
    m_outstanding = 0;
    m_segmentsSubmitted = 0;
    m_stopping = false;
    m_submitting = false;
    m_hadFailure = false;
    m_failure = EngineFailure::None;
    m_failureDetail.clear();
}

void DictationSession::setCapturePaused(bool paused)
{
    if (m_capturePaused == paused) {
        return;
    }
    m_capturePaused = paused;
    if (m_capture != nullptr) {
        m_capture->setPaused(paused);
    }
}

void DictationSession::releaseMic()
{
    if (m_claimedMic) {
        microphone::Registry::instance().release(this);
        m_claimedMic = false;
    }
}

void DictationSession::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(state);
}

} // namespace dictation
} // namespace jiwei
