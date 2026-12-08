#include "windows/AttachmentSaveJob.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

namespace jiwei
{
namespace
{

AttachmentSaveJob::Result runSave(const QString &dataPath,
                                  const QList<PendingAttachment> &pending,
                                  const std::shared_ptr<std::atomic<bool>> &cancel,
                                  const std::shared_ptr<std::atomic<int>> &done,
                                  const std::shared_ptr<std::atomic<int>> &total)
{
    return attachment_pipeline::resolvePendingDetailed(
        dataPath, pending,
        [cancel]() { return cancel != nullptr && cancel->load(std::memory_order_relaxed); },
        [done, total](int completed, int count) {
            if (total != nullptr) {
                total->store(count, std::memory_order_relaxed);
            }
            if (done != nullptr) {
                done->store(completed, std::memory_order_relaxed);
            }
        });
}

} // namespace

AttachmentSaveJob::AttachmentSaveJob(QObject *parent)
    : QObject(parent)
{
}

AttachmentSaveJob::~AttachmentSaveJob()
{
    // 工作线程已经写完、但 finished 那一拍还没轮到 UI 线程：结果里的文件此刻没人引用，
    // 在这里清掉（否则只能等下一次启动的孤儿清理）。
    if (m_watcher != nullptr && m_watcher->isFinished()) {
        attachment_pipeline::discardWrittenImages(m_dataPath, m_watcher->result().writtenImages);
    }
    cancel();
}

bool AttachmentSaveJob::start(const QString &dataPath, const QList<PendingAttachment> &pending,
                              Done done)
{
    if (m_running) {
        return false;
    }
    m_running = true;
    m_done = std::move(done);
    m_dataPath = dataPath;
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_progressDone = std::make_shared<std::atomic<int>>(0);
    m_progressTotal = std::make_shared<std::atomic<int>>(0);

    auto *watcher = new QFutureWatcher<Result>(this);
    m_watcher = watcher;
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher]() {
        const Result result = watcher->result();
        watcher->deleteLater();
        if (m_watcher == watcher) {
            m_watcher = nullptr;
        }
        m_running = false;
        // 先取走回调再调用：回调里若再次点保存（失败后重试），不会被这一轮的 m_done 覆盖。
        Done done = std::move(m_done);
        m_done = nullptr;
        if (done) {
            done(result);
        }
    });
    const auto cancel = m_cancel;
    const auto progressDone = m_progressDone;
    const auto progressTotal = m_progressTotal;
    watcher->setFuture(QtConcurrent::run([dataPath, pending, cancel, progressDone, progressTotal]() {
        return runSave(dataPath, pending, cancel, progressDone, progressTotal);
    }));
    return true;
}

int AttachmentSaveJob::progressDone() const
{
    return m_progressDone != nullptr ? m_progressDone->load(std::memory_order_relaxed) : 0;
}

int AttachmentSaveJob::progressTotal() const
{
    return m_progressTotal != nullptr ? m_progressTotal->load(std::memory_order_relaxed) : 0;
}

void AttachmentSaveJob::cancel()
{
    if (m_cancel != nullptr) {
        m_cancel->store(true, std::memory_order_relaxed);
    }
}

} // namespace jiwei
