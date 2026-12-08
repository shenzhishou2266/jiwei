// 缩略图的**呈现控件**：图片（可点 / 可删）与视频（帧或兜底图标 + 时长角标）。
//
// 它原来与输入框、流式布局同住 `windows/timeline_images.h`（已拆开）。现在这个模块只回答"这一格长什么样、多大、点了做什么"：
//   - 尺寸规则与 `FlowLayout` 的摆放是两件事（后者在 `controls/FlowLayout.h`）；
//   - 输入框（粘贴/拖放/听写/长高）是另一件事（在 `controls/TimelineTextEdit.h`）；
//   - 附件的字节与路径又是另一件（在 `windows/AttachmentStore.h`）。
//
// 三处渲染点（时间线卡片、编辑卡/待存预览、分析板卡）共用同一套尺寸与兜底：
// 图片与视频在同一条流式布局里**混排**，尺寸规则一不同，同一行里两种缩略图的基线就会错开。
#pragma once

#include "theme/Theme.h"
#include "windows/video_thumbs.h" // AsyncFrameLoader / FrameCancel：异步抽帧档的类型

#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QSize>
#include <QWidget>

#include <functional>

class QMouseEvent;
class QPaintEvent;
class QPainter;
class QPushButton;
class QResizeEvent;

namespace jiwei
{
namespace thumbnail_widgets
{

/// 可点击的图片标签（点击打开查看器等回调场景）。
class ClickableLabel : public QLabel
{
public:
    explicit ClickableLabel(QWidget *parent = nullptr);

    void setClickHandler(std::function<void()> handler) { m_handler = std::move(handler); }

protected:
    void mousePressEvent(QMouseEvent *event) override;

private:
    std::function<void()> m_handler;
};

/// 圆角底 + 裁剪到圆角的图片（边框圆角会裁子元素）。
///
/// `pixmap` 为空时**只铺底色**（视频"抽不出帧"那一路要的就是这个：一块干净的底板 +
/// 一个图标）。空 pixmap 不能拿去 `drawPixmap`——那会画出一片未初始化的内存。
void paintRoundedThumb(QPainter &painter, const QRect &target, const QPixmap &pixmap,
                       ThemeColor background, int radius);

/// 时间线卡片里的图片（时间线条目里的边框 + Image）：
/// 圆角 8 的底色 + 按等比缩放贴合 maxWidth×maxHeight 的图片，点击打开查看器。
class EntryImageThumb : public QWidget
{
public:
    /// `itemMargin` = 项边距（`外边距 0,0,8,8`）的右/下分量：控件比本体大这么多，
    /// 本体始终落在左上角——与 `RemovableThumb` / `VideoThumb` 同一条尺寸规则。
    /// **只读条**（卡片那一排）用它，`ImageStrip` 在只读档建的图片项就是它。
    EntryImageThumb(const QImage &image, int maxWidth, int maxHeight, ThemeColor background,
                    int radius = 8, int itemMargin = 0, QWidget *parent = nullptr);

    /// **懒解档**：`bodySize` 已经由调用方算好（图片只读文件头），**像素到第一次绘制时才要**。
    /// 于是"看不见的项不解码"是结构事实：收起时 `hide()` 的、滚出视口的，一次 `paintEvent`
    /// 都没有，`load` 也就一次都不被调用。`load` 返回空位图时只铺底色，且**只试一次**。
    EntryImageThumb(const QSize &bodySize, std::function<QImage()> load, int maxWidth,
                    int maxHeight, ThemeColor background, int radius = 8, int itemMargin = 0,
                    QWidget *parent = nullptr);

    void setClickHandler(std::function<void()> handler) { m_clickHandler = std::move(handler); }

    /// 后台小图回来之后换掉占位图（尺寸随新图重算，保留项边距）。
    void setImage(const QImage &image);

protected:
    /// 本体矩形：控件比本体大 m_margin（右侧/下方的项边距），本体始终在左上角。
    QRect bodyRect() const { return QRect(QPoint(0, 0), m_bodySize); }

    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    void finishSetup();
    /// 懒解档那一半：第一次绘制时才问位图（一次性）。
    void ensurePixmap();

    QPixmap m_pixmap;
    ThemeColor m_background = ThemeColor::None;
    int m_radius = 8;
    int m_margin = 0;
    int m_maxWidth = 0;
    int m_maxHeight = 0;
    /// 本体尺寸（控件比它多一个 m_margin 的右/下边距）。
    QSize m_bodySize;
    /// 懒解档"取位图"那一步（空 = 位图已经拿在 `m_pixmap` 里）。
    std::function<QImage()> m_load;
    std::function<void()> m_clickHandler;
};

/// 缩略图 + 右上角红色 × 移除按钮（预览/编辑图片项）。
///
/// 三处写法不同，参数即对应差异（图 150x100 / 120x80 / 180x120，× 20 / 20 / 24）。
/// × 距右上各内缩 4，因此不用布局而是按固定尺寸手动摆放——布局边距会把图片一起推下去。
/// `itemMargin` 预览项的 `外边距 0,0,8,8`：右侧由自身尺寸让出，下方由 sizeHint 让出。
class RemovableThumb : public QWidget
{
public:
    RemovableThumb(const QImage &image, int maxWidth, int maxHeight, QWidget *parent = nullptr,
                   int removeSide = 20, ThemeColor background = ThemeColor::SecondaryBackground,
                   int radius = 8, int removeRadius = 10, int removeFontSize = 12,
                   int removeInset = 4, int itemMargin = 0);

    void setClickHandler(std::function<void()> handler) { m_clickHandler = std::move(handler); }
    void setRemoveHandler(std::function<void()> handler) { m_removeHandler = std::move(handler); }

    /// 后台小图回来之后换掉占位图（尺寸随新图重算；× 按钮按新本体重新摆放）。
    void setImage(const QImage &image);

protected:
    /// 图片本体矩形：控件比本体大 m_margin（右侧/下方的项边距），本体始终在左上角。
    QRect bodyRect() const { return QRect(0, 0, width() - m_margin, height() - m_margin); }

    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    QPixmap m_pixmap;
    ThemeColor m_background = ThemeColor::None;
    int m_radius = 8;
    int m_inset = 4;
    int m_margin = 0; // 项边距的右/下分量（外边距 0,0,8,8）
    int m_maxWidth = 0;
    int m_maxHeight = 0;
    QPushButton *m_remove = nullptr;
    std::function<void()> m_clickHandler;
    std::function<void()> m_removeHandler;
};

/// **视频缩略图**：帧（或兜底图标）+ 右下角时长角标；编辑/预览里再挂一颗 ✕。
///
/// 画什么与多大来自 `windows/video_thumb_paint.h`：分析板卡是另一套控件，但兜底图标、时长
/// 角标、16:9 兜底盒与"有帧时按比例放进框"都读同一份，肉眼才对得上。
///
/// 抽不出帧时本体固定成 16:9 的盒子：图标 + 时长得占住一个缩略图的位置，否则同一行里
/// "有帧的"与"没帧的"一宽一窄，看着像坏了。角上写的时长由调用方给（`--:--` = 还没量出来）。
class VideoThumb : public QWidget
{
public:
    /// **异步抽帧档**（ADR-0084）：本体尺寸由调用方从容器头算好，**帧到第一次绘制时才请求**，
    /// 请求本身不阻塞——第一次画的是"图标 + 时长"，帧回来时回调让这一格 `update()`。
    /// 只读档与可删档都用这一档；可删档建好之后再 `enableRemoveButton()` 挂上 ×。
    VideoThumb(const QSize &bodySize, qint64 durationMs, video_thumbs::AsyncFrameLoader loadFrame,
               ThemeColor background, int radius = 8, int itemMargin = 0,
               QWidget *parent = nullptr);

    /// **同步帧档**（编辑卡 / 待存预览）：帧已经拿在手上，只用来建一次 pixmap，不留在成员里。
    VideoThumb(const QImage &frame, qint64 durationMs, int maxWidth, int maxHeight,
               QWidget *parent = nullptr, int removeSide = 0,
               ThemeColor background = ThemeColor::HoverColor, int radius = 8,
               int removeRadius = 10, int removeFontSize = 12, int removeInset = 4,
               int itemMargin = 0);

    void setClickHandler(std::function<void()> handler) { m_clickHandler = std::move(handler); }
    void setRemoveHandler(std::function<void()> handler) { m_removeHandler = std::move(handler); }

    /// 可删档（编辑卡 / 待存预览）在**异步档**上补那一颗 ×。重复调用是 no-op。
    void enableRemoveButton(int removeSide, int removeRadius = 10, int removeFontSize = 12,
                            int removeInset = 4);

    /// 摘掉**还没送达**的取帧请求（幂等）。控件销毁时自动调用；条目从缩略图条上被移除、
    /// 但控件还要走 `deleteLater` 时，`ImageStrip` 会先调它一次——"取消待存项"因此当场生效。
    void cancelPendingFrame()
    {
        if (m_cancel) {
            m_cancel();
            m_cancel = nullptr;
        }
    }

    /// 控件销毁 / 行退役时把这一笔从队列里摘掉（只摘自己的回调，同一路径还有别的控件在等时
    /// 解码继续）。取消是幂等的：帧已经回来之后调用是 no-op。
    ~VideoThumb() override { cancelPendingFrame(); }

    bool hasFrame() const { return m_hasFrame; }
    /// 本体矩形：控件比本体大 m_margin（右侧/下方的项边距），本体始终在左上角。
    QRect bodyRect() const { return QRect(QPoint(0, 0), m_bodySize); }
    /// 探针要读的值（抽帧成功没有、角上写的什么、真画过几次）挂在**控件属性**上：
    /// 这类控件没有 Q_OBJECT，探针只能按对象名找到 `QWidget *`。

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    /// 异步抽帧档那一半：第一次绘制时**请求**那一帧（一次性；抽不出来就一直是"图标 + 时长"）。
    void requestFrame();
    /// 结果（帧 / 失败 + 时长 + 三档原因）回来了：建 pixmap、更新探针属性、让这一格重绘。
    void applyFrame(const video_thumbs::VideoThumbnail &thumbnail);

    /// 抽到的那一帧**不留在控件里**（只有它建出来的 pixmap 留着）——所以这里只有一个布尔。
    bool m_hasFrame = false;
    QPixmap m_pixmap;
    /// pixmap 已经建好（与 `m_hasFrame` 分开：帧回来但缩成空 pixmap 的极端情形不该重排请求）。
    bool m_pixmapLoaded = false;
    /// 请求已经发出（成功 / 失败都只发一次）。
    bool m_requested = false;
    QSize m_bodySize;
    /// 异步抽帧档的"取那一帧"那一步（发出请求后置空）。
    video_thumbs::AsyncFrameLoader m_asyncLoad;
    /// 取消那一笔还没送达的请求（帧回来 / 控件析构时调用；幂等）。
    video_thumbs::FrameCancel m_cancel;
    qint64 m_durationMs = -1;
    ThemeColor m_background = ThemeColor::None;
    int m_radius = 8;
    int m_inset = 4;
    int m_margin = 0; // 项边距的右/下分量（外边距 0,0,8,8）
    QPushButton *m_remove = nullptr;
    std::function<void()> m_clickHandler;
    std::function<void()> m_removeHandler;
};

} // namespace thumbnail_widgets
} // namespace jiwei
