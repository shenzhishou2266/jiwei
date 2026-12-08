#include "dictation/Engine.h"

#include <QMetaObject>
#include <QThread>
#include <QTimer>

namespace jiwei
{
namespace dictation
{

QString engineFailureName(EngineFailure failure)
{
    switch (failure) {
    case EngineFailure::None: return QStringLiteral("none");
    case EngineFailure::ModelMissing: return QStringLiteral("model_missing");
    case EngineFailure::ModelCorrupt: return QStringLiteral("model_corrupt");
    case EngineFailure::LoadFailed: return QStringLiteral("load_failed");
    case EngineFailure::InferenceFailed: return QStringLiteral("inference_failed");
    case EngineFailure::OutOfMemory: return QStringLiteral("out_of_memory");
    }
    return QStringLiteral("none");
}

QString engineFailureText(EngineFailure failure, const QString &detail)
{
    switch (failure) {
    case EngineFailure::ModelMissing:
        return QStringLiteral("语音模型还没下载好。");
    case EngineFailure::ModelCorrupt:
        return QStringLiteral("语音模型文件损坏了，需要重新下载。");
    case EngineFailure::LoadFailed:
        return QStringLiteral("语音模型没能加载，稍后再试。");
    case EngineFailure::OutOfMemory:
        return QStringLiteral("内存不够，语音模型没能加载。");
    case EngineFailure::InferenceFailed:
        return detail.isEmpty() ? QStringLiteral("这一段没识别上。")
                                : QStringLiteral("这一段没识别上。（%1）").arg(detail);
    case EngineFailure::None:
        break;
    }
    return QString();
}

namespace
{

EngineFailure failureForModelState(ModelState state)
{
    return state == ModelState::Missing ? EngineFailure::ModelMissing : EngineFailure::ModelCorrupt;
}

} // namespace

/// worker：真正拥有 recognizer 的那一侧。所有方法都只在 worker 线程里跑。
class EngineWorker : public QObject
{
    Q_OBJECT

public:
    EngineWorker(RecognizerFactory factory, ModelPaths paths, ModelSpec spec, ModelState state)
        : m_factory(std::move(factory))
        , m_paths(std::move(paths))
        , m_spec(std::move(spec))
        , m_state(state)
    {
    }

public slots:
    void load()
    {
        QString detail;
        EngineFailure failure = EngineFailure::None;
        if (ensureLoaded(&detail, &failure)) {
            emit loaded();
        } else {
            emit loadFailed(failure, detail);
        }
    }

    void transcribe(quint64 seq, QByteArray pcm)
    {
        QString detail;
        EngineFailure failure = EngineFailure::None;
        if (!ensureLoaded(&detail, &failure)) {
            emit transcribeFailed(seq, failure, detail);
            return;
        }
        QString text;
        QString error;
        if (!m_recognizer->transcribe(pcm, &text, &error)) {
            emit transcribeFailed(seq, EngineFailure::InferenceFailed, error);
            return;
        }
        emit transcribed(seq, text);
    }

    void unload()
    {
        if (m_recognizer) {
            m_recognizer->unload();
            m_recognizer.reset();
        }
        m_loaded = false;
        emit unloaded();
    }

    /// 换模型：更新 worker 的 spec/路径/状态；**id 变了且装着旧的**才卸。
    /// 同 id 的重新下载/状态变化不打断已经装在内存里的那一份。
    void setModel(jiwei::dictation::ModelPaths paths, jiwei::dictation::ModelSpec spec,
                  jiwei::dictation::ModelState state)
    {
        const bool differentModel = (spec.id != m_spec.id);
        m_paths = std::move(paths);
        m_spec = std::move(spec);
        m_state = state;
        if (differentModel && m_recognizer) {
            m_recognizer->unload();
            m_recognizer.reset();
            m_loaded = false;
            emit unloaded();
        }
    }

signals:
    void loaded();
    void loadFailed(jiwei::dictation::EngineFailure failure, const QString &detail);
    void transcribed(quint64 seq, const QString &text);
    void transcribeFailed(quint64 seq, jiwei::dictation::EngineFailure failure, const QString &detail);
    void unloaded();

private:
    bool ensureLoaded(QString *detail, EngineFailure *failure)
    {
        if (m_loaded) {
            return true;
        }
        if (m_state != ModelState::Ready) {
            *failure = failureForModelState(m_state);
            *detail = QStringLiteral("模型未就绪");
            return false;
        }
        if (!m_factory) {
            *failure = EngineFailure::LoadFailed;
            *detail = QStringLiteral("没有识别后端");
            return false;
        }
        auto recognizer = m_factory ? m_factory(m_spec) : nullptr;
        if (!recognizer) {
            *failure = EngineFailure::LoadFailed;
            *detail = QStringLiteral("识别后端创建失败");
            return false;
        }
        QString error;
        if (!recognizer->load(m_spec, m_paths, &error)) {
            *failure = EngineFailure::LoadFailed;
            *detail = error;
            return false;
        }
        m_recognizer = std::move(recognizer);
        m_loaded = true;
        return true;
    }

    RecognizerFactory m_factory;
    ModelPaths m_paths;
    ModelSpec m_spec;
    ModelState m_state = ModelState::Missing;
    std::unique_ptr<Recognizer> m_recognizer;
    bool m_loaded = false;
};

DictationEngine::DictationEngine(RecognizerFactory factory, QObject *parent)
    : QObject(parent)
    , m_factory(std::move(factory))
{
    qRegisterMetaType<EngineFailure>("jiwei::dictation::EngineFailure");
    qRegisterMetaType<ModelState>("jiwei::dictation::ModelState");
    qRegisterMetaType<ModelPaths>("jiwei::dictation::ModelPaths");
    qRegisterMetaType<ModelSpec>("jiwei::dictation::ModelSpec");

    // worker 线程**第一次真的装载 / 提交时才建**（ensureWorker）：只开了时间线、一次听写
    // 都没按的进程不该为它常驻一条线程（与 ADR-0082 的“按使用装载”同一取向）。
    m_idle = new QTimer(this);
    m_idle->setSingleShot(true);
    m_idle->setInterval(m_idleTimeoutMs);
    connect(m_idle, &QTimer::timeout, this, &DictationEngine::unload);
}

DictationEngine::~DictationEngine()
{
    if (m_idle != nullptr) {
        m_idle->stop();
    }
    if (m_thread == nullptr) {
        return;
    }
    m_thread->quit();
    if (!m_thread->wait(2000)) {
        // 推理不可中断；退出最多等 2 秒，等不到就随进程结束（票 06）。
        m_thread->terminate();
        m_thread->wait();
    }
}

void DictationEngine::setModel(const ModelPaths &paths, const ModelSpec &spec, ModelState state)
{
    m_paths = paths;
    m_spec = spec;
    m_modelState = state;
    m_modelReason.clear();
    if (state != ModelState::Ready) {
        QString reason;
        inspect(paths, spec, false, &reason);
        m_modelReason = reason;
    }
    // worker 已经建出来时，把新 spec/路径/状态也交给它（换 id 会卸掉旧 recognizer）。
    // 没建时不用管：`ensureWorker()` 会用当前字段构造。
    if (m_worker != nullptr) {
        emit requestSetModel(m_paths, m_spec, m_modelState);
    }
}

void DictationEngine::setIdleTimeout(int milliseconds)
{
    m_idleTimeoutMs = milliseconds;
    if (m_idle == nullptr) {
        return;
    }
    if (milliseconds <= 0) {
        m_idle->stop();
    } else {
        m_idle->setInterval(milliseconds);
    }
}

void DictationEngine::retain()
{
    ++m_retained;
}

void DictationEngine::release()
{
    if (m_retained <= 0) {
        return;
    }
    --m_retained;
    if (m_retained == 0) {
        // 最后一个听写窗口关了：不必等 90 秒空闲表，模型现在就还回去。
        unload();
    }
}

void DictationEngine::ensureWorker()
{
    if (m_worker != nullptr) {
        return;
    }
    if (m_thread == nullptr) {
        m_thread = new QThread(this);
        m_thread->setObjectName(QStringLiteral("jiweiDictationEngine"));
        m_thread->start();
    }
    auto *worker = new EngineWorker(m_factory, m_paths, m_spec, m_modelState);
    m_worker = worker;
    worker->moveToThread(m_thread);

    connect(m_thread, &QThread::finished, worker, &QObject::deleteLater);
    connect(this, &DictationEngine::requestLoad, worker, &EngineWorker::load);
    connect(this, &DictationEngine::requestTranscribe, worker, &EngineWorker::transcribe);
    connect(this, &DictationEngine::requestUnload, worker, &EngineWorker::unload);
    connect(this, &DictationEngine::requestSetModel, worker, &EngineWorker::setModel);
    connect(worker, &EngineWorker::loaded, this, &DictationEngine::onLoaded);
    connect(worker, &EngineWorker::loadFailed, this, &DictationEngine::onLoadFailed);
    connect(worker, &EngineWorker::transcribed, this, &DictationEngine::onTranscribed);
    connect(worker, &EngineWorker::transcribeFailed, this, &DictationEngine::onTranscribeFailed);
    connect(worker, &EngineWorker::unloaded, this, &DictationEngine::onUnloaded);
}

void DictationEngine::ensureLoaded()
{
    if (m_loaded) {
        emit loaded();
        return;
    }
    if (m_modelState != ModelState::Ready) {
        emit loadFailed(failureForModelState(m_modelState), m_modelReason);
        return;
    }
    ensureWorker();
    emit requestLoad();
}

void DictationEngine::transcribe(quint64 seq, const QByteArray &pcm16)
{
    if (!canAccept()) {
        emit transcribeFailed(seq, EngineFailure::InferenceFailed,
                              QStringLiteral("队列已满（%1 段）").arg(kMaxQueued));
        return;
    }
    if (m_modelState != ModelState::Ready) {
        emit transcribeFailed(seq, failureForModelState(m_modelState), m_modelReason);
        return;
    }
    ++m_pending;
    ensureWorker();
    armIdleTimer();
    emit requestTranscribe(seq, pcm16);
}

void DictationEngine::unload()
{
    if (m_idle != nullptr) {
        m_idle->stop();
    }
    if (m_worker != nullptr) {
        emit requestUnload();
    }
}

void DictationEngine::onLoaded()
{
    m_loaded = true;
    armIdleTimer();
    emit loaded();
}

void DictationEngine::onLoadFailed(EngineFailure failure, const QString &detail)
{
    m_loaded = false;
    emit loadFailed(failure, detail);
}

void DictationEngine::onTranscribed(quint64 seq, const QString &text)
{
    if (m_pending > 0) {
        --m_pending;
    }
    armIdleTimer();
    emit transcribed(seq, text);
}

void DictationEngine::onTranscribeFailed(quint64 seq, EngineFailure failure, const QString &detail)
{
    if (m_pending > 0) {
        --m_pending;
    }
    armIdleTimer();
    emit transcribeFailed(seq, failure, detail);
}

void DictationEngine::onUnloaded()
{
    m_loaded = false;
    if (m_idle != nullptr) {
        m_idle->stop();
    }
    emit unloaded();
}

void DictationEngine::armIdleTimer()
{
    if (m_idle == nullptr) {
        return;
    }
    if (m_idleTimeoutMs > 0 && m_loaded) {
        m_idle->start(m_idleTimeoutMs);
    } else {
        m_idle->stop();
    }
}

} // namespace dictation
} // namespace jiwei

#include "Engine.moc"
