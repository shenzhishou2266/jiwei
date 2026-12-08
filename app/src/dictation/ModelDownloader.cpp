#include "dictation/ModelDownloader.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QtConcurrent/QtConcurrentRun>

namespace jiwei
{
namespace dictation
{

ModelDownloader::ModelDownloader(QObject *parent)
    : QObject(parent)
{
}

ModelDownloader::~ModelDownloader()
{
    m_cancelling = true;
    abortNetwork();
    stopVerification();
    cleanup(true);
}

void ModelDownloader::start(const ModelPaths &paths, const ModelSpec &spec, const QString &mirror)
{
    if (isRunning()) {
        return;
    }

    m_paths = paths;
    m_spec = spec;
    m_mirror = mirror;
    m_downloadDir = downloadDir(paths, spec);
    m_currentPart.clear();
    m_fileIndex = 0;
    m_completedBytes = 0;
    m_currentReceived = 0;
    m_received = 0;
    m_totalBytes = 0;
    m_cancelling = false;
    m_failed = false;
    ++m_verifyGeneration;
    m_verifyCancel.reset();
    m_progressClock.start();
    m_lastProgressMs = -1;

    for (const ModelFile &file : spec.files) {
        m_totalBytes += file.bytes;
    }

    if (!QDir().mkpath(paths.root)) {
        fail(QStringLiteral("模型目录建不出来：%1").arg(paths.root));
        return;
    }
    if (!QDir().mkpath(m_downloadDir)) {
        fail(QStringLiteral("下载目录建不出来：%1").arg(m_downloadDir));
        return;
    }
    if (m_network == nullptr) {
        m_network = new QNetworkAccessManager(this);
    }

    beginNextFile();
}

void ModelDownloader::beginNextFile()
{
    if (m_fileIndex >= m_spec.files.size()) {
        startVerification();
        return;
    }

    const ModelFile &file = m_spec.files.at(m_fileIndex);
    m_currentPart = downloadPartPath(m_paths, m_spec, file);
    // 文件名可以带子目录（Qwen3 的 `tokenizer/…`）：临时目录里的父目录也先建出来。
    if (!QDir().mkpath(QFileInfo(m_currentPart).absolutePath())) {
        fail(QStringLiteral("下载目录建不出来：%1")
                 .arg(QFileInfo(m_currentPart).absolutePath()));
        return;
    }
    qint64 existing = QFileInfo(m_currentPart).size();

    // 已经下完的文件：跳过下载，校验阶段再验哈希。
    if (file.bytes > 0 && existing == file.bytes) {
        m_completedBytes += file.bytes;
        ++m_fileIndex;
        beginNextFile();
        return;
    }
    if (existing > file.bytes && file.bytes > 0) {
        QFile::remove(m_currentPart); // 比预期还大：坏了，重下
        existing = 0;
    }

    m_currentReceived = existing;
    m_received = m_completedBytes + existing;
    m_resumeRequested = existing > 0;
    m_file.setFileName(m_currentPart);
    const QIODevice::OpenMode mode =
        QIODevice::WriteOnly | (m_resumeRequested ? QIODevice::Append : QIODevice::Truncate);
    if (!m_file.open(mode)) {
        fail(QStringLiteral("下载文件写不进去：%1").arg(m_file.errorString()));
        return;
    }

    QNetworkRequest request{QUrl(resolveFileUrl(m_spec, file, m_mirror))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("jiwei/0.1"));
    if (m_resumeRequested) {
        request.setRawHeader("Range", "bytes=" + QByteArray::number(existing) + "-");
    }

    setStage(Stage::Downloading);
    m_reply = m_network->get(request);
    connect(m_reply, &QNetworkReply::metaDataChanged, this, &ModelDownloader::onMetaDataChanged);
    connect(m_reply, &QNetworkReply::readyRead, this, &ModelDownloader::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &ModelDownloader::onReplyFinished);
}

void ModelDownloader::onMetaDataChanged()
{
    if (m_reply == nullptr || !m_resumeRequested) {
        return;
    }
    const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 200) {
        return;
    }
    // 服务器不认 Range：把半截丢掉，从头写。
    m_file.close();
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        abortNetwork();
        fail(QStringLiteral("下载文件写不进去：%1").arg(m_file.errorString()));
        return;
    }
    m_currentReceived = 0;
    m_received = m_completedBytes;
    m_resumeRequested = false;
}

void ModelDownloader::onReadyRead()
{
    if (m_reply == nullptr) {
        return;
    }
    const QByteArray chunk = m_reply->readAll();
    if (chunk.isEmpty()) {
        return;
    }
    if (m_file.write(chunk) != chunk.size()) {
        abortNetwork();
        fail(QStringLiteral("写模型文件失败：%1").arg(m_file.errorString()));
        return;
    }
    m_currentReceived += chunk.size();
    m_received = m_completedBytes + m_currentReceived;
    reportProgressIfDue();
}

void ModelDownloader::onReplyFinished()
{
    QNetworkReply *reply = m_reply;
    if (reply == nullptr) {
        return;
    }
    m_reply = nullptr;
    const auto error = reply->error();
    const QString errorText = reply->errorString();
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    reply->deleteLater();
    m_file.close();

    if (m_cancelling) {
        cleanup(true);
        setStage(Stage::Idle);
        emit cancelled();
        return;
    }

    if (error != QNetworkReply::NoError) {
        // 4xx 是"这个地址没有"，留着半截没用；网络抖动/5xx 留着，下次续传。
        const bool keepPart = status == 0 || status >= 500;
        if (!keepPart) {
            QFile::remove(m_currentPart);
        }
        fail(QStringLiteral("模型下载失败：%1").arg(errorText));
        return;
    }
    if (status != 200 && status != 206) {
        QFile::remove(m_currentPart);
        fail(QStringLiteral("模型下载失败：服务器返回 HTTP %1").arg(status));
        return;
    }

    const ModelFile &file = m_spec.files.at(m_fileIndex);
    const qint64 size = QFileInfo(m_currentPart).size();
    if (file.bytes > 0 && size != file.bytes) {
        QFile::remove(m_currentPart);
        fail(QStringLiteral("模型文件不完整：%1（%2 / %3 字节）").arg(file.name).arg(size).arg(file.bytes));
        return;
    }

    // 哈希不在这里算：全部下完后由工作线程做**唯一一遍**（C2）。这里只留便宜的大小检查，
    // 大小不对当场失败，不必等最后一遍。
    m_completedBytes += file.bytes;
    ++m_fileIndex;
    beginNextFile();
}

void ModelDownloader::startVerification()
{
    QVector<VerifyTarget> targets;
    targets.reserve(m_spec.files.size());
    for (const ModelFile &file : m_spec.files) {
        targets.append(VerifyTarget{file.name, downloadPartPath(m_paths, m_spec, file), file.bytes,
                                    file.sha256});
    }

    m_verifyCancel = std::make_shared<std::atomic_bool>(false);
    const std::shared_ptr<std::atomic_bool> cancel = m_verifyCancel;
    const quint64 generation = ++m_verifyGeneration; // 这一轮的结果才作数；`cancel()` 会把它推进

    // 每个任务一个 watcher：`m_verify` 换人之后，上一轮的 finished 只会清掉自己，
    // 不会去读新一轮的 future。
    auto *watcher = new QFutureWatcher<VerifyResult>(this);
    m_verify = watcher;
    connect(watcher, &QFutureWatcher<VerifyResult>::finished, this,
            [this, watcher, generation]() {
                if (watcher != m_verify) {
                    watcher->deleteLater();
                    return;
                }
                const VerifyResult result = watcher->result();
                m_verify = nullptr;
                watcher->deleteLater();
                handleVerified(generation, result);
            });
    // 先挂上任务再发 stageChanged：订阅者在信号里调 `cancel()` 时，看到的是一个真的在跑的
    // 校验（否则取消会落在“还没开始”的缝里，任务随后照样启动）。
    watcher->setFuture(QtConcurrent::run([targets, cancel]() {
        return verifyFiles(targets, cancel.get());
    }));
    setStage(Stage::Verifying);
}

void ModelDownloader::handleVerified(quint64 generation, const VerifyResult &result)
{
    m_verifyCancel.reset();

    // 取消 / 已经开了新一轮：这一份晚到的结果直接丢（它描述的是上一轮的文件与临时目录）。
    if (m_cancelling || result.cancelled || generation != m_verifyGeneration) {
        return;
    }
    if (!result.ok()) {
        // 与改前同一条收尾：坏的那个 `.part` 删掉，其余留着供续传。
        for (const VerifyFileResult &file : result.files) {
            if (!file.ok && !file.path.isEmpty()) {
                QFile::remove(file.path);
            }
        }
        fail(result.firstError().isEmpty() ? QStringLiteral("模型文件校验失败")
                                           : result.firstError());
        return;
    }

    installVerified();
}

void ModelDownloader::installVerified()
{
    setStage(Stage::Installing);
    if (!QDir().mkpath(m_paths.dir)) {
        fail(QStringLiteral("模型目录建不出来：%1").arg(m_paths.dir));
        return;
    }

    for (const ModelFile &file : m_spec.files) {
        const QString part = downloadPartPath(m_paths, m_spec, file);
        const QString destination = m_paths.file(file.name);
        // `tokenizer/…` 这类带子目录的文件：目标的父目录也要先建出来。
        if (!QDir().mkpath(QFileInfo(destination).absolutePath())) {
            fail(QStringLiteral("模型目录建不出来：%1")
                     .arg(QFileInfo(destination).absolutePath()));
            return;
        }
        QFile::remove(destination);
        if (!QFile::rename(part, destination)) {
            if (!QFile::copy(part, destination)) {
                fail(QStringLiteral("模型文件搬不进模型目录：%1").arg(file.name));
                return;
            }
            QFile::remove(part);
        }
    }

    const QString source = m_mirror.trimmed().isEmpty() ? m_spec.sourceBaseUrl : m_mirror;
    const Manifest manifest = manifestFromSpec(m_spec, source);
    QString manifestError;
    if (!writeManifest(m_paths.manifest, manifest, &manifestError)) {
        fail(QStringLiteral("模型清单写不出来：%1").arg(manifestError));
        return;
    }

    cleanup(true);
    setStage(Stage::Idle);
    emit finished();
}

void ModelDownloader::reportProgressIfDue()
{
    const qint64 now = m_progressClock.isValid() ? m_progressClock.elapsed() : 0;
    const bool complete = m_totalBytes > 0 && m_received >= m_totalBytes;
    if (!complete && m_lastProgressMs >= 0 && now - m_lastProgressMs < kProgressIntervalMs) {
        return;
    }
    m_lastProgressMs = now;
    emit progress(m_received, m_totalBytes);
}

void ModelDownloader::stopVerification()
{
    ++m_verifyGeneration; // 让晚到的 finished 作废
    if (m_verify != nullptr) {
        QFutureWatcher<VerifyResult> *watcher = m_verify;
        m_verify = nullptr; // 先摘掉：晚到的 lambda 看到“不是我”只清自己
        if (!watcher->isFinished()) {
            if (m_verifyCancel) {
                m_verifyCancel->store(true);
            }
            // 最多等当前 1 MB 块（毫秒级）：不让工作线程继续读一个马上要被删掉的 `.part`。
            // 用 `isFinished` 而不是 `isRunning`：排队还没开跑的那一段也要等它看见取消标志。
            watcher->waitForFinished();
        }
        watcher->deleteLater();
    }
    m_verifyCancel.reset();
}

void ModelDownloader::cancel()
{
    if (!isRunning()) {
        return;
    }
    m_cancelling = true;
    abortNetwork();
    stopVerification();
    cleanup(true);
    setStage(Stage::Idle);
    emit cancelled();
}

void ModelDownloader::setStage(Stage stage)
{
    if (m_stage == stage) {
        return;
    }
    m_stage = stage;
    emit stageChanged(stage);
}

void ModelDownloader::fail(const QString &message)
{
    if (m_failed) {
        return;
    }
    m_failed = true;
    setStage(Stage::Idle);
    emit failed(message);
}

void ModelDownloader::cleanup(bool removeParts)
{
    if (m_file.isOpen()) {
        m_file.close();
    }
    if (removeParts && !m_downloadDir.isEmpty()) {
        QDir(m_downloadDir).removeRecursively();
    }
}

void ModelDownloader::abortNetwork()
{
    if (m_reply == nullptr) {
        return;
    }
    m_reply->disconnect(this);
    m_reply->abort();
    m_reply->deleteLater();
    m_reply = nullptr;
}

} // namespace dictation
} // namespace jiwei
