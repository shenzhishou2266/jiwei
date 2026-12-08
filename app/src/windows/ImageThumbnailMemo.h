// 图片缩略图的**会话内备忘 + 尺寸来源**（架构审查候选 1）。
//
// 与 `windows/VideoThumbnailMemo.h` 是**一对**：同一条思路（不落盘、不跨次运行，只保证"同一个
// 文件在一次会话里别解两遍"），但多答一个问题——**这一项该多大**。
//
// 那一问是要紧的，因为卡片是**同步构建**的：`EntryImageThumb` 建控件时就要 `setFixedSize`
// （流式布局按项尺寸摆放，高度与滚动范围都跟着它走）。所以过去只能"先把位图解出来、再从位图
// 倒推尺寸"——`AttachmentAreaView::assemble` 于是把**每一个**图片附件都解了一遍，之后才由
// `ImageStrip::setMaxVisible` 把收起时看不见的那些 `hide()` 掉。卡片只显示三行，为它挂的每一张
// 图都付了完整解码。
//
// 尺寸本来不必解码：`QImageReader::size()` 只读**文件头**（`attachment_store::loadAttachmentImage`
// 一直就在这么用——先问尺寸再 `setScaledSize`）。把这件事提出来之后，"摆"不再需要像素，
// "画"才需要：隐藏的项永远不被绘制，于是永远不付解码。
//
// **它在哪一侧**：它要真读文件（QtGui 的 `QImageReader`），所以不能进 `AttachmentAreaView`
// 那一层的纯口径（`attachment_area::plan`）；它是 app 侧的头文件，谁用谁包含——与
// `VideoThumbnailMemo.h` 同一条位置。它**不吃 QtMultimedia**（图片解码在 QtGui 里），所以
// 单测可以直接用它、不必链解码器。
//
// **代价（与视频那一份逐字相同）**：文件**换了内容**不重解——按绝对路径记。规格的护栏是
// "不做缩略图缓存"（不落盘），这一份只是会话内的备忘，不越这条线。
#pragma once

#include "windows/MediaBudget.h"

#include <QImage>
#include <QImageReader>
#include <QSize>
#include <QString>

#include <algorithm>
#include <functional>
#include <memory>

namespace jiwei
{

class ImageThumbnailLoader; // 解码线程 + 请求合并（ImageThumbnailMemo.cpp）

class ImageThumbnailMemo
{
public:
    /// 异步请求的就绪回调：参数是**已经按 `(路径, 框)` 记进备忘**的那一份；
    /// 空位图 = 文件读不出来（与同步 `get()` 同一条口径，失败不记位图）。
    using Ready = std::function<void(const QImage &)>;

    /// 路径表（"这个文件多大"）的条数硬上限（ADR-0087）：字节账本也记着它，但路径很短时
    /// 48 MB 能折算成几十万条，所以另给一条条数上限。真实数据 57 张图，离它还远。
    static constexpr qsizetype kMaxPathEntries = 4096;

    /// `budget` 为空 = 自己一本 48 MB 的账（单测与独立使用者）；应用里由 `MediaCaches`
    /// 把同一本账分给它。
    explicit ImageThumbnailMemo(MediaBudget *budget = nullptr)
        : m_ownBudget(MediaBudget::kDefaultMaxBytes)
        , m_sources(budget != nullptr ? budget : &m_ownBudget, kMaxPathEntries)
        , m_images(budget != nullptr ? budget : &m_ownBudget, 0)
    {
    }
    /// 定义在 .cpp：`ImageThumbnailLoader` 在这里只是前向声明，析构顺序仍然由成员声明决定
    /// （loader 在两张表之后，先停线程 / 摘回调，缓存随后才没）。
    ~ImageThumbnailMemo();

    /// 这一项的**本体尺寸**：原图按 `box` 等比缩到框内（只缩不放）。
    ///
    /// 口径与卡片原来的算法逐字相同——它就是
    /// `QPixmap::fromImage(image).scaled(box, Qt::KeepAspectRatio)` 的尺寸那一半
    /// （`QImage::scaled` 内部问的也是 `QSize::scaled`）。所以这一步**不改变任何几何**，
    /// 只是把"从位图倒推"换成"从文件头算"。
    ///
    /// **收的是框，不是"上限边长"**：卡片的框是 180x120，而"解码上限 180"只是"别整幅解"。
    /// 两者混用会让缩略图比该有的大一圈——实测少了一次 120 的钳制，项高从 128 变成 143，
    /// 而那种差**不报错**：卡片照样画得出来，只是每一行都比原来高、宽高比也不再是卡片要的那个
    /// （`--card-attachments-probe` 的几何清单逮到的正是这一条）。
    ///
    /// 读不出来（文件不在 / 内容坏了）时返回**无效尺寸**——调用方据此跳过这一项，与今天
    /// "解出来是空位图就跳过"是同一条路（`ImageStrip::setItems` 里那个 `continue`）。
    QSize sizeOf(const QString &absolutePath, const QSize &box)
    {
        const QSize source = sourceSize(absolutePath);
        if (!source.isValid() || box.width() <= 0 || box.height() <= 0) {
            return source;
        }
        return source.scaled(box, Qt::KeepAspectRatio);
    }

    /// 要画的那张位图：**第一次问的时候才解**，之后命中备忘。解不开返回空位图。
    ///
    /// 解出来的位图就是 `sizeOf` 报的那个尺寸（同一个 `scaled(box)`），所以"摆"与"画"
    /// 用的是同一个数字——两个口径分家的话，画出来的东西会被拉成另一个比例。
    ///
    /// **应用里的卡片绘制不调用它**（候选 09）：`BoardCardItem::paint()` 走 `request()`，
    /// UI 线程永不等解码器。它保留给编辑卡 / 待存预览 / 单测这些同步使用者。
    QImage get(const QString &absolutePath, const QSize &box);

    /// **异步取**（候选 09：板图片缩略图从 `paint()` 里挪出去）。命中备忘就**当场**回调；
    /// 同一 `(路径, 框)` 已在解时只挂回调（不排第二次解码）；否则排到图片解码线程。
    ///
    /// 返回的 token 交给 `cancel()`。0 = 已经就绪（回调已经调用过了）。
    /// **回调在调用方的线程（UI 线程）上执行**，且只执行一次；取消之后不会再被调用。
    /// 解码线程只产出 `QImage`；写回 `m_images` / `m_sources` 仍在 UI 线程（QCache 不带锁）。
    quint64 request(const QString &absolutePath, const QSize &box, Ready ready);
    /// 取消一次尚未送达的请求（幂等）。只摘掉这一个回调：同一 `(路径, 框)` 还有别的订阅者时
    /// 解码继续；一个订阅者都不剩时，还没开始的那次解码会被跳过。返回是否真的摘掉了。
    bool cancel(quint64 token);

    /// 此刻还有没有在解 / 排队中的图片请求（探针用它等"首帧之后都补上了"再判定）。
    bool busy() const;

    /// 这一层**真解了几张**（探针的判据，不是内部计数给内部看）。
    ///
    /// 架构审查候选 1 要证的正是这件事：**收起时藏起来的那些一张都不该被解**。判据不能靠
    /// "看代码里没有那次调用"，也不能靠时钟（那一段的耗时被控件创建盖住，量不出信噪比）——
    /// 只有"解过几张"是一个**可观察、可断言**的数字：收起态那一拍之后，它应当约等于
    /// **可见张数**，而不是"这一条挂了几个附件"。`--card-attachments-probe` 报它。
    int decodes() const { return m_decodes; }

    /// 其中**在 UI 线程同步解**的那几张（候选 09 的判据）：板卡改走 `request()` 之后，
    /// 单帧绘制里的这个数必须是 0；它不包含编辑卡 / 待存预览的同步 `get()`。
    int syncDecodes() const { return m_syncDecodes; }
    /// `request()` 一共被问了几次（含命中备忘与合并的）——探针报"首帧请求数"。
    int requestedCount() const { return m_requested; }
    /// `cancel()` 真的摘掉了几个尚未送达的回调。
    int cancelledCount() const { return m_cancelled; }

    /// 备忘里此刻有几张解出来的位图（`--debug-timeline-mem` 报它）。
    qsizetype entryCount() const { return m_images.size(); }
    /// 那几张位图一共占多少字节（额度按字节封顶，与 `VideoThumbnailMemo::usedBytes()` 同一条）。
    qsizetype usedBytes() const { return m_images.totalCost(); }
    /// 读过头（只问尺寸、没解像素）的路径数。它随"这一条挂了几张图"增长，与 `entryCount()`
    /// 分开报才能看出"摆"与"画"各占多少。
    qsizetype sourceCount() const { return m_sources.size(); }

    /// 纯解码（不碰备忘）：只缩不放、先读文件头再 `setScaledSize`——与 `get()` 逐字同一条
    /// 像素口径。**解码线程与 UI 线程都可调用**；`sourceSize` 回填读到的原图尺寸（无效 =
    /// 文件读不出来）。备忘的写入仍由调用方在 UI 线程做。
    static QImage decodeBounded(const QString &absolutePath, const QSize &box,
                                QSize *sourceSize = nullptr);

    /// 键 = 绝对路径 + 框：同一个文件在三处（卡片 180×120 / 待存预览 / 编辑卡）要的框不同，
    /// 各自一份——不然一处会把另一处的尺寸当成自己的。异步请求的合并在 .cpp 里用同一个键。
    static QString memoKey(const QString &path, const QSize &box)
    {
        return path + QLatin1Char('\x01') + QString::number(box.width()) + QLatin1Char('x')
               + QString::number(box.height());
    }

private:
    /// 原图尺寸（只读文件头）。**失效的 `QSize` = 读不出来**，也一并记住——否则每建一次卡片
    /// 都会对同一个坏文件再读一次头。
    QSize sourceSize(const QString &absolutePath)
    {
        if (absolutePath.isEmpty()) {
            return QSize();
        }
        if (const QSize *cached = m_sources.object(absolutePath)) {
            return *cached;
        }
        QImageReader reader(absolutePath);
        reader.setAutoTransform(true);
        const QSize size = reader.size();
        rememberSourceSize(absolutePath, size);
        return size;
    }

    /// 把已经读到的原图尺寸记进路径表（成功与失败都记，失败也是"下次别再读头"）。
    void rememberSourceSize(const QString &absolutePath, const QSize &size);
    /// 把解码线程送回来的结果记进备忘。**只在 UI 线程调用**（QCache 不带锁）。
    /// `sourceSize` 无效 = 文件连头都读不出来：只记路径表，不记位图（与同步 `get()` 同一条）。
    void rememberDecoded(const QString &absolutePath, const QSize &box, const QImage &image,
                         const QSize &sourceSize);

    /// 没有外部账本时自己的那一本（应用里由 `MediaCaches` 传进来，三份备忘共用）。
    /// 声明在两张表之前：它要先构造，指针才有意义。
    MediaBudget m_ownBudget;
    /// 原图尺寸（文件头，不解码）。**条数有上限**（`kMaxPathEntries`）：路径表不会再无界。
    BudgetedLruCache<QSize> m_sources;
    /// 解出来的缩略图。额度按**字节**，借的是同一本总账（ADR-0087），不在这里单独封顶。
    BudgetedLruCache<QImage> m_images;
    /// 真解过的张数（`decodes()`）与其中同步解的张数（`syncDecodes()`）。
    int m_decodes = 0;
    int m_syncDecodes = 0;
    /// `request()` / `cancel()` 的探针计数。
    int m_requested = 0;
    int m_cancelled = 0;
    /// 图片解码线程 + 请求合并 / 取消。**第一次真的 request 时才起线程**（没有图片的窗口不付它）。
    /// 声明在两张表之后：析构时它先停线程，缓存随后才没（与 `VideoThumbnailMemo` 同一条）。
    std::shared_ptr<ImageThumbnailLoader> m_loader;
};

} // namespace jiwei
