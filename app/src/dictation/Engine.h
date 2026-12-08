// 语音听写的推理接缝（票 06）：应用级引擎 + 一个 worker 线程 + 可注入的识别后端。
//
// 这一层只做"把一段 PCM 变成文字"这件事的**编排**，不认识 Qt 控件、不认识麦克风：
//
//   - **应用级单实例**：时间线可以开好几个窗口，模型只该装一份；
//   - **一个 worker 线程**：装载、推理、卸载都在它上面，UI 线程只发请求；
//   - **单段串行**：同一时刻只有一次推理；提交带序号，结果按序号回；
//   - **有界队列**（4 段）：调用方先问 `canAccept()`；真塞满了就明确失败，不静默丢；
//   - **懒加载 / 空闲卸载**：第一次用时才装载，空闲 5 分钟卸载（计时可注入，测试用）。
//
// 真后端（sherpa-onnx）实现 `Recognizer`；测试与探针用 `FakeRecognizer`。
// 于是"线程、顺序、队列、装载/卸载、失败"都不必装几百 MB 模型就能钉住。
#pragma once

#include "dictation/ModelStore.h"

#include <QByteArray>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

class QThread;
class QTimer;

namespace jiwei
{
namespace dictation
{

enum class EngineFailure
{
    None,
    ModelMissing,
    ModelCorrupt,
    LoadFailed,
    InferenceFailed,
    OutOfMemory,
};

QString engineFailureName(EngineFailure failure);
/// 失败时给用户看的那句话（唯一一份字面量；07 的表）。
QString engineFailureText(EngineFailure failure, const QString &detail = QString());

/// 识别后端。真后端在 worker 线程里被创建、装载、调用、卸载。
/// `load` 拿到 `ModelSpec` 是为了按 family/role 组配置；`paths` 只回答“文件在哪”。
class Recognizer
{
public:
    virtual ~Recognizer() = default;
    virtual bool load(const ModelSpec &spec, const ModelPaths &paths, QString *error) = 0;
    virtual bool transcribe(const QByteArray &pcm16, QString *text, QString *error) = 0;
    virtual void unload() = 0;
};

/// 工厂拿到当前模型：换族/换运行时是这里的一支，而不是识别器里认识所有模型。
using RecognizerFactory = std::function<std::unique_ptr<Recognizer>(const ModelSpec &)>;

class EngineWorker;

class DictationEngine : public QObject
{
    Q_OBJECT

public:
    /// 队列上限（段）。调用方在提交前问 `canAccept()`，满了先暂停采集。
    static constexpr int kMaxQueued = 4;

    /// 空闲多久卸载（毫秒）：最后一次识别之后 90 秒；窗口租约全部释放时**立刻**卸载，
    /// 不等这张表（ADR-0093）。0 = 不自动卸（测试用）。
    static constexpr int kDefaultIdleTimeoutMs = 90 * 1000;

    explicit DictationEngine(RecognizerFactory factory, QObject *parent = nullptr);
    ~DictationEngine() override;

    /// 模型在哪、是什么状态。状态不是 Ready 时 `ensureLoaded()` 直接报缺/坏，不碰 worker。
    void setModel(const ModelPaths &paths, const ModelSpec &spec, ModelState state);
    /// 当前模型的单段硬上限（毫秒；Qwen3 是 20 秒，其余 30 秒）。Session 开录前读它。
    int maxSegmentMs() const { return m_spec.maxSegmentMs; }
    /// 空闲多久卸载（毫秒；0 = 不自动卸）。默认 90 秒；测试注入小值。
    void setIdleTimeout(int milliseconds);

    /// 一个听写入口（窗口）的生命周期租约：窗口构造时 retain，析构时 release。
    /// 最后一个 release **立刻**卸载模型（不等空闲表）。计数只该在 UI 线程改。
    void retain();
    void release();
    int retained() const { return m_retained; }

    bool isLoaded() const { return m_loaded; }
    /// 已提交、还没回结果的段数（含正在推理的那一段）。
    int queuedSegments() const { return m_pending; }
    bool canAccept() const { return m_pending < kMaxQueued; }

public slots:
    void ensureLoaded();
    /// 提交一段。`seq` 由调用方给，结果按它回；队列满时立刻 `transcribeFailed`。
    void transcribe(quint64 seq, const QByteArray &pcm16);
    void unload();

signals:
    void loaded();
    void loadFailed(jiwei::dictation::EngineFailure failure, const QString &detail);
    void transcribed(quint64 seq, const QString &text);
    void transcribeFailed(quint64 seq, jiwei::dictation::EngineFailure failure,
                          const QString &detail);
    void unloaded();

    // 内部：UI 线程 → worker 线程。
    void requestLoad();
    void requestTranscribe(quint64 seq, const QByteArray &pcm16);
    void requestUnload();
    /// 换模型（C1）：worker 收到新 spec/路径/状态；id 变了就卸掉旧 recognizer。
    void requestSetModel(jiwei::dictation::ModelPaths paths, jiwei::dictation::ModelSpec spec,
                         jiwei::dictation::ModelState state);

private:
    void ensureWorker();
    void onLoaded();
    void onLoadFailed(EngineFailure failure, const QString &detail);
    void onTranscribed(quint64 seq, const QString &text);
    void onTranscribeFailed(quint64 seq, EngineFailure failure, const QString &detail);
    void onUnloaded();
    void armIdleTimer();

    RecognizerFactory m_factory;
    QThread *m_thread = nullptr;
    EngineWorker *m_worker = nullptr;
    QTimer *m_idle = nullptr;

    ModelPaths m_paths;
    ModelSpec m_spec;
    ModelState m_modelState = ModelState::Missing;
    QString m_modelReason;
    int m_idleTimeoutMs = kDefaultIdleTimeoutMs;

    bool m_loaded = false;
    int m_pending = 0;
    int m_retained = 0;
};

} // namespace dictation
} // namespace jiwei

Q_DECLARE_METATYPE(jiwei::dictation::EngineFailure)
