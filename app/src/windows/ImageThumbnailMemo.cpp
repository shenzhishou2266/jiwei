// 图片缩略图的**异步那一半**（架构审查候选 09）：一条图片解码线程 + 请求合并 + 取消。
//
// 为什么单独一层：板卡第一次绘制时 `BoardCardItem::paint()` 只该画已有帧或占位；一张板若
// 有 N 张不同照片，同步 `get()` 会在同一帧里解 N 次（`QImageReader` + `setScaledSize` +
// `read()`），首开 / 首次滚动直接卡在 GUI 线程上。视频缩略图早就是 request/cancel/guard 这
// 一套（ADR-0084），图片这里补上同一条形状。
//
// 线程边界：解码器（`QImageReader`）只在这条线程上跑；`m_images` / `m_sources` 仍是 UI 线程
// 的 `BudgetedLruCache`（不带锁），worker 只交回 `QImage` + 原图尺寸，写回由 `finish()`
// 在 UI 线程做。取消 / 控件销毁只摘回调；已经开始的解码仍把结果记进备忘（失败只记路径表），
// 于是"同一张图只解一次"不会因为取消而丢掉。
#include "windows/ImageThumbnailMemo.h"

#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSize>
#include <QThread>
#include <QVector>

#include <atomic>
#include <memory>
#include <utility>

namespace jiwei
{
namespace
{

/// 一次解码的产物：像素 + 原图尺寸（后者让 UI 线程不必再读一次文件头）。
struct DecodedImage
{
    QImage image;
    QSize sourceSize;
};

/// 图片解码线程上真正调用 `QImageReader` 的那个对象。**没有 Q_OBJECT**：唯一入口是一支排队
/// 调用（`QMetaObject::invokeMethod` 的 functor 重载），不需要信号槽与 moc。
class ImageThumbnailWorker : public QObject
{
public:
    ImageThumbnailWorker(QObject *owner, std::shared_ptr<QMutex> ownerMutex,
                         std::shared_ptr<std::atomic_bool> alive)
        : m_owner(owner)
        , m_ownerMutex(std::move(ownerMutex))
        , m_alive(std::move(alive))
    {
    }

    /// 在解码线程上跑：解一次，再把结果排队送回 UI 线程。
    void decode(quint64 id, const QString &path, const QSize &box,
                const std::shared_ptr<std::atomic_bool> &cancelled);

    /// loader 析构时调用：之后即使解码线程还在跑，也不会再向已销毁的 loader 投递结果。
    void detachOwner()
    {
        m_alive->store(false, std::memory_order_relaxed);
        QMutexLocker locker(m_ownerMutex.get());
        m_owner = nullptr;
    }

private:
    QObject *m_owner = nullptr;
    /// 与 loader 析构共用：`invokeMethod` 与"把 owner 置空"互斥，避免把结果投给已析构的 loader。
    std::shared_ptr<QMutex> m_ownerMutex;
    /// loader 还活着吗（析构时置假）。
    std::shared_ptr<std::atomic_bool> m_alive;
};

} // namespace

/// 解码线程 + 请求表（定义见头文件的 `ImageThumbnailMemo`）。
class ImageThumbnailLoader : public QObject
{
public:
    using Lookup = std::function<const QImage *(const QString &, const QSize &)>;
    using Store = std::function<void(const QString &, const QSize &, const QImage &, const QSize &)>;

    ImageThumbnailLoader(Lookup lookup, Store store)
        : m_lookup(std::move(lookup))
        , m_store(std::move(store))
    {
    }

    ~ImageThumbnailLoader() override
    {
        // 先把请求表清掉：析构期间不会再有人订阅；worker 的回调也不会投递（见下）。
        m_requests.clear();
        m_byKey.clear();
        m_tokenToRequest.clear();
        if (m_thread == nullptr) {
            return;
        }
        // **不在这里 wait**：解码可能正在读一张大图；无参 wait 会把关板 / 退出冻在 UI 线程上
        // （与 ADR-0101 / VideoThumbnailMemo 同一条）。线程自己跑完，QThread 对象在 finished
        // 后 deleteLater；窗口已经不需要这一帧了，结果丢了就丢了。
        ImageThumbnailWorker *worker = m_worker;
        if (worker != nullptr) {
            worker->detachOwner();
        }
        QThread *thread = m_thread;
        m_thread = nullptr;
        m_worker = nullptr;
        QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        // worker 的删除只允许发生一次，而且先抢占再删（finished 可能先落地）。
        auto workerDeleted = std::make_shared<std::atomic_bool>(false);
        if (worker != nullptr) {
            QObject::connect(thread, &QThread::finished, worker, [worker, workerDeleted]() {
                if (!workerDeleted->exchange(true, std::memory_order_acq_rel)) {
                    delete worker;
                }
            }, Qt::DirectConnection);
        }
        const bool alreadyFinished = thread->isFinished();
        thread->quit();
        if (alreadyFinished) {
            if (worker != nullptr
                && !workerDeleted->exchange(true, std::memory_order_acq_rel)) {
                delete worker;
            }
            thread->deleteLater();
        }
    }

    /// 见 `ImageThumbnailMemo::request`：返回 token（0 = 已经就绪，回调已调用）。
    quint64 request(const QString &path, const QSize &box, ImageThumbnailMemo::Ready ready)
    {
        if (path.isEmpty() || !box.isValid()) {
            if (ready) {
                ready(QImage());
            }
            return 0;
        }
        if (m_lookup != nullptr) {
            if (const QImage *cached = m_lookup(path, box)) {
                if (ready) {
                    ready(*cached);
                }
                return 0; // 命中备忘：当场给，第一次绘制这一次就能画出来
            }
        }

        const quint64 token = ++m_nextToken;
        const QString key = ImageThumbnailMemo::memoKey(path, box);
        if (const auto found = m_byKey.constFind(key); found != m_byKey.constEnd()) {
            // 同一 (路径, 框) 正在解：挂到同一个请求上（不排第二次解码）。
            m_requests[*found].subscriptions.append(Subscription{token, std::move(ready)});
            m_tokenToRequest.insert(token, *found);
            return token;
        }

        if (!ensureWorker()) {
            if (ready) {
                ready(QImage());
            }
            return 0;
        }

        const quint64 id = ++m_nextRequest;
        Request request;
        request.path = path;
        request.box = box;
        request.key = key;
        request.cancelled = std::make_shared<std::atomic_bool>(false);
        request.subscriptions.append(Subscription{token, std::move(ready)});
        m_requests.insert(id, request);
        m_byKey.insert(key, id);
        m_tokenToRequest.insert(token, id);

        QMetaObject::invokeMethod(
            m_worker,
            [worker = m_worker, id, path, box, cancelled = request.cancelled]() {
                worker->decode(id, path, box, cancelled);
            },
            Qt::QueuedConnection);
        return token;
    }

    /// 见 `ImageThumbnailMemo::cancel`。返回是否真的摘掉了一个尚未送达的回调。
    bool cancel(quint64 token)
    {
        if (token == 0) {
            return false;
        }
        const auto tokenIt = m_tokenToRequest.find(token);
        if (tokenIt == m_tokenToRequest.end()) {
            return false; // 已经送达 / 已经取消过
        }
        const quint64 id = *tokenIt;
        m_tokenToRequest.erase(tokenIt);

        const auto requestIt = m_requests.find(id);
        if (requestIt == m_requests.end()) {
            return false;
        }
        QVector<Subscription> &subs = requestIt->subscriptions;
        bool found = false;
        for (int i = 0; i < subs.size(); ++i) {
            if (subs.at(i).token == token) {
                subs.removeAt(i);
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
        if (!subs.isEmpty()) {
            return true; // 还有人等这一张：解码继续
        }
        // 一个订阅者都不剩：如果 worker 还没取到这一项，就跳过；已经开始了就让它跑完
        // （结果照样进备忘，见 worker 的注释）。
        requestIt->cancelled->store(true, std::memory_order_relaxed);
        if (m_byKey.value(requestIt->key) == id) {
            m_byKey.remove(requestIt->key);
        }
        m_requests.erase(requestIt);
        return true;
    }

    bool busy() const { return !m_requests.isEmpty(); }

    /// worker 的结果回到 UI 线程：先记进备忘（失败只记路径表），再逐个通知还在等的订阅者。
    /// **public 只因为它在另一个类（`ImageThumbnailWorker`）的队列回调里被调用**。
    void finish(quint64 id, const QString &path, const QSize &box, const QImage &image,
                const QSize &sourceSize)
    {
        if (m_store != nullptr) {
            m_store(path, box, image, sourceSize);
        }

        const auto requestIt = m_requests.find(id);
        if (requestIt == m_requests.end()) {
            return; // 订阅者全走光了；结果已经进备忘
        }
        if (m_byKey.value(requestIt->key) == id) {
            m_byKey.remove(requestIt->key);
        }
        QVector<Subscription> subscriptions = requestIt->subscriptions;
        m_requests.erase(requestIt);
        for (const Subscription &sub : std::as_const(subscriptions)) {
            m_tokenToRequest.remove(sub.token);
            if (sub.ready) {
                sub.ready(image);
            }
        }
    }

private:
    struct Subscription
    {
        quint64 token = 0;
        ImageThumbnailMemo::Ready ready;
    };
    struct Request
    {
        QString path;
        QSize box;
        QString key;
        QVector<Subscription> subscriptions;
        std::shared_ptr<std::atomic_bool> cancelled;
    };

    /// 第一条真的请求才起线程：没有图片的窗口（或只用同步 `get()` 的路径）不付这条线程。
    bool ensureWorker()
    {
        if (m_thread != nullptr) {
            return true;
        }
        m_thread = new QThread;
        m_thread->setObjectName(QStringLiteral("jiwei-image-thumbs"));
        m_worker = new ImageThumbnailWorker(this, m_ownerMutex, m_alive);
        m_worker->moveToThread(m_thread);
        m_thread->start();
        return true;
    }

    Lookup m_lookup;
    Store m_store;
    /// loader 的寿命标记：析构时置假，worker 投递前据此早退。
    std::shared_ptr<std::atomic_bool> m_alive = std::make_shared<std::atomic_bool>(true);
    /// worker 的 `m_owner` 与这里共用（见 worker 的 detachOwner）。
    std::shared_ptr<QMutex> m_ownerMutex = std::make_shared<QMutex>();
    QThread *m_thread = nullptr;
    ImageThumbnailWorker *m_worker = nullptr;
    quint64 m_nextToken = 0;
    quint64 m_nextRequest = 0;
    /// id → 这次解码的订阅者。id 与 token 分开：同一 (路径, 框) 的两个控件共享一次解码，
    /// 各有各的取消句柄，所以一个控件销毁不能把另一个的回调也摘掉。
    QHash<quint64, Request> m_requests;
    QHash<QString, quint64> m_byKey; // (路径, 框) → 正在解的那个 id
    QHash<quint64, quint64> m_tokenToRequest;
};

namespace
{

void ImageThumbnailWorker::decode(quint64 id, const QString &path, const QSize &box,
                                  const std::shared_ptr<std::atomic_bool> &cancelled)
{
    if (cancelled->load(std::memory_order_relaxed)) {
        return; // 订阅者已经全走光，而且这次还没开始：跳过
    }
    if (m_alive != nullptr && !m_alive->load(std::memory_order_relaxed)) {
        return;
    }
    QSize sourceSize;
    QImage image = ImageThumbnailMemo::decodeBounded(path, box, &sourceSize);

    // 即使解码途中订阅者走光了也把结果送回 UI 线程：它会被记进备忘，下一个请求同一张图的
    // 控件因此不必再解一遍。loader 已经没了时跳过投递（与 `detachOwner()` 共用一把锁）。
    QMutexLocker locker(m_ownerMutex.get());
    if (m_owner == nullptr) {
        return;
    }
    QObject *owner = m_owner;
    QMetaObject::invokeMethod(
        owner,
        [owner, id, path, box, image = std::move(image), sourceSize]() mutable {
            static_cast<ImageThumbnailLoader *>(owner)->finish(id, path, box, image, sourceSize);
        },
        Qt::QueuedConnection);
}

} // namespace

ImageThumbnailMemo::~ImageThumbnailMemo() = default;

QImage ImageThumbnailMemo::decodeBounded(const QString &absolutePath, const QSize &box,
                                         QSize *sourceSize)
{
    if (sourceSize != nullptr) {
        *sourceSize = QSize();
    }
    if (absolutePath.isEmpty()) {
        return QImage();
    }
    QImageReader reader(absolutePath);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    if (sourceSize != nullptr) {
        *sourceSize = source;
    }
    const QSize target = box.width() > 0 && box.height() > 0 && source.isValid()
                             ? source.scaled(box, Qt::KeepAspectRatio)
                             : QSize();
    if (target.isValid() && target != source) {
        reader.setScaledSize(target);
    }
    return reader.read();
}

QImage ImageThumbnailMemo::get(const QString &absolutePath, const QSize &box)
{
    if (absolutePath.isEmpty() || !sourceSize(absolutePath).isValid()) {
        return QImage();
    }
    const QString key = memoKey(absolutePath, box);
    if (const QImage *cached = m_images.object(key)) {
        return *cached;
    }
    ++m_decodes; // 真解一次（判据见 decodes()）
    ++m_syncDecodes;
    const QImage image = decodeBounded(absolutePath, box);
    if (image.isNull()) {
        return image;
    }
    // 额度按**字节**算，不按条数：一张缩略图占多少内存取决于它自己，与"解过几张"无关
    // （视频那一份记的是同一条账）。这一笔借的是 `MediaCaches` 的总账（ADR-0087），
    // 所以图片与视频会互相挤出对方。
    const qsizetype cost = std::max<qsizetype>(1, image.sizeInBytes());
    m_images.insert(key, image, cost);
    return image;
}

quint64 ImageThumbnailMemo::request(const QString &absolutePath, const QSize &box, Ready ready)
{
    ++m_requested;
    if (absolutePath.isEmpty() || !box.isValid()) {
        if (ready) {
            ready(QImage());
        }
        return 0;
    }
    // 命中位图：当场回调（第一次绘制这一次就能画出来）。
    const QString key = memoKey(absolutePath, box);
    if (const QImage *cached = m_images.object(key)) {
        if (ready) {
            ready(*cached);
        }
        return 0;
    }
    // 已经读过文件头、而且读不出：不必再排一次解码（失败不记位图，但路径表记着）。
    if (const QSize *source = m_sources.object(absolutePath);
        source != nullptr && !source->isValid()) {
        if (ready) {
            ready(QImage());
        }
        return 0;
    }
    if (m_loader == nullptr) {
        m_loader = std::make_shared<ImageThumbnailLoader>(
            [this](const QString &path, const QSize &box) {
                return m_images.object(memoKey(path, box));
            },
            [this](const QString &path, const QSize &box, const QImage &image,
                   const QSize &sourceSize) {
                rememberDecoded(path, box, image, sourceSize);
            });
    }
    return m_loader->request(absolutePath, box, std::move(ready));
}

bool ImageThumbnailMemo::cancel(quint64 token)
{
    if (token != 0 && m_loader != nullptr && m_loader->cancel(token)) {
        ++m_cancelled;
        return true;
    }
    return false;
}

bool ImageThumbnailMemo::busy() const
{
    return m_loader != nullptr && m_loader->busy();
}

void ImageThumbnailMemo::rememberSourceSize(const QString &absolutePath, const QSize &size)
{
    if (absolutePath.isEmpty()) {
        return;
    }
    // 路径表也记在总账上：长路径 + 节点开销给一条保守估计（QString 是 UTF-16）。
    const qsizetype cost =
        std::max<qsizetype>(1, qsizetype(64 + sizeof(QSize) + absolutePath.size() * 2));
    m_sources.insert(absolutePath, size, cost);
}

void ImageThumbnailMemo::rememberDecoded(const QString &absolutePath, const QSize &box,
                                         const QImage &image, const QSize &sourceSize)
{
    if (absolutePath.isEmpty()) {
        return;
    }
    // 成功 / 失败都记路径表（失败 = 无效尺寸）：与 `sourceSize()` 的那条一致，
    // 下一个请求不必再读一次文件头。位图失败不记（与同步 `get()` 同一条）。
    rememberSourceSize(absolutePath, sourceSize);
    ++m_decodes; // worker 真解过一次（即使解出空位图）
    if (image.isNull()) {
        return;
    }
    const QString key = memoKey(absolutePath, box);
    const qsizetype cost = std::max<qsizetype>(1, image.sizeInBytes());
    m_images.insert(key, image, cost);
}

} // namespace jiwei
