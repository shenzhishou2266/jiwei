#include "audio/VoiceRecorder.h"

#include <QAudioInput>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMediaFormat>
#include <QMediaRecorder>
#include <QTimer>
#include <QUuid>
#include <QUrl>

namespace jiwei
{

VoiceRecorder::VoiceRecorder(QObject *parent)
    : QObject(parent)
{
}

void VoiceRecorder::ensureStack()
{
    // **按第一次真录音才建**（ADR-0082）：构造这一层的是时间线窗 / 快速记录窗，而它们
    // 大多数时候根本不录。QtMultimedia 的录音后端一旦建起来（插件 + 设备栈）就常驻
    // ~26MB，构造时就付等于“每个窗口为可能录一次买单”。
    if (m_recorder != nullptr) {
        return;
    }
    m_session = new QMediaCaptureSession(this);
    m_input = new QAudioInput(this);
    m_recorder = new QMediaRecorder(this);
    m_session->setAudioInput(m_input);
    m_session->setRecorder(m_recorder);

    // 生成的是**m4a（MP4 容器 + AAC）**：需求第 6 条指定这一档，随包部署的 ffmpeg 后端带 AAC
    // 编码器（实机验过：3 秒 ≈ 47KB，`--debug-voice-recording` 就是这条证据）。
    QMediaFormat format(QMediaFormat::Mpeg4Audio);
    format.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    m_recorder->setMediaFormat(format);
    m_recorder->setQuality(QMediaRecorder::HighQuality);

    connect(m_recorder, &QMediaRecorder::durationChanged, this,
            [this](qint64 milliseconds) { m_elapsedMs = milliseconds; });
    connect(m_recorder, &QMediaRecorder::recorderStateChanged, this,
            [this](QMediaRecorder::RecorderState state) { onRecorderStateChanged(int(state)); });
    connect(m_recorder, &QMediaRecorder::errorOccurred, this,
            [this](QMediaRecorder::Error error, const QString &message) {
                onRecorderError(int(error), message);
            });
}

VoiceRecorder::~VoiceRecorder()
{
    // 还在录就等收尾并删掉：数据目录里不该留下没人引用的录音（"取消不留文件"的同一件事，
    // 只是触发者是"关窗口"）。
    if (m_state != State::Idle) {
        discard();
        finishSynchronously();
    }
}

bool VoiceRecorder::start(const QString &dataPath)
{
    if (m_state != State::Idle) {
        return false; // 已经在录 / 正在收尾：这一下按空了（调用方按状态把它挡在外面）
    }
    ensureStack(); // 按这一下才开后端（ADR-0082）：上面那道早退因此不必先付后端的钱
    m_elapsedMs = 0;
    m_failureReported = false;
    m_discardWhenSettled = false;
    m_relativePath.clear();
    m_lastErrorCode = 0;
    m_lastBackendMessage.clear();

    // 1) 先问"这台机器能不能录出 m4a"：真实判定——后端不可用、或它的编码器里没有 AAC，
    //    都在这一句里被拦下，而不是录出一个坏文件。实机（Qt 6.9.3 + ffmpeg 后端）是支持的。
    QMediaFormat requested(QMediaFormat::Mpeg4Audio);
    requested.setAudioCodec(QMediaFormat::AudioCodec::AAC);
    if (!m_recorder->isAvailable() || !requested.isSupported(QMediaFormat::Encode)) {
        if (m_onFailure) {
            m_onFailure(voice_recording::failureText(voice_recording::Failure::UnsupportedFormat));
        }
        return false;
    }

    // 2) 麦克风：用**系统默认输入设备**（需求第 6 条：应用内不做设备选择界面）。这是唯一碰
    //    系统设备的一步，留了口子给探针（注入一个空设备 → 走"没有麦克风"那一档）。
    const QAudioDevice device =
        m_inputDevice ? m_inputDevice() : QMediaDevices::defaultAudioInput();
    if (device.isNull()) {
        if (m_onFailure) {
            m_onFailure(voice_recording::failureText(voice_recording::Failure::NoInputDevice));
        }
        return false;
    }
    m_input->setDevice(device);

    // 3) 落点：数据目录的 `recordings/`（自产附件的落点，核心的清理扫的就是它）
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString relativePath = voice_recording::recordingRelativePath(id);
    const QString directory = voice_recording::recordingsPath(dataPath);
    if (!QDir().mkpath(directory)) {
        if (m_onFailure) {
            m_onFailure(voice_recording::failureText(voice_recording::Failure::NotWritable, directory));
        }
        return false;
    }

    m_relativePath = relativePath;
    m_outputPath = voice_recording::recordingAbsolutePath(dataPath, id);
    m_recorder->setOutputLocation(QUrl::fromLocalFile(m_outputPath));
    setState(State::Recording);
    m_recorder->record();
    return true;
}

void VoiceRecorder::stop()
{
    if (m_state == State::Idle) {
        return;
    }
    m_discardWhenSettled = false; // "停止"是留着（若此刻正在收尾，只是把它从"要丢"改成"要留"）
    if (m_state == State::Finishing) {
        return;
    }
    setState(State::Finishing);
    if (m_recorder != nullptr) {
        m_recorder->stop();
    }
}

void VoiceRecorder::cancel()
{
    if (m_state == State::Idle) {
        return;
    }
    m_discardWhenSettled = true;
    if (m_state == State::Finishing) {
        return; // 收尾马上结束，`settle()` 会按上面那面旗子把文件删掉
    }
    setState(State::Finishing);
    if (m_recorder != nullptr) {
        m_recorder->stop();
    }
}

bool VoiceRecorder::isRecording() const
{
    return m_state != State::Idle;
}

void VoiceRecorder::onRecorderStateChanged(int state)
{
    if (m_state == State::Idle) {
        return; // 不是我们这一段（比如上一次收尾的余波）
    }
    if (state == int(QMediaRecorder::StoppedState)) {
        settle();
    }
}

void VoiceRecorder::onRecorderError(int errorCode, const QString &message)
{
    if (m_failureReported) {
        return; // 一次录音只报一次（后端可能连着来几声）
    }
    if (m_state == State::Idle) {
        // 已经收摊了才到的报错 = **上一次那一段的余波**（收尾途中的报错也会在这里被挡下，
        // 那时 `settle()` 已经按旗子把文件删掉了）。
        //
        // 挡它的理由是它有害：没有这道闸，一条迟到的旧错误会把 `m_recordingTarget` 清成"没有
        // 入口"，并对**新**那一段 `stop()` + 丢弃——用户看到的是"刚录的那段没了 + 一句关于
        // 上一次的假话"。信号本身不带"这是哪一段"，所以只能挡掉这一半（最常见的那一半）。
        return;
    }
    m_failureReported = true;
    // 后端报错时这一段就不要了（"不产生坏附件"）：旗子一插，`settle()` 会把文件删掉。
    m_discardWhenSettled = true;
    m_lastErrorCode = errorCode;
    m_lastBackendMessage = message;
    const QString text = voice_recording::failureText(
        voice_recording::failureFromRecorderError(errorCode, message), message.trimmed());
    if (m_state == State::Recording) {
        setState(State::Finishing);
        m_recorder->stop();
    }
    if (m_onFailure) {
        m_onFailure(text);
    }
    // 有些后端报完错就已经停在 StoppedState 了（那时不会再收到 stateChanged）：收摊别等它。
    if (m_recorder->recorderState() == QMediaRecorder::StoppedState) {
        settle();
    }
}

void VoiceRecorder::settle()
{
    const bool discard = m_discardWhenSettled;
    const QString relativePath = m_relativePath;
    const QString absolutePath = m_outputPath;
    m_discardWhenSettled = false;
    m_relativePath.clear();
    m_outputPath.clear();
    m_elapsedMs = 0;
    setState(State::Idle); // 先回到空闲：调用方可能在 finished 里重建那一栏（它该看到"没在录"）

    if (discard) {
        if (!absolutePath.isEmpty()) {
            QFile::remove(absolutePath); // 收尾之后才删得掉：后端刚才还占着它
        }
        return;
    }

    // 留下来的那一段：**文件真的写出来了、而且不是 0 字节**才算数（"不产生坏附件"）。
    const QFileInfo info(absolutePath);
    if (absolutePath.isEmpty() || !info.exists() || info.size() <= 0) {
        QFile::remove(absolutePath);
        if (!m_failureReported && m_onFailure) {
            m_onFailure(voice_recording::failureText(voice_recording::Failure::Unknown));
        }
        return;
    }
    if (m_onFinished) {
        m_onFinished(relativePath);
    }
}

void VoiceRecorder::discard()
{
    m_discardWhenSettled = true;
    if (m_state == State::Recording) {
        setState(State::Finishing);
        m_recorder->stop();
    }
}

void VoiceRecorder::finishSynchronously()
{
    // 只给析构用（那时外层事件循环可能已经没有了）。有上限、有退出条件——与
    // `video_thumbs::grabVideoThumbnail` 那条"同步等一小会儿"同一个手法。
    if (m_state == State::Idle) {
        return;
    }
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    const QMetaObject::Connection connection =
        connect(m_recorder, &QMediaRecorder::recorderStateChanged, &loop,
                [this, &loop](QMediaRecorder::RecorderState state) {
                    if (state == QMediaRecorder::StoppedState || m_state == State::Idle) {
                        loop.quit();
                    }
                });
    timeout.start(1500);
    loop.exec();
    disconnect(connection);
    if (m_state != State::Idle) {
        // 到点了还没收尾：至少把手上这一份收拾掉（文件此刻可能还锁着，删不掉也只能留下——
        // 它没人引用，下一次保存时的 `cleanup_unreferenced` 会清掉它）。
        settle();
    }
}

void VoiceRecorder::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    if (m_onState) {
        m_onState();
    }
}

} // namespace jiwei
