// 模型下载器（票 02 修订）：**逐文件**从 ModelScope 下，不再下 `.tar.bz2`。
//
// 为什么改：国内实测 ModelScope 约 30 MB/s、GitHub 直连约 26 KB/s；逐文件还省掉
// 解压与暂存目录。每个文件的大小与 SHA-256 是写死的已知值，下完做强校验。
//
// 形状：
//   - 临时文件在**模型目录之外**（`<root>/.download-<id>/<name>.part`），下到一半不会被
//     `inspect` 当成一个不完整的模型；
//   - 每个文件独立续传（`.part` 在就发 Range；服务器不认就从头重写）；
//   - 全部下完，**一次**流式校验（工作线程；C2）大小与哈希都对，才搬进模型目录、写
//     manifest、删临时目录；
//   - 失败时保留已完成的 `.part` 供续传，坏文件删掉。
#pragma once

#include "dictation/ModelStore.h"
#include "dictation/ModelVerify.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFutureWatcher>
#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace jiwei
{
namespace dictation
{

class ModelDownloader : public QObject
{
    Q_OBJECT

public:
    enum class Stage
    {
        Idle,
        Downloading,
        Verifying,
        Installing,
    };
    Q_ENUM(Stage)

    explicit ModelDownloader(QObject *parent = nullptr);
    ~ModelDownloader() override;

    bool isRunning() const { return m_stage != Stage::Idle; }
    Stage stage() const { return m_stage; }
    /// 本次（或最近一次）下载的模型；空闲且从没下过时是默认构造的空 spec。
    const ModelSpec &spec() const { return m_spec; }
    /// 已收字节 / 总字节（设置页重建后靠它把进度条接着画出来）。
    qint64 received() const { return m_received; }
    qint64 total() const { return m_totalBytes; }

    /// 开始下载。已在跑时什么都不做。
    void start(const ModelPaths &paths, const ModelSpec &spec, const QString &mirror);
    /// 取消：丢掉所有 `.part` 与临时目录，回到空闲。
    void cancel();

signals:
    void progress(qint64 received, qint64 total);
    void stageChanged(jiwei::dictation::ModelDownloader::Stage stage);
    void finished();
    void failed(const QString &message);
    void cancelled();

private:
    /// 进度信号的合并间隔：一个几百 MB 的下载会收到几千块，设置页不该跟着重画几千次。
    static constexpr int kProgressIntervalMs = 100;

    void beginNextFile();
    void onMetaDataChanged();
    void onReadyRead();
    void onReplyFinished();
    /// 下载全部完成：把 `.part` 交给工作线程做**唯一一遍**校验（C2）。
    void startVerification();
    void handleVerified(quint64 generation, const VerifyResult &result);
    /// 校验通过之后才搬文件、写 manifest、发 `finished`。
    void installVerified();
    void reportProgressIfDue();
    /// 取消在飞的校验（最多等当前 1 MB 块），并让晚到的 finished 作废。
    void stopVerification();

    void setStage(Stage stage);
    void fail(const QString &message);
    void cleanup(bool removeParts);
    void abortNetwork();

    QNetworkAccessManager *m_network = nullptr;
    QNetworkReply *m_reply = nullptr;
    QFile m_file;

    ModelPaths m_paths;
    ModelSpec m_spec;
    QString m_mirror;
    QString m_downloadDir;
    QString m_currentPart;

    int m_fileIndex = 0;
    qint64 m_completedBytes = 0;
    qint64 m_totalBytes = 0;
    qint64 m_currentReceived = 0;
    qint64 m_received = 0;

    QElapsedTimer m_progressClock;
    qint64 m_lastProgressMs = -1;

    // 每一个校验任务自带一个 watcher：取消后马上再开一轮时，晚到的 finished 不会去读
    // 新一轮的 future（那会阻塞 UI 线程）。改成一个长期成员就复现不了这个保证。
    QFutureWatcher<VerifyResult> *m_verify = nullptr;
    std::shared_ptr<std::atomic_bool> m_verifyCancel;
    quint64 m_verifyGeneration = 0;

    bool m_resumeRequested = false;
    bool m_cancelling = false;
    bool m_failed = false;
    Stage m_stage = Stage::Idle;
};

} // namespace dictation
} // namespace jiwei
