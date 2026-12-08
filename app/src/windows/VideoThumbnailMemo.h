// 视频抽帧的**会话内备忘**（票 12 把时间线窗口里那一份提出来，两个窗口共用）。
//
// 规格明确"不做缩略图缓存"（不落盘、不跨次运行）；这一份只是"同一个视频在一次会话里别解两遍"
// ——预览与卡片的重建会反复问同一个路径（改内容、切筛选、数据变更 tick），没有它每次都
// 是一次同步解码。
//
// **它存的是缩略图，不是整帧**（架构审查候选 1 的第二半）：解码器交回的是一帧**原分辨率**的
// 位图，1080p 就是约 8 MB；按条数封顶 128 那是约 1 GB。卡片上画得出来的最大也就 180×120
// （编辑卡 180×120、待存预览 120×100 / 120×80），所以进来先按 `thumbnailMaxSide()` 缩到
// 那一档再存——同样的条数下内存降两个数量级，画出来的东西一点不变。
//
// **额度按字节算，不按条数**（与图片那一份 `windows/ImageThumbnailMemo.h` 逐字同一条账）：
// 一张缩略图占多少内存取决于它自己，与"解过几张"无关；满了先淘汰最久没用的。
//
// **抽帧那一步是注入的**（`Decoder`）：本类不绑死 QtMultimedia，于是
// `VideoThumbnailMemoTest` 注入一个假解码器就能钉住"存的是缩略图 / 按字节封顶 /
// 抽不出帧也记着"三条，而真解码器只在 app 侧（`video_thumbs.cpp`）——与
// `attachment_pipeline` 注入 `thumbnails`、`data/SoundSources` 注入 `fileExists` 同一条做法。
// 有状态，所以不能塞进 `AttachmentPipeline.h`（那一层是纯口径、要能被单测）。
//
// **异步那一半**（ADR-0084 / 实现票 03）：`get()` 保留为同步入口（单测与独立使用者），
// 但应用里的三处渲染点（卡片 / 编辑卡 / 待存预览）与添加、拖入都**不再调用它**——视频走
// `request()`，真解码器在一条**专门的抽帧线程**上跑，UI 线程只发请求、收回调。同一路径的
// 并发请求合成一次解码；控件销毁 / 行退役时 `cancel()` 只摘掉自己的回调，已经花出去的那次
// 解码仍把结果记进备忘（失败也记），所以"重复开解码器"不会回来。
#pragma once

#include "windows/MediaBudget.h"
#include "windows/MediaDecodeGate.h"
#include "windows/video_thumbs.h"

#include <QImage>
#include <QString>

#include <algorithm>
#include <functional>
#include <memory>

namespace jiwei
{

class VideoThumbnailLoader; // 抽帧线程 + 请求合并（VideoThumbnailMemo.cpp）

class VideoThumbnailMemo
{
public:
    /// 备忘里那一张缩略图的**最长边上限**：三个渲染点的框最大是卡片的 180×120，360 是它的
    /// 两倍余量（高清屏上那一帧按 2× 设备像素画，360 才不糊），也与图片那一侧解码的上限
    /// （`attachment_store::loadAttachmentImage` 的 360、解码宽 360）
    /// 同一个数——"视频帧与图片一样，不留超过 360 那一档"。
    static constexpr int kThumbnailMaxSide = 360;

    /// 字节上限：与图片那一份**共用**同一本 48 MB 的账（ADR-0087）——不是各自再封一个。
    static constexpr qsizetype kMaxBytes = MediaBudget::kDefaultMaxBytes;

    /// 抽那一帧 + 读时长（**唯一**的不纯动作）。真解码器由调用方传进来
    /// （`&video_thumbs::grabVideoThumbnail`）；测试注入假的，于是本类不必链 QtMultimedia。
    using Decoder = std::function<video_thumbs::VideoThumbnail(const QString &)>;
    /// 异步请求的就绪回调：参数是**已经缩到缩略图那一档**、已经记进备忘的那一份。
    using Ready = std::function<void(const video_thumbs::VideoThumbnail &)>;

    /// `budget` 为空 = 自己一本 48 MB 的账（单测与独立使用者）；应用里由 `MediaCaches`
    /// 与图片、容器头事实共用同一本（ADR-0087）。
    /// `gate` 是唯一解码名额（决定票 07）：视频在播时抽帧线程在它上面等，停播后自动继续。
    /// `occupiesDecodeGate` **只对进程内解码器为真**（08 修订 / 实现票 13）：生产缩略图走
    /// Windows Shell，解码在 `dllhost.exe` 里，不占本进程名额，播放期间也可以出图。
    explicit VideoThumbnailMemo(Decoder decode, MediaBudget *budget = nullptr,
                                std::shared_ptr<media_playback::MediaDecodeGate> gate = {},
                                bool occupiesDecodeGate = true);
    ~VideoThumbnailMemo();

    VideoThumbnailMemo(const VideoThumbnailMemo &) = delete;
    VideoThumbnailMemo &operator=(const VideoThumbnailMemo &) = delete;

    /// 取（必要时**同步**解一次并记下）。**应用里三处渲染点与添加/拖入都不再调用它**
    /// （实现票 03：UI 线程永不等解码器）——保留给单测与独立使用者。
    /// 文件**换了内容**（mtime 不同）不重解：这一版接受这个代价（与它当初在
    /// `TimelineWindow` 里时逐字一致）。
    ///
    /// 空路径没有"备忘"可言：透过去问一次（也不会真读盘），不进表。
    video_thumbs::VideoThumbnail get(const QString &absolutePath);

    /// **异步取**（卡片那条懒抽帧的路）：命中备忘就**当场**回调；同一路径已在解时只挂回调
    /// （不排第二次解码）；否则排到抽帧线程。
    ///
    /// 返回的 token 交给 `cancel()`。0 = 已经就绪（回调已经调用过了）。
    /// **回调在调用方的线程（UI 线程）上执行**，且只执行一次；取消之后不会再被调用。
    quint64 request(const QString &absolutePath, Ready ready);
    /// 取消一次尚未送达的请求（幂等）。只摘掉这一个回调：同一路径还有别的订阅者时解码继续；
    /// 一个订阅者都不剩时，还没开始的那次解码会被跳过。
    void cancel(quint64 token);

    /// 此刻还有没有在解 / 排队中的请求（探针用它等"帧都回来了"再判定 `frame=1`）。
    bool busy() const;

    /// 给附件区用的"按路径造异步取帧器"（见 `video_thumbs::AsyncFrameProvider`）。
    ///
    /// **寿命**：返回的闭包只拿抽帧线程的 `QPointer`，不拿本对象；备忘先死时它退化成
    /// "没有帧"，所以控件析构晚于备忘也不会踩到已经释放的对象。
    video_thumbs::AsyncFrameProvider asyncProvider();

    /// 函数形态的同步取帧（`get()` 的 lambda 包装）。**实现票 03 之后没有生产调用者**：
    /// 三处渲染点与添加/拖入都走 `asyncProvider()`；保留给单测与独立使用者。
    ///
    /// **寿命**：返回的 lambda 捕获 `this`，所以备忘必须比它活得久。
    std::function<video_thumbs::VideoThumbnail(const QString &)> provider();

    /// 此刻占了多少字节（≤ `kMaxBytes`）。与 `ImageThumbnailMemo::decodes()` 同一条：
    /// 探针与单测读它来断言"按字节封顶"真的成立。
    qsizetype usedBytes() const { return m_memo.totalCost(); }
    /// 备忘里此刻有几条（同上；判"条数攒不满"用）。
    qsizetype entryCount() const { return m_memo.size(); }

    // ---- 探针（票 07）：一次验收里"要了几张、真的解出几张" ----
    /// 从 `resetStats()` 起，`request()` 一共被问了几次（含命中备忘与合并的）。
    int requestedCount() const { return m_requested; }
    /// 其中真的解出帧的次数（`skipReason=overPixels` / `failed` 不计）。
    int decodedCount() const { return m_decoded; }
    void resetStats()
    {
        m_requested = 0;
        m_decoded = 0;
    }

private:
    /// 原分辨率的帧 → 缩略图那一档。**只缩不放**：已经比上限小的原样留着
    /// （放大只会多占内存、画出来还更糊）。
    static QImage boundedThumbnail(const QImage &frame);
    /// 缩到缩略图那一档并记进备忘（失败也记：`cost` 至少 1）。返回交回调用方的那一份。
    /// **只在 UI 线程调用**（QCache 不带锁）。
    video_thumbs::VideoThumbnail remember(const QString &absolutePath,
                                          video_thumbs::VideoThumbnail thumbnail);

    /// 没有外部账本时自己的那一本（应用里传进来，三份备忘共用）。
    /// 声明在缓存之前：它要先构造，指针才有意义。
    MediaBudget m_ownBudget;
    /// 路径 → 缩略图那一档的一帧 + 时长（**按字节**记账，借的是总账；满了淘汰全局最久没用的）。
    /// 声明在 loader 之前：loader 析构（停线程）先跑，缓存随后才没。
    BudgetedLruCache<video_thumbs::VideoThumbnail> m_memo;
    Decoder m_decode;
    /// 抽帧线程 + 请求合并 / 取消。**第一次真的 request 时才起线程**（没有视频的窗口不付它）。
    std::unique_ptr<VideoThumbnailLoader> m_loader;
    int m_requested = 0;
    int m_decoded = 0;
};

} // namespace jiwei
