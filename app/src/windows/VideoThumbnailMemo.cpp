// 视频抽帧的**异步那一半**（ADR-0084）：一条专门的抽帧线程 + 请求合并 + 取消。
//
// 为什么单独一层：取帧器是同步的，而且可能很慢（遗留的 `grabVideoThumbnail` 内部跑一个
// 上限 3 秒的事件循环；生产 Shell 源的 4K 冷路径也要 0.4 秒）。把它从 `paintEvent` 挪走
// 只需要回答"谁来跑"——这里是**一个**线程、**一个**队列：QMediaPlayer / Shell COM 调用
// 都在带事件循环的 worker 线程上，UI 线程只发请求、收结果。
//
// 请求合并：同一路径在队列里最多一份。卡片的行控件会被复用/退役，同一视频也可能同时出现在
// 两个窗口（`MediaCaches` 是应用级共享），所以"每个控件各排一次解码"会让同一文件解很多遍。
// 这里按路径把订阅者挂到同一个请求上，解码只发生一次。
//
// 取消：控件销毁 / 行退役只摘掉**自己那个回调**。订阅者全走光时，还没开始的那次解码会被
// 跳过（`cancelled` 原子标志在 worker 取到它时检查一次）；已经开始的那次不强行打断
// （QtMultimedia 的解码没有可中断的口子，最多 3 秒），结果仍记进备忘——失败也记，
// 这样"取消"不会把"同一路径只开一次解码器"这条保证弄丢。
//
// 线程安全：所有请求表只在 UI 线程读写（`VideoThumbnailMemo` 的 QCache 同理）；worker 只读
// 路径与那个原子标志，结果用 `QMetaObject::invokeMethod(loader, …, QueuedConnection)` 回到
// UI 线程。`VideoThumbnailMemo` 析构时先停线程再析构缓存，所以回调不会碰到已经没了的表。
#include "windows/VideoThumbnailMemo.h"

#include <QHash>
#include <QMetaObject>
#include <QMutex>
#include <QPointer>
#include <QThread>
#include <QVector>

#include <atomic>
#include <memory>
#include <utility>

namespace jiwei
{
namespace
{

/// 抽帧线程上真正调用解码器的那个对象。**没有 Q_OBJECT**：唯一的入口是一支排队调用
/// （`QMetaObject::invokeMethod` 的 functor 重载），所以不需要信号槽与 moc。
class VideoThumbnailWorker : public QObject
{
public:
    VideoThumbnailWorker(VideoThumbnailMemo::Decoder decode, QObject *owner,
                         std::shared_ptr<QMutex> ownerMutex,
                         std::shared_ptr<media_playback::MediaDecodeGate> gate,
                         std::shared_ptr<std::atomic_bool> alive)
        : m_decode(std::move(decode))
        , m_owner(owner)
        , m_ownerMutex(std::move(ownerMutex))
        , m_gate(std::move(gate))
        , m_alive(std::move(alive))
    {
    }

    /// 在抽帧线程上跑：解码一次，再把结果排队送回 UI 线程。
    void decode(quint64 id, const QString &path,
                const std::shared_ptr<std::atomic_bool> &cancelled);

    /// loader 析构时调用：之后即使解码线程还在跑，也不会再向已销毁的 loader 投递结果。
    /// `m_alive` 同时置假，让等在解码名额上的那次请求在 200ms 内退出来（不留一条卡死的线程）。
    void detachOwner()
    {
        m_alive->store(false, std::memory_order_relaxed);
        QMutexLocker locker(m_ownerMutex.get());
        m_owner = nullptr;
    }

private:
    VideoThumbnailMemo::Decoder m_decode;
    QObject *m_owner = nullptr;
    /// 与 loader 析构共用：`invokeMethod` 与“把 owner 置空”互斥，避免把结果投给
    /// 已经析构的 loader（投递时 Qt 会读 owner 的线程归属）。
    std::shared_ptr<QMutex> m_ownerMutex;
    /// 唯一解码名额：视频在播时在这里等（由 `shared_ptr` 保寿命，上下文先退出也安全）。
    std::shared_ptr<media_playback::MediaDecodeGate> m_gate;
    /// loader 还活着吗（析构时置假；等待中的抽帧据此提前退出）。
    std::shared_ptr<std::atomic_bool> m_alive;
};

} // namespace

/// 抽帧线程 + 请求表（定义见头文件的 `VideoThumbnailMemo`）。
class VideoThumbnailLoader : public QObject
{
public:
    using Lookup = std::function<const video_thumbs::VideoThumbnail *(const QString &)>;
    using Store = std::function<video_thumbs::VideoThumbnail(const QString &,
                                                             video_thumbs::VideoThumbnail)>;

    VideoThumbnailLoader(VideoThumbnailMemo::Decoder decode, Lookup lookup, Store store,
                         std::shared_ptr<media_playback::MediaDecodeGate> gate)
        : m_decode(std::move(decode))
        , m_lookup(std::move(lookup))
        , m_store(std::move(store))
        , m_gate(std::move(gate))
    {
    }

    ~VideoThumbnailLoader() override
    {
        // 先把请求表清掉：析构期间不会再有人订阅；worker 的回调也不会投递（见下）。
        m_requests.clear();
        m_byPath.clear();
        m_tokenToRequest.clear();
        if (m_thread == nullptr) {
            return;
        }
        // **不在这里 wait**：解码器可能正在它自己的嵌套事件循环里跑（一次最长 3 秒），
        // 或者卡在显卡/驱动收尾里；无参 wait 会把关板/退出冻在 UI 线程上，有界 wait
        // 也只是把“永久卡”换成“每次关板卡 5 秒”。线程自己跑完、QThread 对象在
        // finished 后 deleteLater；窗口已经不需要这一帧了，结果丢了就丢了。
        // 见 ADR-0101：这是“关板后程序卡、再打开也卡”的直接修复。
        VideoThumbnailWorker *worker = m_worker;
        if (worker != nullptr) {
            // 先把 owner 摘掉：解码线程若稍后跑完，不会向已经析构的 loader 投递结果。
            worker->detachOwner();
        }
        QThread *thread = m_thread;
        m_thread = nullptr;
        m_worker = nullptr;
        QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
        // worker 的删除**只允许发生一次**，而且先抢占再删：`finished` 可能在
        // `isFinished()` 与下面那支删除之间落地，两边同时 delete 会写坏堆。
        // `exchange(true)` 是唯一的删除权：谁先换成 true 谁删，另一边只返回。
        // （票 10 顺手收的潜在竞态；`--debug-board-reopen` 的 0xC0000374 是另一条路，
        //  纯 Note 卡、没有缩略图线程的板也照样崩，见票 10。）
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
                delete worker; // 线程已停且 finished 没赶上连接，worker 当场删
            }
            thread->deleteLater();
        }
    }

    /// 见 `VideoThumbnailMemo::request`：返回 token（0 = 已经就绪，回调已调用）。
    quint64 request(const QString &path, VideoThumbnailMemo::Ready ready)
    {
        if (path.isEmpty()) {
            if (ready) {
                ready(video_thumbs::VideoThumbnail{});
            }
            return 0;
        }
        if (m_lookup != nullptr) {
            if (const video_thumbs::VideoThumbnail *cached = m_lookup(path)) {
                if (ready) {
                    ready(*cached);
                }
                return 0; // 命中备忘：当场给，不必排队（第一次绘制这一次就能画出帧）
            }
        }

        const quint64 token = ++m_nextToken;
        if (const auto found = m_byPath.constFind(path); found != m_byPath.constEnd()) {
            // 同一路径正在解：挂到同一个请求上（不排第二次解码）。
            m_requests[*found].subscriptions.append(Subscription{token, std::move(ready)});
            m_tokenToRequest.insert(token, *found);
            return token;
        }

        if (!ensureWorker()) {
            if (ready) {
                ready(video_thumbs::VideoThumbnail{});
            }
            return 0;
        }

        const quint64 id = ++m_nextRequest;
        Request request;
        request.path = path;
        request.cancelled = std::make_shared<std::atomic_bool>(false);
        request.subscriptions.append(Subscription{token, std::move(ready)});
        m_requests.insert(id, request);
        m_byPath.insert(path, id);
        m_tokenToRequest.insert(token, id);

        QMetaObject::invokeMethod(
            m_worker,
            [worker = m_worker, id, path, cancelled = request.cancelled]() {
                worker->decode(id, path, cancelled);
            },
            Qt::QueuedConnection);
        return token;
    }

    /// 见 `VideoThumbnailMemo::cancel`。
    void cancel(quint64 token)
    {
        if (token == 0) {
            return;
        }
        const auto tokenIt = m_tokenToRequest.find(token);
        if (tokenIt == m_tokenToRequest.end()) {
            return; // 已经送达 / 已经取消过
        }
        const quint64 id = *tokenIt;
        m_tokenToRequest.erase(tokenIt);

        const auto requestIt = m_requests.find(id);
        if (requestIt == m_requests.end()) {
            return;
        }
        QVector<Subscription> &subs = requestIt->subscriptions;
        for (int i = 0; i < subs.size(); ++i) {
            if (subs.at(i).token == token) {
                subs.removeAt(i);
                break;
            }
        }
        if (!subs.isEmpty()) {
            return; // 还有人等这一帧：解码继续
        }
        // 一个订阅者都不剩：如果 worker 还没取到这一项，就跳过；已经开始了就让它跑完
        // （结果照样进备忘，见 worker 的注释）。
        requestIt->cancelled->store(true, std::memory_order_relaxed);
        if (m_byPath.value(requestIt->path) == id) {
            m_byPath.remove(requestIt->path);
        }
        m_requests.erase(requestIt);
    }

    bool busy() const { return !m_requests.isEmpty(); }

    /// worker 的结果回到 UI 线程：先记进备忘（失败也记），再逐个通知还在等的订阅者。
    /// **public 只因为它在另一个类（`VideoThumbnailWorker`）的队列回调里被调用**；
    /// 它仍然是本类的内部步骤，调用方只认 `request` / `cancel`。
    void finish(quint64 id, const QString &path, video_thumbs::VideoThumbnail thumbnail)
    {
        video_thumbs::VideoThumbnail stored =
            m_store != nullptr ? m_store(path, std::move(thumbnail)) : std::move(thumbnail);

        const auto requestIt = m_requests.find(id);
        if (requestIt == m_requests.end()) {
            return; // 订阅者全走光了；结果已经进备忘
        }
        if (m_byPath.value(path) == id) {
            m_byPath.remove(path);
        }
        QVector<Subscription> subscriptions = requestIt->subscriptions;
        m_requests.erase(requestIt);
        for (const Subscription &sub : std::as_const(subscriptions)) {
            m_tokenToRequest.remove(sub.token);
            if (sub.ready) {
                sub.ready(stored);
            }
        }
    }

private:
    struct Subscription
    {
        quint64 token = 0;
        VideoThumbnailMemo::Ready ready;
    };
    struct Request
    {
        QString path;
        QVector<Subscription> subscriptions;
        std::shared_ptr<std::atomic_bool> cancelled;
    };

    /// 第一条真的请求才起线程：没有视频的窗口（或只用同步 `get()` 的路径）不付这条线程。
    bool ensureWorker()
    {
        if (m_thread != nullptr) {
            return true;
        }
        if (!m_decode) {
            return false;
        }
        m_thread = new QThread;
        m_thread->setObjectName(QStringLiteral("jiwei-video-thumbs"));
        m_worker = new VideoThumbnailWorker(m_decode, this, m_ownerMutex, m_gate, m_alive);
        m_worker->moveToThread(m_thread);
        m_thread->start();
        return true;
    }

    VideoThumbnailMemo::Decoder m_decode;
    Lookup m_lookup;
    Store m_store;
    std::shared_ptr<media_playback::MediaDecodeGate> m_gate;
    /// loader 的寿命标记：析构时置假，等待名额的抽帧据此提前退出。
    std::shared_ptr<std::atomic_bool> m_alive = std::make_shared<std::atomic_bool>(true);
    /// worker 的 `m_owner` 与这里共用（见 worker 的 detachOwner）。
    std::shared_ptr<QMutex> m_ownerMutex = std::make_shared<QMutex>();
    QThread *m_thread = nullptr;
    VideoThumbnailWorker *m_worker = nullptr;
    quint64 m_nextToken = 0;
    quint64 m_nextRequest = 0;
    /// id → 这次解码的订阅者。id 与 token 分开：同一路径的两个控件共享一次解码，各有各的
    /// 取消句柄，所以一个控件销毁不能把另一个的回调也摘掉。
    QHash<quint64, Request> m_requests;
    QHash<QString, quint64> m_byPath; // 路径 → 正在解的那个 id（合并并发请求用）
    QHash<quint64, quint64> m_tokenToRequest;
};

namespace
{

void VideoThumbnailWorker::decode(quint64 id, const QString &path,
                                  const std::shared_ptr<std::atomic_bool> &cancelled)
{
    if (cancelled->load(std::memory_order_relaxed)) {
        return; // 订阅者已经全走光，而且这次还没开始：跳过
    }
    // **唯一解码名额**（决定票 07）：视频在播时新抽帧在这里等，停播/清 source 后自动继续。
    // 已在跑的那次不会被播放打断（播放侧只立标志、不等待）。
    if (m_gate != nullptr) {
        const bool proceed = m_gate->acquireThumbnail([this, cancelled]() {
            return cancelled->load(std::memory_order_relaxed)
                || (m_alive != nullptr && !m_alive->load(std::memory_order_relaxed));
        });
        if (!proceed) {
            return; // 等名额的工夫里订阅者走光了，或 loader 已经拆了
        }
    }
    video_thumbs::VideoThumbnail thumbnail =
        m_decode ? m_decode(path) : video_thumbs::VideoThumbnail{};
    if (m_gate != nullptr) {
        m_gate->releaseThumbnail();
    }
    // 即使解码途中订阅者走光了也把结果送回 UI 线程：它会被记进备忘（失败也记），
    // 下一个请求同一路径的控件因此不必再开一次解码器。loader 已经没了时跳过投递：
    // 投递会读 owner 的线程归属，不能对已析构对象做；这里与 `detachOwner()` 共用一把
    // 锁，保证“检查 owner”和“投递”之间不会被析构插进来。
    {
        QMutexLocker locker(m_ownerMutex.get());
        if (m_owner == nullptr) {
            return;
        }
        QObject *owner = m_owner;
        QMetaObject::invokeMethod(
            owner,
            [owner, id, path, thumbnail = std::move(thumbnail)]() mutable {
                static_cast<VideoThumbnailLoader *>(owner)->finish(id, path, std::move(thumbnail));
            },
            Qt::QueuedConnection);
    }
}

} // namespace

VideoThumbnailMemo::VideoThumbnailMemo(Decoder decode, MediaBudget *budget,
                                       std::shared_ptr<media_playback::MediaDecodeGate> gate,
                                       bool occupiesDecodeGate)
    : m_ownBudget(MediaBudget::kDefaultMaxBytes)
    , m_memo(budget != nullptr ? budget : &m_ownBudget)
    , m_decode(std::move(decode))
{
    // Shell 缩略图在本进程外解码：不给 loader 名额，播放期间照样出图（08 修订 / 票 13）。
    m_loader = std::make_unique<VideoThumbnailLoader>(
        m_decode,
        [this](const QString &path) { return m_memo.object(path); },
        [this](const QString &path, video_thumbs::VideoThumbnail thumbnail) {
            return remember(path, std::move(thumbnail));
        },
        occupiesDecodeGate ? std::move(gate) : nullptr);
}

VideoThumbnailMemo::~VideoThumbnailMemo() = default;

QImage VideoThumbnailMemo::boundedThumbnail(const QImage &frame)
{
    if (frame.isNull()
        || (frame.width() <= kThumbnailMaxSide && frame.height() <= kThumbnailMaxSide)) {
        return frame;
    }
    return frame.scaled(kThumbnailMaxSide, kThumbnailMaxSide, Qt::KeepAspectRatio,
                        Qt::SmoothTransformation);
}

video_thumbs::VideoThumbnail VideoThumbnailMemo::remember(
    const QString &absolutePath, video_thumbs::VideoThumbnail thumbnail)
{
    thumbnail.frame = boundedThumbnail(thumbnail.frame);
    if (!thumbnail.frame.isNull()) {
        ++m_decoded;
    }
    // 抽不出帧也记（`cost` 记 1）：它每问一次就重开一次解码器，比一张空位图贵得多。
    const qsizetype cost = std::max<qsizetype>(1, thumbnail.frame.sizeInBytes());
    m_memo.insert(absolutePath, thumbnail, cost);
    return thumbnail;
}

video_thumbs::VideoThumbnail VideoThumbnailMemo::get(const QString &absolutePath)
{
    if (absolutePath.isEmpty()) {
        return m_decode ? m_decode(absolutePath) : video_thumbs::VideoThumbnail{};
    }
    if (const video_thumbs::VideoThumbnail *cached = m_memo.object(absolutePath)) {
        return *cached;
    }
    video_thumbs::VideoThumbnail thumbnail =
        m_decode ? m_decode(absolutePath) : video_thumbs::VideoThumbnail{};
    return remember(absolutePath, std::move(thumbnail));
}

quint64 VideoThumbnailMemo::request(const QString &absolutePath, Ready ready)
{
    ++m_requested;
    if (m_loader == nullptr) {
        if (ready) {
            ready(video_thumbs::VideoThumbnail{});
        }
        return 0;
    }
    return m_loader->request(absolutePath, std::move(ready));
}

void VideoThumbnailMemo::cancel(quint64 token)
{
    if (m_loader != nullptr) {
        m_loader->cancel(token);
    }
}

bool VideoThumbnailMemo::busy() const
{
    return m_loader != nullptr && m_loader->busy();
}

video_thumbs::AsyncFrameProvider VideoThumbnailMemo::asyncProvider()
{
    // 只拿抽帧线程的弱引用，**不拿 this**：控件（子控件）析构晚于窗口成员的顺序在 Qt 里是
    // 反的——最后一扇窗关掉时 `m_mediaCacheLease` 先释放，子控件随后才析构。那时备忘已经
    // 没了，`~VideoThumb` 里的取消只能安全地变成 no-op。
    QPointer<VideoThumbnailLoader> loader(m_loader.get());
    return [loader](const QString &absolutePath) -> video_thumbs::AsyncFrameLoader {
        return [loader, absolutePath](video_thumbs::FrameReady ready) -> video_thumbs::FrameCancel {
            if (!loader) {
                if (ready) {
                    video_thumbs::VideoThumbnail empty;
                    empty.skipReason = video_thumbs::SkipReason::Failed;
                    ready(empty);
                }
                return {};
            }
            const quint64 token = loader->request(
                absolutePath, [ready = std::move(ready)](const video_thumbs::VideoThumbnail &t) mutable {
                    if (ready) {
                        ready(t);
                    }
                });
            if (token == 0) {
                return {};
            }
            return [loader, token]() {
                if (loader) {
                    loader->cancel(token);
                }
            };
        };
    };
}

std::function<video_thumbs::VideoThumbnail(const QString &)> VideoThumbnailMemo::provider()
{
    return [this](const QString &path) { return get(path); };
}

} // namespace jiwei
