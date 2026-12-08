#include "windows/AttachmentImageLoader.h"

#include "windows/AttachmentStore.h"

#include <QFutureWatcher>
#include <QSize>
#include <QtConcurrent/QtConcurrentRun>

#include <utility>

namespace jiwei
{
namespace
{

/// 工作线程只做这一件事：按原路径解一张预览框内的小图。取消检查放在解码前后：
/// 大图解码本身不能中断，但回来时不回填已经关闭 / 已删掉的那一格。
AttachmentImageLoader::Result decodePreview(const PendingAttachment &item,
                                            const std::shared_ptr<std::atomic<bool>> &cancel)
{
    AttachmentImageLoader::Result result;
    result.token = item.token;
    result.path = item.path;
    if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) {
        return result;
    }
    result.preview = attachment_store::loadImagePreview(
        item.path, QSize(pending_preview::kMaxWidth, pending_preview::kMaxHeight));
    return result;
}

} // namespace

AttachmentImageLoader::AttachmentImageLoader(QObject *parent)
    : QObject(parent)
    , m_cancel(std::make_shared<std::atomic<bool>>(false))
{
}

AttachmentImageLoader::~AttachmentImageLoader()
{
    // 不 wait：一张大图的解码可能还要几百毫秒，退出流程不能等它。取消位让工作线程尽早放弃；
    // 就算已经解完，结果也不会回到已经析构的窗口（watcher 是本对象的子对象）。
    if (m_cancel != nullptr) {
        m_cancel->store(true, std::memory_order_relaxed);
    }
}

void AttachmentImageLoader::setCallbacks(Ready ready, Failed failed, Idle idle)
{
    m_ready = std::move(ready);
    m_failed = std::move(failed);
    m_idle = std::move(idle);
}

void AttachmentImageLoader::loadPreviews(const QList<PendingAttachment> &pending)
{
    for (const PendingAttachment &item : pending) {
        if (item.kind != AttachmentKind::kImage) {
            continue;
        }
        if (item.previewReady || item.path.isEmpty()) {
            continue; // 粘贴的位图已经有小图；引用型没有像素可解
        }
        if (m_inFlight.contains(item.token)) {
            continue; // 同一项不重复排队（面板开合 / 再次 attach 都会走到这里）
        }

        auto *watcher = new QFutureWatcher<Result>(this);
        m_tasks.insert(item.token, watcher);
        m_inFlight.insert(item.token);
        const auto cancel = m_cancel;
        connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, cancel]() {
            const Result result = watcher->result();
            watcher->deleteLater();
            m_tasks.remove(result.token);
            m_inFlight.remove(result.token);
            if (cancel == nullptr || !cancel->load(std::memory_order_relaxed)) {
                if (result.preview.isNull()) {
                    if (m_failed) {
                        m_failed(result.token, result.path);
                    }
                } else if (m_ready) {
                    m_ready(result.token, result.preview);
                }
            }
            if (m_tasks.isEmpty() && m_idle) {
                m_idle();
            }
        });
        watcher->setFuture(QtConcurrent::run([item, cancel]() { return decodePreview(item, cancel); }));
    }
}

void AttachmentImageLoader::cancelAll()
{
    if (m_cancel != nullptr) {
        m_cancel->store(true, std::memory_order_relaxed);
    }
    // 换一代：新加进来的批次不应该被上一次"关闭面板"的取消位误伤。
    m_cancel = std::make_shared<std::atomic<bool>>(false);
}

} // namespace jiwei
