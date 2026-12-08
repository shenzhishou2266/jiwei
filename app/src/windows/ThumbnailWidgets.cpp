#include "windows/ThumbnailWidgets.h"

#include "durationtext.h"              // formatMediaTime：时长角标（与播放窗同一份口径）
#include "windows/video_thumb_paint.h" // 兜底图标 / 时长角标 / 16:9 兜底盒 / 按帧定尺寸

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QVariant>

#include <utility>

namespace jiwei
{
namespace thumbnail_widgets
{

ClickableLabel::ClickableLabel(QWidget *parent)
    : QLabel(parent)
{
    setCursor(Qt::PointingHandCursor);
}

void ClickableLabel::mousePressEvent(QMouseEvent *event)
{
    QLabel::mousePressEvent(event);
    if (m_handler && event->button() == Qt::LeftButton) {
        m_handler();
    }
}

void paintRoundedThumb(QPainter &painter, const QRect &target, const QPixmap &pixmap,
                       ThemeColor background, int radius)
{
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath body;
    body.addRoundedRect(QRectF(target), radius, radius);
    painter.fillPath(body, Theme::color(background));
    painter.setClipPath(body);
    if (!pixmap.isNull()) {
        painter.drawPixmap(target, pixmap);
    }
}

EntryImageThumb::EntryImageThumb(const QImage &image, int maxWidth, int maxHeight,
                                 ThemeColor background, int radius, int itemMargin,
                                 QWidget *parent)
    : QWidget(parent)
    , m_background(background)
    , m_radius(radius)
    , m_margin(itemMargin)
    , m_maxWidth(maxWidth)
    , m_maxHeight(maxHeight)
{
    // 名字给探针用：卡片"收起时几张、展开后几张"要能数得出（`--card-attachments-probe`）。
    setObjectName(QStringLiteral("jiweiEntryImageThumb"));
    m_pixmap = QPixmap::fromImage(image).scaled(maxWidth, maxHeight, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
    m_bodySize = m_pixmap.size() / m_pixmap.devicePixelRatio();
    finishSetup();
}

EntryImageThumb::EntryImageThumb(const QSize &bodySize, std::function<QImage()> load,
                                 int maxWidth, int maxHeight, ThemeColor background, int radius,
                                 int itemMargin, QWidget *parent)
    : QWidget(parent)
    , m_background(background)
    , m_radius(radius)
    , m_margin(itemMargin)
    , m_maxWidth(maxWidth)
    , m_maxHeight(maxHeight)
    , m_bodySize(bodySize)
    , m_load(std::move(load))
{
    setObjectName(QStringLiteral("jiweiEntryImageThumb"));
    finishSetup();
}

void EntryImageThumb::paintEvent(QPaintEvent *)
{
    ensurePixmap();
    QPainter painter(this);
    const QRect body = bodyRect();
    painter.setClipRect(body);
    paintRoundedThumb(painter, body, m_pixmap, m_background, m_radius);
}

void EntryImageThumb::mousePressEvent(QMouseEvent *event)
{
    if (m_clickHandler && event->button() == Qt::LeftButton
        && bodyRect().contains(event->pos())) {
        m_clickHandler();
    }
    QWidget::mousePressEvent(event);
}

void EntryImageThumb::finishSetup()
{
    setFixedSize(m_bodySize + QSize(m_margin, m_margin));
    setCursor(Qt::PointingHandCursor);
    Theme::onThemeChanged(this, [this]() { update(); });
}

void EntryImageThumb::ensurePixmap()
{
    if (!m_pixmap.isNull() || !m_load || !m_bodySize.isValid()) {
        return;
    }
    const std::function<QImage()> load = std::move(m_load);
    m_load = nullptr;
    const QImage image = load();
    if (image.isNull()) {
        return;
    }
    m_pixmap = QPixmap::fromImage(image).scaled(m_maxWidth, m_maxHeight, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
}

void EntryImageThumb::setImage(const QImage &image)
{
    if (image.isNull()) {
        return;
    }
    m_load = nullptr; // 像素已经来了，懒解档作废
    m_pixmap = QPixmap::fromImage(image).scaled(m_maxWidth, m_maxHeight, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
    m_bodySize = m_pixmap.size() / m_pixmap.devicePixelRatio();
    setFixedSize(m_bodySize + QSize(m_margin, m_margin));
    update();
}

RemovableThumb::RemovableThumb(const QImage &image, int maxWidth, int maxHeight, QWidget *parent,
                               int removeSide, ThemeColor background, int radius,
                               int removeRadius, int removeFontSize, int removeInset,
                               int itemMargin)
    : QWidget(parent)
    , m_background(background)
    , m_radius(radius)
    , m_inset(removeInset)
    , m_margin(itemMargin)
    , m_maxWidth(maxWidth)
    , m_maxHeight(maxHeight)
{
    m_pixmap = QPixmap::fromImage(image).scaled(maxWidth, maxHeight, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
    setFixedSize(m_pixmap.size() / m_pixmap.devicePixelRatio() + QSize(m_margin, m_margin));
    setCursor(Qt::PointingHandCursor);

    m_remove = new QPushButton(QStringLiteral("×"), this);
    m_remove->setFixedSize(removeSide, removeSide);
    m_remove->setCursor(Qt::PointingHandCursor);
    m_remove->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: white; border: none;"
                       " border-radius: %2px; font-size: %3px; font-weight: bold; }"
                       "QPushButton:hover { background-color: %4; }")
            .arg(Theme::color(ThemeColor::StatusRed).name())
            .arg(removeRadius)
            .arg(removeFontSize)
            .arg(Theme::color(ThemeColor::DeepRed).name()));
    connect(m_remove, &QPushButton::clicked, this, [this]() {
        if (m_removeHandler) {
            m_removeHandler();
        }
    });
    Theme::onThemeChanged(this, [this]() { update(); });
}

void RemovableThumb::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    const QRect body = bodyRect();
    painter.setClipRect(body);
    paintRoundedThumb(painter, body, m_pixmap, m_background, m_radius);
}

void RemovableThumb::resizeEvent(QResizeEvent *)
{
    const QRect body = bodyRect();
    m_remove->move(body.right() + 1 - m_inset - m_remove->width(), body.top() + m_inset);
}

void RemovableThumb::setImage(const QImage &image)
{
    if (image.isNull()) {
        return;
    }
    m_pixmap = QPixmap::fromImage(image).scaled(m_maxWidth, m_maxHeight, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
    setFixedSize(m_pixmap.size() / m_pixmap.devicePixelRatio() + QSize(m_margin, m_margin));
    // 尺寸没变时不会走 resizeEvent：× 的位置仍按当前本体摆一次。
    const QRect body = bodyRect();
    m_remove->move(body.right() + 1 - m_inset - m_remove->width(), body.top() + m_inset);
    update();
}

void RemovableThumb::mousePressEvent(QMouseEvent *event)
{
    if (m_clickHandler && event->button() == Qt::LeftButton
        && bodyRect().contains(event->pos())) {
        m_clickHandler();
    }
    QWidget::mousePressEvent(event);
}

VideoThumb::VideoThumb(const QSize &bodySize, qint64 durationMs,
                       video_thumbs::AsyncFrameLoader loadFrame, ThemeColor background, int radius,
                       int itemMargin, QWidget *parent)
    : QWidget(parent)
    , m_bodySize(bodySize)
    , m_asyncLoad(std::move(loadFrame))
    , m_durationMs(durationMs)
    , m_background(background)
    , m_radius(radius)
    , m_margin(itemMargin)
{
    setObjectName(QStringLiteral("jiweiVideoThumb"));
    setProperty("jiweiVideoFrameOk", false); // 帧还没请求/还没回来：探针读它
    setProperty("jiweiVideoSkipReason", QStringLiteral("pending"));
    // 本档**不在 UI 线程抽帧**（决定票 03 的硬约束）：探针据此断言 `sync=0`。
    setProperty("jiweiVideoSync", false);
    setProperty("jiweiVideoBadge", formatMediaTime(m_durationMs));
    setProperty("jiweiVideoDurationMs", m_durationMs);
    // 重绘计数只在探针里挂（候选 06）：见 `probes/ProbeReport.h` 的 `videoThumbPaints()`。
    setFixedSize(m_bodySize + QSize(m_margin, m_margin));
    setCursor(Qt::PointingHandCursor);
    Theme::onThemeChanged(this, [this]() { update(); });
}

VideoThumb::VideoThumb(const QImage &frame, qint64 durationMs, int maxWidth, int maxHeight,
                       QWidget *parent, int removeSide, ThemeColor background, int radius,
                       int removeRadius, int removeFontSize, int removeInset, int itemMargin)
    : QWidget(parent)
    , m_durationMs(durationMs)
    , m_background(background)
    , m_radius(radius)
    , m_inset(removeInset)
    , m_margin(itemMargin)
{
    // 帧只用来建一次 pixmap，**不把它留着**：留着它是同一张位图的又一个持有者，而"要不要画
    // 兜底图标"只需要一个布尔。`m_hasFrame` 单独记。
    m_hasFrame = !frame.isNull();
    if (m_hasFrame) {
        // 尺寸规则与板卡同一条（`video_thumb_paint::videoThumbBodyForFrame`）：先算本体
        // 多大，再按那个大小建 pixmap——不是"先缩一份再看缩出来多大"。
        const QSize bodyPixels = video_thumb_paint::videoThumbBodyForFrame(
            frame.size(), QSize(maxWidth, maxHeight));
        m_pixmap = QPixmap::fromImage(frame).scaled(bodyPixels, Qt::IgnoreAspectRatio,
                                                    Qt::SmoothTransformation);
        m_bodySize = m_pixmap.size() / m_pixmap.devicePixelRatio();
    } else {
        // 兜底盒子：框里放得下的最大 16:9 矩形（与板卡同一份算式）。
        // **不造 pixmap**：它没有内容，画出来只会是一块未初始化的内存。
        m_bodySize = video_thumb_paint::videoThumbFallbackBody(QSize(maxWidth, maxHeight));
        if (!m_bodySize.isValid()) {
            m_bodySize = QSize(1, 1);
        }
    }
    setFixedSize(m_bodySize + QSize(m_margin, m_margin));
    setCursor(Qt::PointingHandCursor);
    // 探针按对象名找它（这类控件没有 Q_OBJECT，`findChild<T*>` 用不了）：
    // "卡片上视频缩略图真的画出来了"那条判据要读到它的几何、抽帧结果与绘制次数。
    setObjectName(QStringLiteral("jiweiVideoThumb"));
    setProperty("jiweiVideoFrameOk", m_hasFrame);
    setProperty("jiweiVideoSkipReason",
                video_thumbs::skipReasonText(m_hasFrame ? video_thumbs::SkipReason::Ok
                                                       : video_thumbs::SkipReason::Failed));
    // 这一档是"当场抽一帧"（编辑卡 / 待存预览）：探针用它区分同步路径。
    setProperty("jiweiVideoSync", true);
    setProperty("jiweiVideoBadge", formatMediaTime(m_durationMs));
    setProperty("jiweiVideoDurationMs", m_durationMs);
    // 重绘计数只在探针里挂（候选 06）：见 `probes/ProbeReport.h` 的 `videoThumbPaints()`。

    if (removeSide > 0) {
        m_remove = new QPushButton(QStringLiteral("×"), this);
        m_remove->setFixedSize(removeSide, removeSide);
        m_remove->setCursor(Qt::PointingHandCursor);
        m_remove->setStyleSheet(
            QStringLiteral("QPushButton { background-color: %1; color: white; border: none;"
                           " border-radius: %2px; font-size: %3px; font-weight: bold; }"
                           "QPushButton:hover { background-color: %4; }")
                .arg(Theme::color(ThemeColor::StatusRed).name())
                .arg(removeRadius)
                .arg(removeFontSize)
                .arg(Theme::color(ThemeColor::DeepRed).name()));
        connect(m_remove, &QPushButton::clicked, this, [this]() {
            if (m_removeHandler) {
                m_removeHandler();
            }
        });
    }
    Theme::onThemeChanged(this, [this]() { update(); });
}

void VideoThumb::enableRemoveButton(int removeSide, int removeRadius, int removeFontSize,
                                    int removeInset)
{
    if (removeSide <= 0 || m_remove != nullptr) {
        return;
    }
    m_inset = removeInset;
    m_remove = new QPushButton(QStringLiteral("×"), this);
    m_remove->setFixedSize(removeSide, removeSide);
    m_remove->setCursor(Qt::PointingHandCursor);
    m_remove->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: white; border: none;"
                       " border-radius: %2px; font-size: %3px; font-weight: bold; }"
                       "QPushButton:hover { background-color: %4; }")
            .arg(Theme::color(ThemeColor::StatusRed).name())
            .arg(removeRadius)
            .arg(removeFontSize)
            .arg(Theme::color(ThemeColor::DeepRed).name()));
    connect(m_remove, &QPushButton::clicked, this, [this]() {
        if (m_removeHandler) {
            m_removeHandler();
        }
    });
    const QRect body = bodyRect();
    m_remove->move(body.right() + 1 - m_inset - m_remove->width(), body.top() + m_inset);
}

void VideoThumb::paintEvent(QPaintEvent *)
{
    // **不在这里等解码器**（ADR-0084）：第一次绘制只发一次请求，立刻画占位
    // （图标 + 时长）；帧回来时回调让这一格 `update()`，下一次绘制才有 pixmap。
    // 请求是幂等的：之后每次重绘走到这里都只是"已经请求过 / 已经有帧"的早退。
    requestFrame();
    // 探针仪表（候选 06）：生产里没有 `jiweiVideoThumbPaints`，这一步只是只读判断，
    // 不再为每一帧写一次动态属性。
    const QVariant paints = property("jiweiVideoThumbPaints");
    if (paints.isValid()) {
        setProperty("jiweiVideoThumbPaints", paints.toInt() + 1);
    }
    QPainter painter(this);
    const QRect body = bodyRect();
    painter.setClipRect(body);
    // 先只铺底色并裁到圆角；帧单独居中画（兜底盒是固定 16:9，帧的真实比例可能不同，
    // 但**盒子尺寸不因帧而变**——列表不会因为帧回来重排）。
    paintRoundedThumb(painter, body, QPixmap(), m_background, m_radius);
    if (!m_pixmap.isNull()) {
        const QSize shown = m_pixmap.size() / m_pixmap.devicePixelRatio();
        const QRect target(body.x() + (body.width() - shown.width()) / 2,
                           body.y() + (body.height() - shown.height()) / 2, shown.width(),
                           shown.height());
        painter.drawPixmap(target, m_pixmap);
    }
    if (!hasFrame()) {
        video_thumb_paint::paintVideoFallbackIcon(painter, body);
    }
    video_thumb_paint::paintMediaTimeBadge(painter, body, m_durationMs);
}

void VideoThumb::resizeEvent(QResizeEvent *)
{
    if (m_remove == nullptr) {
        return;
    }
    const QRect body = bodyRect();
    m_remove->move(body.right() + 1 - m_inset - m_remove->width(), body.top() + m_inset);
}

void VideoThumb::mousePressEvent(QMouseEvent *event)
{
    if (m_clickHandler && event->button() == Qt::LeftButton
        && bodyRect().contains(event->pos())) {
        m_clickHandler();
    }
    QWidget::mousePressEvent(event);
}

void VideoThumb::requestFrame()
{
    if (m_requested || m_pixmapLoaded || m_hasFrame || !m_asyncLoad || !m_bodySize.isValid()) {
        return;
    }
    m_requested = true;
    const QPointer<VideoThumb> self(this);
    m_cancel = m_asyncLoad([self](const video_thumbs::VideoThumbnail &thumbnail) {
        if (self) {
            self->applyFrame(thumbnail);
        }
    });
    m_asyncLoad = nullptr; // 请求已经发出：重绘不再重复排
}

void VideoThumb::applyFrame(const video_thumbs::VideoThumbnail &thumbnail)
{
    m_cancel = nullptr; // 已经送达，不再需要取消
    setProperty("jiweiVideoSkipReason", video_thumbs::skipReasonText(thumbnail.skipReason));
    // 容器头读不出时长（mkv / avi 等）时，解码器报的这个数就是唯一的时长来源；
    // 只补角标文字，**不动控件尺寸**（列表不重排）。
    if (thumbnail.durationMs > 0 && m_durationMs < 0) {
        m_durationMs = thumbnail.durationMs;
        setProperty("jiweiVideoDurationMs", m_durationMs);
        setProperty("jiweiVideoBadge", formatMediaTime(m_durationMs));
    }
    m_hasFrame = thumbnail.hasFrame();
    setProperty("jiweiVideoFrameOk", m_hasFrame);
    if (!m_hasFrame) {
        return; // 抽不出来：照旧画"图标 + 时长"
    }
    m_pixmap = QPixmap::fromImage(thumbnail.frame)
                   .scaled(m_bodySize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_pixmapLoaded = true;
    update();
}

} // namespace thumbnail_widgets
} // namespace jiwei
