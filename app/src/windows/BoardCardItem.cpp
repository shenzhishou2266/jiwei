#include "windows/BoardCardItem.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFontMetrics>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGraphicsProxyWidget>
#include <QGraphicsSceneContextMenuEvent>
#include <QGraphicsSceneHoverEvent>
#include <QGraphicsSceneMouseEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QStyleOptionGraphicsItem>
#include <QTextCursor>
#include <QTextEdit>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <cmath>
#include <functional>
#include <utility>

#include "controls/CardText.h"
#include "controls/HoverEffects.h"
#include "durationtext.h" // formatMediaTime：语音内联播放条与视频角标/播放窗同一份口径
#include "theme/Theme.h"
#include "windows/BoardCardStyle.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardScene.h"
#include "windows/BoardSource.h"
#include "windows/BoardTypography.h"
#include "windows/BoardWriteBack.h"
#include "windows/AttachmentIconPaint.h"
#include "windows/MediaCaches.h"
#include "windows/TimelineRows.h"
#include "windows/AttachmentStore.h"
#include "windows/video_thumb_paint.h" // 与时间线同一份兜底图标 / 时长角标 / 16:9 盒

namespace jiwei
{

namespace
{

/// 收起态正文最多几行（与时间线卡片的 `kCardTextMaxLines` 保持同一条口径）。
constexpr int kBoardCardTextMaxLines = 4;
constexpr qreal kBoardEditorMinHeight = 170.0;
constexpr qreal kBoardEditorMaxHeight = 420.0;
constexpr qreal kBoardEditorChrome = 54.0; // 底部「取消 / 保存」36 + 间距

/// 卡面内边距 / 圆角 / 卡头那一行。与时间线只读卡片同一套比例：16 的内边距在板上
/// 按卡的宽度收到 14，圆角 12，卡头一行 16。
constexpr qreal kCardPad = 14.0;
constexpr qreal kCardRadius = 12.0;
constexpr qreal kEyebrowHeight = 16.0;
constexpr qreal kEyebrowGap = 6.0;
constexpr qreal kEyebrowDot = 6.0;
constexpr qreal kEyebrowDotGap = 7.0;

/// 视频媒体槽：读得出显示尺寸时按比例**吃满卡宽**，最高到这里（再高会把卡片撑得没边）。
constexpr qreal kVideoSlotMinHeight = 96.0;
constexpr qreal kVideoSlotMaxHeight = 240.0;
/// 图片卡缩略图的解码档位（最长边，像素）：卡放大或在高 DPI 屏上要按显示尺寸重新解，
/// 不能再固定解一张 180x120 再拉大。上限是为了不让一张卡一次解出过大的位图。
constexpr int kBoardImageThumbMinSide = 256;
constexpr int kBoardImageThumbStep = 128;
constexpr int kBoardImageThumbMaxSide = 2048;
/// 语音卡的内联播放条：与时间线那一行同一种排法——`[播放/暂停] [0:03 / 1:05] [进度]`。
/// 一整条浅底托住它们，按钮是**图标**（不画实心圆），时间在按钮右边，进度条吃掉剩下的宽度。
/// 卡片上这一条比时间线的行底盘略矮（32 对 36），它下面还要留 8 的行距。
constexpr qreal kVoiceRowHeight = 32.0;
constexpr qreal kVoiceRowGap = 8.0;
constexpr qreal kVoiceButtonSize = 26.0;
constexpr qreal kVoiceRowInset = 8.0;
constexpr qreal kVoiceButtonGap = 8.0;
constexpr qreal kVoiceProgressGap = 8.0;
constexpr qreal kVoiceTimeWidth = 84.0;
constexpr qreal kVoiceMinProgressWidth = 36.0;

/// 时间读数在窄卡上要让位：先把右侧那 84 缩到放得下的宽度；连 60 都不剩就不写读数，
/// 让进度条一直铺到右边（否则时间字会压到左边的播放键上）。
qreal voiceTimeWidthFor(qreal rowWidth)
{
    const qreal room = rowWidth
        - (kVoiceRowInset + kVoiceButtonSize + kVoiceButtonGap + kVoiceProgressGap
           + kVoiceMinProgressWidth + kVoiceRowInset);
    if (room < 60.0) {
        return 0.0; // 连一行 `0:00 / 0:00` 都放不下：读数整块不画
    }
    return qMin(room, kVoiceTimeWidth);
}

/// 探针（ADR-0106）：卡面缓存命中/未命中的可观测计数。
int s_textLayoutBuilds = 0;
int s_thumbnailScales = 0;
int s_layoutComputes = 0;

/// 与 `CardText` 同一条换行口径：任意位置可断，超长英文词也不会横向跑出卡片。
QTextOption boardTextOption()
{
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    return option;
}

void layoutBoardText(QTextLayout &layout, qreal width, Qt::Alignment alignment = Qt::AlignLeft)
{
    QTextOption option = boardTextOption();
    option.setAlignment(alignment);
    layout.setTextOption(option);
    layout.beginLayout();
    qreal y = 0;
    forever {
        QTextLine line = layout.createLine();
        if (!line.isValid()) {
            break;
        }
        line.setLineWidth(qMax<qreal>(1.0, width));
        line.setPosition(QPointF(0, y));
        y += line.height();
    }
    layout.endLayout();
}

/// 时间线那种编辑框：Enter 换行、Ctrl+Enter 保存、Esc 取消。
class BoardNoteEdit : public QTextEdit
{
public:
    using Handler = std::function<void()>;
    explicit BoardNoteEdit(QWidget *parent = nullptr) : QTextEdit(parent) {}

    Handler saveHandler;
    Handler cancelHandler;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape) {
            if (cancelHandler) {
                cancelHandler();
            }
            return;
        }
        if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            && (event->modifiers() & Qt::ControlModifier) != 0) {
            if (saveHandler) {
                saveHandler();
            }
            return;
        }
        QTextEdit::keyPressEvent(event);
    }
};

QString roleLabel(BoardCardRole role)
{
    switch (role) {
    case BoardCardRole::Note: return QStringLiteral("便签");
    case BoardCardRole::Question: return QStringLiteral("问题");
    case BoardCardRole::Hypothesis: return QStringLiteral("假设");
    case BoardCardRole::Conclusion: return QStringLiteral("结论");
    case BoardCardRole::Action: return QStringLiteral("行动");
    }
    return QStringLiteral("便签");
}

QString kindLabel(const BoardCard &card)
{
    switch (card.kind) {
    case BoardCardKind::Note: return roleLabel(card.role);
    case BoardCardKind::Entry: return QStringLiteral("记录");
    case BoardCardKind::Attachment:
        switch (card.sourceKind) {
        case 0: return QStringLiteral("图片");
        case 1: return QStringLiteral("视频");
        case 2: return QStringLiteral("语音");
        default: return QStringLiteral("附件");
        }
    case BoardCardKind::Goal: return QStringLiteral("子目标");
    }
    return QStringLiteral("卡片");
}

QString joinMeta(const QStringList &parts)
{
    QStringList kept;
    for (const QString &part : parts) {
        if (!part.isEmpty()) {
            kept << part;
        }
    }
    return kept.join(QStringLiteral(" · "));
}

QColor stateColor(BoardSourceState state)
{
    return state == BoardSourceState::Unavailable ? QColor(0xF5, 0x9E, 0x0B)
                                                  : Theme::color(ThemeColor::StatusRed);
}

/// 缩放档位按 0.5 一档：220% 与 240% 用同一张缩放缓存，缩放动画不会每一帧都重采样。
qreal quantizedThumbScale(qreal scale)
{
    const qreal clamped = qBound<qreal>(0.5, scale, 4.0);
    return std::ceil(clamped * 2.0) / 2.0;
}

/// 图片缩略图要解的框：按卡上媒体本体的显示尺寸 × 设备像素比 × 当前缩放算，
/// 再按 128 px 台阶取整。同一个卡同一档位只解一次；放大一档才换更大的框。
QSize imageDecodeBox(const QSize &body, qreal deviceScale)
{
    if (!body.isValid() || body.isEmpty()) {
        return QSize();
    }
    const int needed = int(std::ceil(qMax(body.width(), body.height()) * deviceScale));
    const int stepped =
        ((qMax(needed, kBoardImageThumbMinSide) + kBoardImageThumbStep - 1)
         / kBoardImageThumbStep)
        * kBoardImageThumbStep;
    const int side = qBound(kBoardImageThumbMinSide, stepped, kBoardImageThumbMaxSide);
    QSize box = body;
    box.scale(QSize(side, side), Qt::KeepAspectRatio);
    return box;
}

/// 附件还没有画面时不要留一块纯色空白：画一枚**统一的页图标**（图片/视频/语音各有标记），
/// 失败再加一道斜线。与时间线文件行、最小缩放下的附件卡读同一份画法。
void paintAttachmentPlaceholder(QPainter &painter, const QRect &body, int kind,
                                const QString &path, bool failed)
{
    painter.save();
    const qreal side =
        qBound<qreal>(18.0, qMin(body.width(), body.height()) * 0.34, 52.0);
    const QRect iconRect(qRound(body.center().x() - side / 2.0),
                         qRound(body.center().y() - side / 2.0), qRound(side), qRound(side));
    attachment_icon_paint::paintAttachmentIcon(painter, iconRect, kind, path, failed);
    painter.restore();
}

} // namespace

BoardCardItem::BoardCardItem(const BoardCard &card, MediaCaches *media, QString dataPath,
                             QGraphicsItem *parent)
    : QGraphicsObject(parent)
    , m_card(card)
    , m_media(media)
    , m_dataPath(std::move(dataPath))
{
    setFlags(ItemIsSelectable | ItemIsMovable | ItemSendsGeometryChanges);
    setAcceptHoverEvents(true);
    setPos(card.rect.topLeft());
    m_posBeforeChange = pos();
    if (card.kind == BoardCardKind::Attachment && card.sourceKind == AttachmentKind::kImage) {
        setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击查看原图 · 右键更多"));
    } else if (card.kind == BoardCardKind::Attachment
               && card.sourceKind == AttachmentKind::kVideo) {
        setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击独立窗口播放 · 右键更多"));
    } else if (card.kind == BoardCardKind::Attachment
               && card.sourceKind == AttachmentKind::kVoice) {
        setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击播放/暂停 · 右键更多"));
    } else if (card.kind == BoardCardKind::Attachment) {
        setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击打开 · 右键更多"));
    } else {
        setToolTip(QStringLiteral("拖动移动 · 拖右下角改大小 · 双击编辑 · 右键更多"));
    }
    m_cachedHeight = -1;
    readMediaFacts();
    computeLayout();
    if (!m_card.fixedSize) {
        // 首次绘制前就把“按内容量出来的高度”写回卡面，保存时 rect 的高度才是真的。
        m_card.rect.setHeight(m_cachedHeight);
    }
}

BoardCardItem::~BoardCardItem()
{
    if (m_videoToken != 0 && m_media != nullptr) {
        m_media->videos.cancel(m_videoToken);
    }
    if (m_imageToken != 0 && m_media != nullptr) {
        m_media->images.cancel(m_imageToken);
    }
}

int BoardCardItem::debugTextLayoutBuildCount()
{
    return s_textLayoutBuilds;
}

int BoardCardItem::debugThumbnailScaleCount()
{
    return s_thumbnailScales;
}

void BoardCardItem::debugResetPaintCacheCounters()
{
    s_textLayoutBuilds = 0;
    s_thumbnailScales = 0;
}

int BoardCardItem::debugLayoutComputeCount()
{
    return s_layoutComputes;
}

void BoardCardItem::debugResetLayoutComputeCount()
{
    s_layoutComputes = 0;
}

void BoardCardItem::setCard(const BoardCard &card)
{
    const QString oldPath = m_card.sourcePath;
    const int oldKind = m_card.sourceKind;
    const bool wasMissing = m_card.sourceState == BoardSourceState::MissingFile;
    // 高度可能变（附件张数/正文/墓碑提示），位置与选中态不动。
    prepareGeometryChange();
    m_card = card;
    const bool sourceChanged = oldPath != card.sourcePath || oldKind != card.sourceKind;
    if (sourceChanged) {
        resetThumbnail();
        m_mediaFactsRead = false;
        m_videoDisplaySize = QSize();
        m_videoDurationMs = -1;
        m_voiceDurationMs = -1;
        // 换了一条媒体：上一段记住的模型时长/续播位置不能带到新文件上。
        m_voiceModelDurationMs = -1;
        m_voicePositionMs = 0;
        m_voicePlaying = false;
        m_videoPositionMs = 0;
        m_videoModelDurationMs = -1;
        m_videoPlaying = false;
        readMediaFacts();
    }
    // 只有真的影响布局的字段变了才重排：来源刷新常把整份快照交回来，
    // 但位置/色调/日期这类不进入高度的字段不该让 500 张卡各排一遍正文。
    const quint64 nextKey = computeLayoutKey();
    if (m_cachedHeight < 0.0 || nextKey != m_layoutKey) {
        invalidateLayout();
        computeLayout();
    }
    if (!m_card.fixedSize) {
        // 即使跳过了重排，非固定卡的高度仍以缓存为准（与改动前同一口径）。
        m_card.rect.setHeight(m_cachedHeight);
    }
    if (!sourceChanged
        && (wasMissing && card.sourceState != BoardSourceState::MissingFile)) {
        resetThumbnail();
    }
    update();
}

void BoardCardItem::setExpanded(bool expanded)
{
    if (m_card.expanded == expanded) {
        return;
    }
    prepareGeometryChange();
    m_card.expanded = expanded;
    invalidateLayout();
    computeLayout();
    if (!m_card.fixedSize) {
        m_card.rect.setHeight(m_cachedHeight);
    }
    update();
}

void BoardCardItem::setDataPath(const QString &dataPath)
{
    if (m_dataPath == dataPath) {
        return;
    }
    m_dataPath = dataPath;
    resetThumbnail();
    m_mediaFactsRead = false;
    m_videoDisplaySize = QSize();
    m_videoDurationMs = -1;
    m_voiceDurationMs = -1;
    m_voiceModelDurationMs = -1;
    m_voicePositionMs = 0;
    m_videoPositionMs = 0;
    m_videoModelDurationMs = -1;
    m_videoPlaying = false;
    readMediaFacts();
    invalidateLayout();
    update();
}

void BoardCardItem::setPlaybackState(bool active, bool pictureVisible, qint64 positionMs,
                                     qint64 durationMs, bool playing)
{
    positionMs = qMax<qint64>(0, positionMs);
    const bool durationChanged = durationMs > 0 && m_videoModelDurationMs != durationMs;
    const bool activityChanged = m_playbackActive != active;
    const bool pictureChanged = m_pictureVisible != pictureVisible;
    const bool playingChanged = m_videoPlaying != playing;
    const bool positionChanged = m_videoPositionMs != positionMs;
    // 位置只在**没在播**时进入卡面（续播点 / 底部进度线）；在播时位置归浮层控制条。
    // 所以“画面可见的在播视频”收到位置 tick 时像素不变——只记账，不 update()。
    const bool faceChanged = activityChanged || pictureChanged || durationChanged
        || playingChanged || (!active && positionChanged);
    if (!faceChanged && !positionChanged) {
        return;
    }
    m_playbackActive = active;
    m_pictureVisible = pictureVisible;
    m_videoPlaying = playing;
    m_videoPositionMs = positionMs;
    if (durationMs > 0) {
        m_videoModelDurationMs = durationMs;
    }
    // 呼吸点只在该动的时候转：视频画面已经显示在卡上时，「正在播」保持静态，
    // 不再用 110ms 的整卡重绘去喂一个点；画面让位（占位文案）时才呼吸。
    const bool animateBadge = m_playbackActive && playbackBadgeVisible()
        && (m_card.sourceKind == AttachmentKind::kVoice || !m_pictureVisible);
    if (animateBadge) {
        if (m_liveTimer == nullptr) {
            m_liveTimer = new QTimer(this);
            m_liveTimer->setInterval(110);
            connect(m_liveTimer, &QTimer::timeout, this, [this]() {
                if (!playbackBadgeVisible()) {
                    m_liveTimer->stop();
                    m_livePhase = 0;
                    return;
                }
                m_livePhase = (m_livePhase + 1) % 8;
                update();
            });
        }
        if (!m_liveTimer->isActive()) {
            m_liveTimer->start();
        }
    } else {
        if (m_liveTimer != nullptr) {
            m_liveTimer->stop();
        }
        m_livePhase = 0;
    }
    if (faceChanged) {
        update();
        emit contentChanged();
    }
}

void BoardCardItem::setVoicePlayback(bool playing, qint64 positionMs, qint64 durationMs)
{
    const bool durationChanged = durationMs > 0 && m_voiceModelDurationMs != durationMs;
    const bool playingChanged = m_voicePlaying != playing;
    const bool positionChanged = m_voicePositionMs != positionMs;
    if (!playingChanged && !positionChanged && !durationChanged) {
        return;
    }
    m_voicePlaying = playing;
    m_voicePositionMs = qMax<qint64>(0, positionMs);
    // 时长只进不退：切走时模型给 `-1`（不是当前那一条），但卡面已经量到过的那一份
    // 要留着——否则暂停卡会写成 `0:03 / --:--`，进度也没有比例。
    if (durationMs > 0) {
        m_voiceModelDurationMs = durationMs;
    }
    // 进度条要跟着位置走，所以位置 tick 仍然 update()；但只有“开始/暂停/换时长”
    // 才推进 content revision，别让播放动画去喂整场景快照。
    update();
    if (playingChanged || durationChanged) {
        emit contentChanged();
    }
}

void BoardCardItem::setLastVideoFrame(const QImage &frame, qint64 positionMs)
{
    if (frame.isNull() || m_card.kind != BoardCardKind::Attachment
        || m_card.sourceKind != AttachmentKind::kVideo) {
        return;
    }
    QImage poster = frame;
    // 卡面最多按卡宽画到几百像素；留一张 1080p 原帧只为当缩略图，几十张卡就把内存吃回去了。
    if (poster.width() > 560) {
        poster = poster.scaled(560, 10000, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    m_lastVideoFrame = poster;
    if (positionMs >= 0) {
        m_videoPositionMs = positionMs;
    }
    // 缩略图缓存按 cacheKey 失效；换了 poster 后下一次重绘会重新缩放。
    m_scaledThumbnail = QImage();
    m_scaledThumbnailSize = QSize();
    m_scaledThumbnailKey = 0;
    update();
    emit contentChanged();
}

void BoardCardItem::setLinkSource(bool source)
{
    if (m_linkSource == source) {
        return;
    }
    m_linkSource = source;
    update();
}

bool BoardCardItem::hasEyebrow() const
{
    // 普通便签不占卡头：一张只有正文的白卡，才是时间线卡片那种读感。
    if (m_card.kind == BoardCardKind::Note && m_card.role == BoardCardRole::Note) {
        return false;
    }
    return true;
}

QString BoardCardItem::eyebrowText() const
{
    switch (m_card.kind) {
    case BoardCardKind::Note:
        return m_card.role == BoardCardRole::Note ? QString() : roleLabel(m_card.role);
    case BoardCardKind::Entry:
        return m_card.snapshot.date.isEmpty() ? QStringLiteral("记录") : m_card.snapshot.date;
    case BoardCardKind::Attachment:
        return boardAttachmentKindLabel(m_card.sourceKind);
    case BoardCardKind::Goal:
        return QStringLiteral("子目标");
    }
    return QString();
}

QColor BoardCardItem::eyebrowInk() const
{
    // 角色是这张卡自己的判断，用角色色；日期/来源类型是辅助信息，保持灰色。
    if (m_card.kind == BoardCardKind::Note && m_card.role != BoardCardRole::Note) {
        return roleColor();
    }
    return board_type::mutedInk();
}

qreal BoardCardItem::headerHeight() const
{
    if (!hasEyebrow()) {
        return kCardPad;
    }
    return kCardPad + kEyebrowHeight + kEyebrowGap;
}

qreal BoardCardItem::cardWidth() const
{
    return qMax<qreal>(kBoardCardMinWidth, m_card.rect.width());
}

QRectF BoardCardItem::boundingRect() const
{
    if (m_cachedHeight < 0.0) {
        computeLayout();
    }
    return QRectF(0, 0, cardWidth(), m_cachedHeight);
}

void BoardCardItem::invalidateLayout()
{
    m_cachedHeight = -1.0;
    m_bodyTextHeight = 0.0;
    m_contentHeight = 0.0;
    m_shownText.clear();
    m_toggleVisible = false;
    m_toggleRect = QRectF();
    m_layoutKey = 0;
    invalidateFaceCache();
}

void BoardCardItem::invalidateFaceCache() const
{
    m_textLayout.reset();
    m_textLayoutText.clear();
    m_textLayoutWidth = -1.0;
    m_textLayoutDark = Theme::isDark();
}

const QTextLayout &BoardCardItem::bodyTextLayout() const
{
    const qreal width = qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad);
    const QFont font = board_card_style::textFont(m_card);
    const Qt::Alignment alignment = board_card_style::textAlignment(m_card);
    const bool dark = Theme::isDark();
    if (m_textLayout == nullptr || m_textLayoutText != m_shownText
        || m_textLayoutWidth != width || m_textLayoutFont != font
        || m_textLayoutAlignment != alignment || m_textLayoutDark != dark) {
        ++s_textLayoutBuilds;
        m_textLayout = std::make_unique<QTextLayout>(m_shownText, font);
        layoutBoardText(*m_textLayout, width, alignment);
        m_textLayoutText = m_shownText;
        m_textLayoutFont = font;
        m_textLayoutWidth = width;
        m_textLayoutAlignment = alignment;
        m_textLayoutDark = dark;
    }
    return *m_textLayout;
}

QRectF BoardCardItem::resizeHandleRect() const
{
    return boardResizeHandleRect(boundingRect());
}

QRectF BoardCardItem::toggleRect() const
{
    if (m_cachedHeight < 0.0) {
        computeLayout();
    }
    return m_toggleRect;
}

bool BoardCardItem::isThumbnailKind() const
{
    return m_card.kind == BoardCardKind::Attachment && isThumbnailAttachmentKind(m_card.sourceKind);
}

bool BoardCardItem::hasThumbnail() const
{
    return isThumbnailKind() && m_card.sourceState != BoardSourceState::MissingFile
        && !m_card.sourcePath.isEmpty();
}

qreal BoardCardItem::thumbnailSlotHeight() const
{
    if (m_card.kind != BoardCardKind::Attachment
        || m_card.sourceKind != AttachmentKind::kVideo) {
        return 96.0;
    }
    // 视频：按显示比例把卡宽用满（16:10 的视频以前被 96 的高度压成一条，画面自然又小又糊）。
    // 帧的尺寸与容器头同一个比例；帧还没回来时用容器头的显示尺寸，读不出才回 16:9。
    const QSize aspect = !m_lastVideoFrame.isNull()
                             ? m_lastVideoFrame.size()
                             : (m_videoDisplaySize.isValid()
                                    ? m_videoDisplaySize
                                    : (!m_thumbnail.isNull() ? m_thumbnail.size()
                                                             : QSize(16, 9)));
    if (!aspect.isValid() || aspect.width() <= 0) {
        return kVideoSlotMinHeight;
    }
    qreal height = qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad) * aspect.height()
        / aspect.width();
    // 固定尺寸的卡：不把媒体槽撑到把标题/meta 挤没。
    if (m_card.fixedSize) {
        const qreal room = m_card.rect.height() - headerHeight() - 4.0 - metaBottom()
                           - board_type::kCardTitle - 6.0;
        height = qMin(height, qMax<qreal>(kVideoSlotMinHeight, room));
    }
    return qBound(kVideoSlotMinHeight, height, kVideoSlotMaxHeight);
}

QRectF BoardCardItem::thumbnailRect() const
{
    return QRectF(kCardPad, headerHeight(), qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad),
                  thumbnailSlotHeight());
}

QRectF BoardCardItem::thumbnailBodyRect() const
{
    const QRectF slot = thumbnailRect();
    const QSize slotSize = slot.size().toSize();
    const bool video = m_card.kind == BoardCardKind::Attachment
        && m_card.sourceKind == AttachmentKind::kVideo;
    QSize bodySize;
    if (!m_lastVideoFrame.isNull()) {
        // 停了/切走的视频按最后一帧的比例摆；这就是用户最后看到的那一块画面。
        bodySize = video_thumb_paint::videoThumbBodyForFrame(m_lastVideoFrame.size(), slotSize);
    } else if (!m_thumbnail.isNull()) {
        bodySize = video_thumb_paint::videoThumbBodyForFrame(m_thumbnail.size(), slotSize);
    } else if (video) {
        // 没有帧时用**容器头的显示尺寸**定比例（16:10 的视频不要被当成 16:9 的盒子）；
        // 读不出才回落 16:9。
        const QSize aspect = m_videoDisplaySize.isValid() ? m_videoDisplaySize : QSize(16, 9);
        bodySize = video_thumb_paint::videoThumbBodyForFrame(aspect, slotSize);
    } else {
        bodySize = slotSize;
    }
    if (!bodySize.isValid()) {
        bodySize = slotSize;
    }
    return QRectF(slot.x() + (slot.width() - bodySize.width()) / 2.0,
                  slot.y() + (slot.height() - bodySize.height()) / 2.0,
                  bodySize.width(), bodySize.height());
}

QRectF BoardCardItem::playButtonRect() const
{
    // 播放键缩到媒体本体右上角的一枚小圆钮：暂停/切走时用户常常是在看画面，
    // 中间那颗大播放三角会把最想看的区域挡住。右上角不与左上续播角标、右下时长冲突。
    const QRectF body = thumbnailBodyRect();
    const qreal size = qBound<qreal>(24.0, qMin(body.width(), body.height()) * 0.24, 30.0);
    return QRectF(body.right() - size - 6.0, body.top() + 6.0, size, size);
}

bool BoardCardItem::isVoiceCard() const
{
    return m_card.kind == BoardCardKind::Attachment
        && m_card.sourceKind == AttachmentKind::kVoice;
}

bool BoardCardItem::hasVoicePlayer() const
{
    return isVoiceCard() && m_card.sourceState != BoardSourceState::MissingFile
        && !m_card.sourcePath.isEmpty();
}

bool BoardCardItem::playbackBadgeVisible() const
{
    if (!m_playbackActive) {
        return false;
    }
    // 语音卡没有画面，靠这枚签表示"在响"——所以它只该在**真的在放**时亮；
    // 暂停/放完还亮着"正在播"，点一下又变，会让人以为卡片状态在乱跳。
    if (m_card.sourceKind == AttachmentKind::kVoice) {
        return m_voicePlaying;
    }
    // 视频正常播放时也显示「正在播」：用户要的是“看得到它现在在响”，不是在
    // 画面让位时才补一个标记。暂停/只停在续播点时不亮。
    return m_videoPlaying;
}

QRectF BoardCardItem::voiceRowRect() const
{
    if (!hasVoicePlayer()) {
        return QRectF();
    }
    if (m_cachedHeight < 0.0) {
        computeLayout();
    }
    const qreal top = contentTop();
    // 固定尺寸的卡如果连一行播放条都放不下：贴着 meta 上方画，宁可压住一点正文也不画到卡外。
    const qreal metaTop = boundingRect().height() - metaBottom();
    const qreal y = qMin(top, qMax<qreal>(0.0, metaTop - kVoiceRowHeight));
    return QRectF(kCardPad, y, qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad), kVoiceRowHeight);
}

QRectF BoardCardItem::voicePlayButtonRect() const
{
    const QRectF row = voiceRowRect();
    if (row.isEmpty()) {
        return QRectF();
    }
    return QRectF(row.left() + kVoiceRowInset, row.center().y() - kVoiceButtonSize / 2.0,
                  kVoiceButtonSize, kVoiceButtonSize);
}

QRectF BoardCardItem::voiceTimeRect() const
{
    const QRectF row = voiceRowRect();
    if (row.isEmpty()) {
        return QRectF();
    }
    const qreal timeWidth = voiceTimeWidthFor(row.width());
    if (timeWidth <= 0.0) {
        return QRectF();
    }
    const QRectF button = voicePlayButtonRect();
    return QRectF(button.right() + kVoiceButtonGap, row.top(), timeWidth, row.height());
}

QRectF BoardCardItem::voiceProgressRect() const
{
    const QRectF row = voiceRowRect();
    if (row.isEmpty()) {
        return QRectF();
    }
    const QRectF button = voicePlayButtonRect();
    const QRectF time = voiceTimeRect();
    const qreal left = time.isEmpty() ? button.right() + kVoiceButtonGap
                                      : time.right() + kVoiceProgressGap;
    const qreal right = row.right() - kVoiceRowInset;
    // 命中区做成 16 高（轨道只有 4 高）：比时间线的滑块带更好按，也不会压到按钮。
    return QRectF(left, row.center().y() - 8.0, qMax<qreal>(0.0, right - left), 16.0);
}

qint64 BoardCardItem::voiceSeekValueAt(qreal x) const
{
    const QRectF track = voiceProgressRect();
    const qint64 durationMs =
        m_voiceModelDurationMs > 0 ? m_voiceModelDurationMs : m_voiceDurationMs;
    if (track.width() <= 0.0 || durationMs <= 0) {
        return 0;
    }
    const qreal ratio = qBound(0.0, (x - track.left()) / track.width(), 1.0);
    return qint64(qRound(ratio * qreal(durationMs)));
}

void BoardCardItem::paintVoicePlayer(QPainter *painter) const
{
    const QRectF row = voiceRowRect();
    if (row.isEmpty()) {
        return;
    }
    const QColor accent = Theme::color(ThemeColor::AccentColor);
    const QColor muted = Theme::current().textSecondary;
    const QColor trackColor = Theme::color(ThemeColor::BorderColor);
    const QRectF button = voicePlayButtonRect();
    const bool playing = m_voicePlaying;
    // 播放模型量到的时长比容器头更准（与时间线语音条同一条）；没有时回落到挂卡时那一读。
    const qint64 durationMs =
        m_voiceModelDurationMs > 0 ? m_voiceModelDurationMs : m_voiceDurationMs;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);

    // 一整条浅底，把「播放键 + 读数 + 进度」收成一块，不再散在卡面里。
    painter->setBrush(Theme::color(ThemeColor::HoverColor));
    painter->drawRoundedRect(row, 9.0, 9.0);

    // 播放/暂停：**只画图标**，与时间线语音条同一形态（▶ / ⏸，不放实心圆）。
    // 在放时用强调色，停着用次级色——"哪一条在响"只由这一颗图标表达。
    const QPointF center = button.center();
    painter->setPen(Qt::NoPen);
    painter->setBrush(playing ? accent : muted);
    if (playing) {
        const qreal barWidth = 2.8;
        const qreal barHeight = 10.0;
        painter->drawRoundedRect(QRectF(center.x() - 4.4, center.y() - barHeight / 2.0, barWidth,
                                        barHeight),
                                 1.2, 1.2);
        painter->drawRoundedRect(QRectF(center.x() + 1.6, center.y() - barHeight / 2.0, barWidth,
                                        barHeight),
                                 1.2, 1.2);
    } else {
        QPainterPath play;
        play.moveTo(center.x() - 3.6, center.y() - 5.6);
        play.lineTo(center.x() + 6.2, center.y());
        play.lineTo(center.x() - 3.6, center.y() + 5.6);
        play.closeSubpath();
        painter->drawPath(play);
    }

    // 时间：`0:03 / 1:05`（与播放窗、时间线语音条同一份 `formatMediaTime`）。
    // 读数与滑块是**两回事**（与 `SeekSlider` 同一条）：拖动时读数跟手指走；只悬停时
    // 读数跟鼠标走，但**滑块仍停在真的播放位置**——否则鼠标一停，进度就冻在那里，
    // 拖动松手后看起来像"没定位/卡住了"。
    const qint64 labelMs = m_voiceDragging
        ? m_voiceDragMs
        : (m_voiceHoverMs >= 0 ? m_voiceHoverMs : m_voicePositionMs);
    const qint64 progressMs = m_voiceDragging ? m_voiceDragMs : m_voicePositionMs;
    const QRectF time = voiceTimeRect();
    if (!time.isEmpty()) {
        painter->setFont(board_type::font(11));
        // 拖动时把读数染成强调色：进度条旁边没有气泡的地方，这一处就是"拖到哪了"的提示。
        painter->setPen(m_voiceDragging ? accent : muted);
        const QString timeText = QStringLiteral("%1 / %2")
                                     .arg(formatMediaTime(labelMs), formatMediaTime(durationMs));
        painter->drawText(time, Qt::AlignVCenter | Qt::AlignLeft, timeText);
    }

    // 进度：底轨 + 已播部分 + 当前位置的圆点（拖得动这件事要看得出）。
    const QRectF track = voiceProgressRect();
    const qreal trackHeight = 4.0;
    const QRectF groove(track.left(), track.center().y() - trackHeight / 2.0, track.width(),
                        trackHeight);
    painter->setPen(Qt::NoPen);
    painter->setBrush(trackColor);
    painter->drawRoundedRect(groove, trackHeight / 2.0, trackHeight / 2.0);
    if (durationMs > 0 && groove.width() > 0.0) {
        const qreal ratio = qBound(0.0, qreal(progressMs) / qreal(durationMs), 1.0);
        painter->setBrush(accent);
        painter->drawRoundedRect(QRectF(groove.left(), groove.top(), groove.width() * ratio,
                                        groove.height()),
                                 trackHeight / 2.0, trackHeight / 2.0);
        const qreal handleRadius = qMin<qreal>(4.0, groove.width() / 2.0);
        const qreal handleX = qBound(groove.left() + handleRadius,
                                     groove.left() + groove.width() * ratio,
                                     groove.right() - handleRadius);
        painter->setBrush(accent);
        painter->drawEllipse(QPointF(handleX, groove.center().y()), handleRadius, handleRadius);

        // 拖动读数：与视频控制条同一种小气泡，贴在进度条上方跟着手指走。
        if (m_voiceDragging) {
            QFont readoutFont = board_type::font(11);
            painter->setFont(readoutFont);
            const QString readout = formatMediaTime(progressMs);
            const QFontMetricsF metrics(readoutFont);
            const qreal bubbleWidth = metrics.horizontalAdvance(readout) + 14.0;
            const qreal bubbleHeight = 18.0;
            const qreal bubbleX = qBound(row.left(), handleX - bubbleWidth / 2.0,
                                         qMax<qreal>(row.left(), row.right() - bubbleWidth));
            const qreal bubbleY = qMax<qreal>(0.0, row.top() - bubbleHeight - 2.0);
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor(0, 0, 0, 215));
            painter->drawRoundedRect(QRectF(bubbleX, bubbleY, bubbleWidth, bubbleHeight), 5.0,
                                     5.0);
            painter->setPen(QColor(255, 255, 255, 240));
            painter->drawText(QRectF(bubbleX, bubbleY, bubbleWidth, bubbleHeight),
                              Qt::AlignCenter, readout);
        }
    }
    painter->restore();
}

qreal BoardCardItem::titleTop() const
{
    qreal top = headerHeight();
    if (hasThumbnail()) {
        top += thumbnailRect().height() + 8.0;
    }
    return top;
}

qreal BoardCardItem::contentTop() const
{
    const QFontMetrics titleMetrics(board_type::font(board_type::kCardTitle, QFont::DemiBold));
    qreal top = titleTop();
    if (!displayTitle().isEmpty()) {
        top += titleMetrics.height() + 5.0;
    }
    return top;
}

qreal BoardCardItem::metaBottom() const
{
    const QFontMetrics metrics(board_type::font(board_type::kLabel));
    qreal bottom = kCardPad;
    if (!metaText().isEmpty()) {
        bottom += metrics.height() + 5.0;
    }
    return bottom;
}

QString BoardCardItem::displayTitle() const
{
    return m_card.kind == BoardCardKind::Note ? QString() : m_card.snapshot.title;
}

QString BoardCardItem::displayText() const
{
    if (!m_card.text.isEmpty()) {
        return m_card.text;
    }
    if (m_card.kind != BoardCardKind::Note) {
        return m_card.snapshot.text;
    }
    return QString();
}

QString BoardCardItem::badgeText() const
{
    if (!m_card.label.isEmpty()) {
        return m_card.label;
    }
    return kindLabel(m_card);
}

QString BoardCardItem::lowZoomPreviewText(bool *hasContent) const
{
    const QString title = displayTitle();
    const QString body = displayText().simplified();
    if (hasContent != nullptr) {
        *hasContent = !title.isEmpty() || !body.isEmpty();
    }
    if (!title.isEmpty()) {
        return title;
    }
    if (!body.isEmpty()) {
        return body;
    }
    // 真的一张空卡（还没写字的便签）：至少写出它是哪一类，别让全览看起来全是空框。
    return badgeText();
}

void BoardCardItem::paintLowZoomPreview(QPainter *painter, qreal lod, const QRectF &area) const
{
    if (painter == nullptr || lod <= 0.0 || area.width() < 12.0 || area.height() < 8.0) {
        return;
    }
    bool hasContent = false;
    const QString preview = lowZoomPreviewText(&hasContent);
    if (preview.isEmpty()) {
        return;
    }
    // 卡片几何按比例，只有这一行不跟比例：字号 = 10px / lod。
    // 25% 时场景字号 40px，回到屏幕上仍是 10px；否则 12px 正文只剩 3px，全览必然像空卡。
    constexpr int kLowZoomPreviewPx = 10;
    const int scenePx = qBound(
        kLowZoomPreviewPx, int(std::lround(qreal(kLowZoomPreviewPx) / lod)), 160);
    const QFont previewFont = board_type::font(scenePx);
    const QFontMetricsF metrics(previewFont);
    const QString shown =
        metrics.elidedText(preview.left(24), Qt::ElideRight, int(area.width()));
    painter->save();
    painter->setRenderHint(QPainter::TextAntialiasing, true);
    painter->setFont(previewFont);
    painter->setPen(hasContent ? Theme::color(ThemeColor::TextSecondary)
                               : board_type::mutedInk());
    painter->drawText(area, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, shown);
    painter->restore();
}

void BoardCardItem::paintCompactAttachmentCard(QPainter *painter, const QRectF &rect,
                                               qreal lod) const
{
    if (painter == nullptr || m_card.kind != BoardCardKind::Attachment || rect.width() < 12.0
        || rect.height() < 12.0) {
        return;
    }

    const QRectF body = rect.adjusted(1.0, 1.0, -1.0, -1.0);
    // 字号按屏幕像素保底：25% 全览下也有 9px，不会缩成看不见的一行。
    const int scenePx = qBound(9, int(std::lround(9.0 / qMax<qreal>(0.01, lod))), 160);
    const QFont font = board_type::font(scenePx);
    const QFontMetricsF metrics(font);
    const bool missing = m_card.sourceState != BoardSourceState::Live;

    // 时长只对视频/语音有意义；图片与其它文件留空。
    qint64 duration = -1;
    if (m_card.sourceKind == AttachmentKind::kVideo) {
        duration = m_videoModelDurationMs > 0 ? m_videoModelDurationMs : m_videoDurationMs;
    } else if (isVoiceCard()) {
        duration = m_voiceModelDurationMs > 0 ? m_voiceModelDurationMs : m_voiceDurationMs;
    }
    const QString durationText = duration > 0 ? formatMediaTime(duration) : QString();
    const qreal stripH = metrics.height() + 6.0;

    painter->save();
    QPainterPath clip;
    clip.addRoundedRect(body, kCardRadius - 2.0, kCardRadius - 2.0);
    painter->setClipPath(clip);

    // 最小缩放统一画"页 + 类别标记"，与时间线的文件行同一个图标家族；
    // 不再用大三角 / 波形（它们和应用的其它图标不是一套）。
    //
    // 高卡（图片/视频/语音，媒体槽把卡撑高了）：图标在上、文件名+时长在下；
    // 矮卡（其它文件常常是一行标题那么高）：图标在左、文件名在右，像时间线的文件行，
    // 否则图标会被压成屏幕上的一个小点。
    const qreal durationW =
        durationText.isEmpty() ? 0.0 : metrics.horizontalAdvance(durationText) + 6.0;
    const bool stacked = body.height() >= stripH * 2.0 + 10.0;
    QRectF titleRect;
    QRectF durationRect;
    if (stacked) {
        const QRectF iconArea(body.left(), body.top(), body.width(),
                              qMax<qreal>(8.0, body.height() - stripH));
        const qreal side = qMin(iconArea.width() * 0.48, iconArea.height() * 0.82);
        if (side >= 8.0) {
            const QRect iconRect(qRound(iconArea.center().x() - side / 2.0),
                                 qRound(iconArea.center().y() - side / 2.0), qRound(side),
                                 qRound(side));
            attachment_icon_paint::paintAttachmentIcon(*painter, iconRect, m_card.sourceKind,
                                                       m_card.sourcePath, missing);
        }
        titleRect = QRectF(body.left() + 4.0, body.bottom() - stripH,
                           qMax<qreal>(0.0, body.width() - durationW - 8.0), stripH);
        durationRect = QRectF(body.right() - durationW - 4.0, titleRect.top(), durationW,
                              stripH);
    } else {
        const qreal iconSide = qBound<qreal>(8.0, qMin(body.height() - 4.0, body.width() * 0.34),
                                             body.height());
        const QRect iconRect(qRound(body.left() + 2.0),
                             qRound(body.center().y() - iconSide / 2.0), qRound(iconSide),
                             qRound(iconSide));
        attachment_icon_paint::paintAttachmentIcon(*painter, iconRect, m_card.sourceKind,
                                                   m_card.sourcePath, missing);
        titleRect = QRectF(iconRect.right() + 4.0, body.top(),
                           qMax<qreal>(0.0,
                                       body.width() - iconRect.width() - durationW - 10.0),
                           body.height());
        durationRect = QRectF(body.right() - durationW - 4.0, body.top(), durationW,
                              body.height());
    }

    // 文件名 + 时长。与文件行一样用文字色，不再铺一条深色底。
    painter->setFont(font);
    painter->setPen(missing ? stateColor(m_card.sourceState)
                            : Theme::color(ThemeColor::TextSecondary));
    const QString title =
        metrics.elidedText(displayTitle(), Qt::ElideRight, int(titleRect.width()));
    painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, title);
    if (!durationText.isEmpty()) {
        painter->setPen(Theme::color(ThemeColor::TextTertiary));
        painter->drawText(durationRect, Qt::AlignRight | Qt::AlignVCenter | Qt::TextSingleLine,
                          durationText);
    }
    painter->restore();
}

QString BoardCardItem::metaText() const
{
    switch (m_card.kind) {
    case BoardCardKind::Note:
        if (m_card.writeBack.kind == BoardWriteBackKind::None) {
            return QString();
        }
        return boardHasUnwrittenChange(m_card)
            ? QStringLiteral("有未写回的修改")
            : QStringLiteral("已写入 · %1").arg(m_card.writeBack.label);
    case BoardCardKind::Entry:
        // 日期已经写在卡头（与时间线卡片的时间戳同一个位置）；底下只留附件数。
        return m_card.snapshot.attachmentCount > 0
            ? QStringLiteral("%1 个附件").arg(m_card.snapshot.attachmentCount)
            : QString();
    case BoardCardKind::Attachment: {
        // 语音卡的时长已经在播放条里（`0:00 / 0:15`），再在底下写一遍「语音 · 0:15」
        // 只是重复；来源状态由卡头右侧表达，不在这里复述。
        if (m_card.sourceKind == AttachmentKind::kVoice) {
            return QString();
        }
        // 卡头已经写了「图片 / 视频 / 语音」，底部不再重复这一档：只留下时长/缺失那一截。
        const QString kind = boardAttachmentKindLabel(m_card.sourceKind);
        QString meta = m_card.snapshot.meta;
        if (meta == kind) {
            return QString();
        }
        if (meta.startsWith(kind + QStringLiteral(" · "))) {
            meta.remove(0, kind.size() + 3);
        }
        return meta;
    }
    case BoardCardKind::Goal:
        return joinMeta({m_card.snapshot.status, m_card.snapshot.duration});
    }
    return QString();
}

QString BoardCardItem::stateText() const
{
    return boardSourceStateText(m_card.sourceState);
}

QColor BoardCardItem::roleColor() const
{
    return boardCardRoleColor(m_card.role);
}

void BoardCardItem::computeLayout() const
{
    ++s_layoutComputes;
    const qreal width = cardWidth();
    const qreal bodyWidth = qMax<qreal>(40.0, width - 2.0 * kCardPad);
    const qreal top = contentTop();
    const qreal bottom = metaBottom();
    const qreal voiceExtra = hasVoicePlayer() ? kVoiceRowHeight + kVoiceRowGap : 0.0;
    QFont textFont = board_card_style::textFont(m_card);
    const QFontMetrics metrics(textFont);
    const qreal lineHeight = qMax<qreal>(1.0, metrics.lineSpacing());

    m_shownText.clear();
    m_toggleVisible = false;
    m_toggleRect = QRectF();
    m_bodyTextHeight = 0.0;
    m_contentHeight = 0.0;

    if (m_editor != nullptr) {
        m_cachedHeight = qMax<qreal>(m_editingHeight > 0.0 ? m_editingHeight
                                                           : top + kBoardEditorMinHeight + bottom,
                                     kBoardCardMinHeight);
        m_bodyTextHeight = qMax<qreal>(0.0, m_cachedHeight - top - bottom);
        m_contentHeight = m_cachedHeight;
        m_layoutKey = computeLayoutKey();
        return;
    }

    const QString text = displayText();
    if (text.isEmpty()) {
        // 空卡不画任何占位提示：新便签会直接进编辑器，空白卡只保留 header。
        m_contentHeight = top + voiceExtra + bottom;
        if (m_card.fixedSize) {
            m_cachedHeight = qMax<qreal>(m_card.rect.height(), kBoardCardMinHeight);
        } else {
            m_cachedHeight = qMax<qreal>(m_contentHeight, kBoardCardMinHeight);
        }
        m_layoutKey = computeLayoutKey();
        return;
    }

    const qreal toggleHeight = card_text::toggleHeight(textFont);
    bool truncated = false;
    int naturalLines = 0;
    int shownLines = 0;

    if (m_card.expanded) {
        naturalLines = qMax(1, card_text::naturalLines(text, int(bodyWidth), textFont));
        m_shownText = text;
        shownLines = naturalLines;
    } else if (m_card.fixedSize) {
        naturalLines = qMax(1, card_text::naturalLines(text, int(bodyWidth), textFont));
        const qreal fullHeight = naturalLines * lineHeight;
        const qreal available = qMax<qreal>(0.0, m_card.rect.height() - top - bottom);
        if (fullHeight <= available + 0.5) {
            m_shownText = text;
            shownLines = naturalLines;
        } else if (available < toggleHeight + lineHeight) {
            // 固定得太矮：连一行正文 + 「展开全文」都放不下。只留展开入口，
            // 正文不画——压在 header/meta 上比不显示更难看。
            truncated = true;
            m_toggleVisible = true;
            m_toggleRect = QRectF(kCardPad, top, bodyWidth, toggleHeight);
        } else {
            const qreal textAvailable = available - toggleHeight;
            const int maxLines = qMax(1, int(textAvailable / lineHeight));
            const card_text::Fitted fitted =
                card_text::fit(text, int(bodyWidth), maxLines, textFont);
            m_shownText = fitted.shown;
            shownLines = fitted.shownLines;
            truncated = true;
        }
    } else {
        const card_text::Fitted fitted =
            card_text::fit(text, int(bodyWidth), kBoardCardTextMaxLines, textFont);
        m_shownText = fitted.shown;
        truncated = fitted.truncated;
        naturalLines = fitted.lineCount;
        shownLines = fitted.shownLines;
    }

    if (!(truncated && m_shownText.isEmpty())) {
        m_bodyTextHeight = truncated ? shownLines * lineHeight : naturalLines * lineHeight;
    }

    m_toggleVisible = m_toggleVisible || truncated || m_card.expanded;
    if (m_toggleVisible && m_toggleRect.isNull()) {
        m_toggleRect = QRectF(kCardPad, top + m_bodyTextHeight + 2.0, bodyWidth, toggleHeight);
    }

    m_contentHeight = top + m_bodyTextHeight + voiceExtra + bottom;
    if (m_toggleVisible) {
        m_contentHeight += toggleHeight;
    }
    if (m_card.fixedSize && !m_card.expanded) {
        m_cachedHeight = qMax<qreal>(m_card.rect.height(), kBoardCardMinHeight);
    } else {
        qreal height = m_contentHeight;
        // 展开态允许把手柄继续往下拉：多出来的高度留白，但不再把完整正文裁掉。
        if (m_card.expanded && m_card.fixedSize) {
            height = qMax(height, m_card.rect.height());
        }
        m_cachedHeight = qMax<qreal>(height, kBoardCardMinHeight);
    }
    m_layoutKey = computeLayoutKey();
}

quint64 BoardCardItem::computeLayoutKey() const
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    };
    const auto mixString = [&mix](const QString &text) {
        mix(static_cast<quint64>(qHash(text)));
    };
    // 只混入决定“画哪段、占多高”的字段：位置、色调、日期这些只影响像素。
    mixString(m_card.text);
    mixString(m_card.snapshot.title);
    mixString(m_card.snapshot.text);
    mixString(m_card.snapshot.meta);
    mixString(m_card.snapshot.status);
    mixString(m_card.snapshot.duration);
    mixString(m_card.sourcePath);
    mixString(m_card.writeBack.label);
    mixString(m_card.writeBack.text);
    mix(static_cast<quint64>(m_card.kind));
    mix(static_cast<quint64>(m_card.role));
    mix(static_cast<quint64>(m_card.snapshot.attachmentCount));
    mix(static_cast<quint64>(m_card.sourceKind));
    mix(static_cast<quint64>(m_card.sourceState));
    mix(static_cast<quint64>(m_card.writeBack.kind));
    mix(m_card.fixedSize ? 1ULL : 0ULL);
    mix(m_card.expanded ? 1ULL : 0ULL);
    // 字号 / 加粗 / 斜体 / 对齐会改变换行与行高；颜色只改像素，不进排版指纹。
    mix(static_cast<quint64>(m_card.textSize));
    mix(m_card.textBold ? 1ULL : 0ULL);
    mix(m_card.textItalic ? 1ULL : 0ULL);
    mix(static_cast<quint64>(m_card.textAlign));
    mix(static_cast<quint64>(qRound64(cardWidth() * 1000.0)));
    // 固定尺寸的卡，高度是正文可用空间的输入；非固定卡的高度由本函数算出来。
    if (m_card.fixedSize) {
        mix(static_cast<quint64>(qRound64(m_card.rect.height() * 1000.0)));
    }
    // 视频缩略图槽高会按容器头比例参与 contentTop。
    mix(static_cast<quint64>(m_videoDisplaySize.width()));
    mix(static_cast<quint64>(m_videoDisplaySize.height()));
    mix(m_editor != nullptr ? 1ULL : 0ULL);
    mix(static_cast<quint64>(qRound64(m_editingHeight * 1000.0)));
    return hash;
}

QRectF BoardCardItem::textRect() const
{
    if (m_cachedHeight < 0.0) {
        computeLayout();
    }
    return QRectF(kCardPad, contentTop(), qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad),
                  qMax<qreal>(0.0, m_bodyTextHeight));
}

void BoardCardItem::resetThumbnail()
{
    if (m_videoToken != 0 && m_media != nullptr) {
        m_media->videos.cancel(m_videoToken);
        m_videoToken = 0;
    }
    if (m_imageToken != 0 && m_media != nullptr) {
        m_media->images.cancel(m_imageToken);
        m_imageToken = 0;
    }
    m_thumbnail = QImage();
    m_lastVideoFrame = QImage();
    m_scaledThumbnail = QImage();
    m_scaledThumbnailSize = QSize();
    m_scaledThumbnailKey = 0;
    m_imageBox = QSize();
    m_thumbRequested = false;
    m_thumbFailed = false;
    m_videoSkipReason = QStringLiteral("pending");
    m_thumbFirstFrameMs = -1;
    m_videoDurationMs = -1;
    m_mediaFactsRead = false;
}

void BoardCardItem::readMediaFacts()
{
    if (m_mediaFactsRead || m_media == nullptr || m_dataPath.isEmpty()
        || m_card.kind != BoardCardKind::Attachment) {
        return;
    }
    const bool video = m_card.sourceKind == AttachmentKind::kVideo;
    const bool voice = m_card.sourceKind == AttachmentKind::kVoice;
    if ((!video && !voice) || m_card.sourcePath.isEmpty()) {
        return;
    }
    m_mediaFactsRead = true;
    // "文件在不在"是板窗刷新那一轮量好的事实（`sourceState`），卡片不再自己 stat。
    if (m_card.sourceState == BoardSourceState::MissingFile) {
        return;
    }
    const QString fullPath = attachment_store::attachmentFullPath(m_dataPath, m_card.sourcePath);
    const media_facts::Facts facts = m_media->facts.get(fullPath);
    if (video) {
        m_videoDurationMs = facts.durationMs;
        m_videoDisplaySize = facts.displaySize;
    } else {
        m_voiceDurationMs = facts.durationMs;
    }
}

void BoardCardItem::ensureThumbnail(qreal lod, qreal devicePixelRatio)
{
    if (m_media == nullptr || m_thumbFailed || !hasThumbnail()) {
        return;
    }
    const QString fullPath = attachment_store::attachmentFullPath(m_dataPath, m_card.sourcePath);
    const bool video = m_card.sourceKind == AttachmentKind::kVideo;

    if (!video) {
        // **图片按显示尺寸解**：卡放大、或在高 DPI 屏上，180x120 的框拉大就糊。
        // 按本体尺寸 × 设备像素比 × 当前缩放取一档；已经够清楚就不再请求。
        const QSize body = thumbnailBodyRect().size().toSize();
        const qreal scale = quantizedThumbScale(
            qMax<qreal>(0.01, lod) * qMax<qreal>(0.5, devicePixelRatio));
        const QSize box = imageDecodeBox(body, scale);
        if (!box.isValid()) {
            return;
        }
        if (m_thumbRequested
            && qMax(box.width(), box.height()) <= qMax(m_imageBox.width(), m_imageBox.height())) {
            return; // 手里这张（或正在解的那张）最长边已经够用
        }
        if (m_thumbRequested && m_imageToken != 0) {
            // 正在解一张小的：撤掉订阅，换成更大的框；已经开始的解码结果仍会进备忘。
            m_media->images.cancel(m_imageToken);
            m_imageToken = 0;
        }
        m_thumbRequested = true;
        m_imageBox = box;
        if (m_card.sourceState == BoardSourceState::MissingFile) {
            m_thumbFailed = true;
            update();
            return;
        }
        // **绘制里不等解码器**（候选 09）：与视频同一条 request/cancel/guard 形状。
        // 命中备忘时 request() 当场回调（这一帧就画得出来）；没命中就排到图片解码线程，
        // 回来之后再 update()。回调捕获 QPointer：卡片已析构时什么都不碰。
        QPointer<BoardCardItem> guard(this);
        m_thumbTimer.start();
        m_imageToken = m_media->images.request(
            fullPath, box, [guard](const QImage &image) {
                if (guard == nullptr) {
                    return;
                }
                guard->m_imageToken = 0;
                guard->m_thumbnail = image;
                guard->m_thumbFailed = image.isNull();
                guard->m_thumbFirstFrameMs = guard->m_thumbTimer.elapsed();
                guard->update();
            });
        return;
    }

    if (m_thumbRequested) {
        return;
    }
    m_thumbRequested = true;
    // 同上：丢失与否读模型里那一轮的事实，不在首次绘制时再 stat 一次。
    if (m_card.sourceState == BoardSourceState::MissingFile) {
        m_thumbFailed = true;
        if (m_card.sourceKind == AttachmentKind::kVideo) {
            m_videoSkipReason = video_thumbs::skipReasonText(video_thumbs::SkipReason::Failed);
        }
        update();
        return;
    }
    if (video) {
        // **不再提前判"抽不抽"**（决定票 03）：像素闸门只在 `grabVideoThumbnail` 里按容器头
        // 判一次。板卡与时间线因此共用同一个答案——同一个视频不会在两个窗口得到两种结论。
        // 超上限的视频连解码器都不建，回调里 `frame` 为空，照旧回落成图标 + 时长。
        //
        // 只在板窗是当前活动窗时抽帧：切到别的程序/最小化后不再往后台起解码器。
        // 回到前台时板窗会 viewport()->update()，这一张会重新走到这里。
        const auto windowActive = [this]() {
            if (scene() == nullptr || scene()->views().isEmpty()) {
                return true;
            }
            QWidget *window = scene()->views().constFirst()->window();
            return window == nullptr || window->isActiveWindow();
        };
        if (!windowActive()) {
            m_thumbRequested = false;
            return;
        }
        QPointer<BoardCardItem> guard(this);
        m_thumbTimer.start();
        m_videoToken = m_media->videos.request(
            fullPath, [guard](const video_thumbs::VideoThumbnail &thumbnail) {
                if (guard == nullptr) {
                    return;
                }
                guard->m_thumbnail = thumbnail.frame;
                guard->m_thumbFailed = thumbnail.frame.isNull();
                guard->m_videoSkipReason = video_thumbs::skipReasonText(thumbnail.skipReason);
                guard->m_thumbFirstFrameMs = guard->m_thumbTimer.elapsed();
                // 容器头读不出时长（mkv / avi 等）时，解码器报的这个数是唯一来源；只补角标。
                if (thumbnail.durationMs > 0 && guard->m_videoDurationMs < 0) {
                    guard->m_videoDurationMs = thumbnail.durationMs;
                }
                guard->m_videoToken = 0;
                guard->update();
            });
    }
}

void BoardCardItem::paintThumbnail(QPainter *painter, qreal lod, qreal devicePixelRatio)
{
    const bool video = m_card.sourceKind == AttachmentKind::kVideo;
    // 切走/停播的视频优先画最后看到的那一帧；没播过才回落到抽帧缩略图。
    const QImage &frame = !m_lastVideoFrame.isNull() ? m_lastVideoFrame : m_thumbnail;
    const bool hasFrame = !frame.isNull();
    // 播放模型量到的时长比容器头更准；切走后容器头那份可能读不出，模型这一份仍留着。
    const qint64 videoDurationMs =
        m_videoModelDurationMs > 0 ? m_videoModelDurationMs : m_videoDurationMs;

    // **本体**：有帧时按比例放进框，没帧时视频用 16:9 兜底盒——两条都来自
    // `windows/video_thumb_paint.h`，与时间线的 `VideoThumb` 读同一份（票 06）。
    // 板卡的槽位高度固定 96（05 的版式），本体比槽位窄时居中；图片还没解出来时画占位图标。
    const QRect body = thumbnailBodyRect().toRect();

    QPainterPath clip;
    clip.addRoundedRect(QRectF(body), 8, 8);
    painter->save();
    painter->setClipPath(clip);
    // 与时间线只读卡片的缩略图同一种底色（`TimelineWindow` 给的是 `HoverColor`）：
    // 浅色主题下两者本来就是同一个值；暗色主题下不取同一档，同一个视频的兜底会一块深一块浅。
    painter->fillPath(clip, Theme::color(ThemeColor::HoverColor));

    if (hasFrame) {
        const bool dark = Theme::isDark();
        // **缩放缓存也按设备像素走**：把已经解清楚的帧采到“屏幕实际要画的像素数”，
        // 再画进本体的逻辑矩形；否则即使解码够大，缓存这一步仍会先降到逻辑尺寸、放大又糊。
        const qreal scale = quantizedThumbScale(
            qMax<qreal>(0.01, lod) * qMax<qreal>(0.5, devicePixelRatio));
        const QSize logical = frame.size().scaled(body.size(), Qt::KeepAspectRatio);
        QSize pixelSize(int(std::ceil(logical.width() * scale)),
                        int(std::ceil(logical.height() * scale)));
        pixelSize = pixelSize.boundedTo(frame.size());
        if (pixelSize.isEmpty()) {
            pixelSize = logical;
        }
        if (m_scaledThumbnailKey != frame.cacheKey()
            || m_scaledThumbnailSize != pixelSize || m_scaledThumbnailDark != dark) {
            ++s_thumbnailScales;
            m_scaledThumbnail = frame.scaled(pixelSize, Qt::KeepAspectRatio,
                                             Qt::SmoothTransformation);
            m_scaledThumbnailSize = pixelSize;
            m_scaledThumbnailKey = frame.cacheKey();
            m_scaledThumbnailDark = dark;
        }
        if (!m_scaledThumbnail.isNull()) {
            const QRectF target(body.center().x() - logical.width() / 2.0,
                                body.center().y() - logical.height() / 2.0,
                                logical.width(), logical.height());
            painter->drawImage(target, m_scaledThumbnail);
        }
    } else if (video) {
        // 超上限 / 抽帧失败 / 文件读不出：与时间线同一个**图标 + 时长**，不再写那句固定
        // 文案（票 06）。图标里已经有一个播放三角，兜底态不再叠第二个。
        video_thumb_paint::paintVideoFallbackIcon(*painter, body);
    } else {
        // 图片还在后台解码（或解不开）：先画统一页图标（图片标记），别让卡面看起来是一块空白。
        paintAttachmentPlaceholder(*painter, body, m_card.sourceKind, m_card.sourcePath,
                                   m_thumbFailed);
    }

    // 有续播点时左上角写「当前 / 总时长」；右下角那枚只写总时长的角标就不再画，
    // 否则同一张卡上两处时长挨得很近，看起来像重叠/重复。
    const bool showResume = video && !m_playbackActive && m_videoPositionMs > 0;
    if (video && !m_playbackActive && !showResume) {
        video_thumb_paint::paintMediaTimeBadge(*painter, body, videoDurationMs);
    }
    // 切走/暂停的视频卡保留**续播点**：缩略图底部一条进度 + 左上角当前/总时长。
    // 这样"换一条去看"之后，回来之前也看得出刚才停在哪儿，不是一张没看过的卡。
    if (showResume) {
        QFont resumeFont = board_type::font(11);
        painter->setFont(resumeFont);
        const QString resumeText = videoDurationMs > 0
            ? QStringLiteral("%1 / %2")
                  .arg(formatMediaTime(m_videoPositionMs), formatMediaTime(videoDurationMs))
            : formatMediaTime(m_videoPositionMs);
        const QFontMetricsF resumeMetrics(resumeFont);
        const qreal pillWidth = resumeMetrics.horizontalAdvance(resumeText) + 12.0;
        const qreal pillHeight = 18.0;
        const QRectF pill(body.left() + 4.0, body.top() + 4.0, pillWidth, pillHeight);
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0, 0, 0, 155));
        painter->drawRoundedRect(pill, 5.0, 5.0);
        painter->setPen(QColor(255, 255, 255, 235));
        painter->drawText(pill, Qt::AlignCenter, resumeText);

        if (videoDurationMs > 0) {
            const qreal ratio =
                qBound(0.0, qreal(m_videoPositionMs) / qreal(videoDurationMs), 1.0);
            const QRectF track(body.left(), body.bottom() - 2.0, body.width(), 3.0);
            painter->fillRect(track, QColor(0, 0, 0, 120));
            painter->fillRect(QRectF(track.left(), track.top(), track.width() * ratio,
                                     track.height()),
                              Theme::color(ThemeColor::AccentColor));
        }
    }
    // 有帧时保留一枚**右上角小播放钮**；画面由场景播放器接管时不再画（否则会从浮层边缘露出来）。
    // 不再在画面正中放一颗大三角——暂停/切走常常正是为了看这一帧。
    if (video && hasFrame && !m_playbackActive) {
        const QRectF play = playButtonRect();
        const QPointF center = play.center();
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(0, 0, 0, 120));
        painter->drawEllipse(play);
        const qreal s = play.width() * 0.24;
        QPainterPath triangle;
        triangle.moveTo(center.x() - s * 0.45, center.y() - s);
        triangle.lineTo(center.x() + s * 0.85, center.y());
        triangle.lineTo(center.x() - s * 0.45, center.y() + s);
        triangle.closeSubpath();
        painter->setBrush(QColor(255, 255, 255, 225));
        painter->drawPath(triangle);
    }
    if (video && m_playbackActive && !m_pictureVisible) {
        // 画面让位：原生浮层已隐藏，卡片在原地给一句话（决定票 05）。
        painter->setPen(Qt::NoPen);
        painter->setBrush(QColor(17, 24, 39, 200));
        painter->drawRect(body);
        QFont pausedFont = board_type::font(11);
        painter->setFont(pausedFont);
        painter->setPen(QColor(229, 231, 235));
        painter->drawText(body, Qt::AlignCenter, QStringLiteral("画面暂停显示…"));
    }
    painter->restore();

    painter->setPen(QPen(Theme::color(ThemeColor::BorderColor), 1.0));
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(QRectF(body), 8, 8);
}

void BoardCardItem::paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
                         QWidget *widget)
{
    painter->setRenderHint(QPainter::Antialiasing, true);
    const qreal lod = option != nullptr
        ? option->levelOfDetailFromTransform(painter->worldTransform())
        : 1.0;
    const bool minimal = lod < 0.35; // 500 卡夹具在 25% 下的“只画色块”档
    if (minimal) {
        painter->setRenderHint(QPainter::Antialiasing, false);
    }
    const QRectF rect = boundingRect().adjusted(0.5, 0.5, -0.5, -0.5);
    const QColor cardColor = Theme::color(ThemeColor::CardBackground);
    const QColor borderColor = Theme::color(ThemeColor::BorderColor);
    const QColor textColor = board_card_style::textInk(m_card);
    const QColor mutedColor = board_type::mutedInk();
    const QColor accentColor = Theme::color(ThemeColor::AccentColor);
    const QColor color = roleColor();

    if (minimal) {
        // 全览/25% 也是同一张圆角卡：只把细节省掉，不把外形换成方角。
        // 抗锯齿只为这一层卡片轮廓打开；下面的文字/图标仍按各自的绘制提示走。
        const auto roundedPath = [&rect](qreal inset, qreal radius) {
            QPainterPath path;
            path.addRoundedRect(rect.adjusted(inset, inset, -inset, -inset), radius, radius);
            return path;
        };
        const QPainterPath cardPath = roundedPath(0.0, kCardRadius);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(Qt::NoPen);
        painter->setBrush(cardColor);
        painter->drawPath(cardPath);
        if (m_card.role != BoardCardRole::Note) {
            painter->save();
            painter->setClipPath(cardPath);
            painter->setBrush(color);
            painter->drawRect(QRectF(rect.left(), rect.top(), 3.0, rect.height()));
            painter->restore();
        }
        painter->setPen(QPen(borderColor, 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(cardPath);
        if (isSelected()) {
            painter->setPen(QPen(accentColor, 2));
            painter->drawPath(roundedPath(1.0, kCardRadius - 1.0));
        }
        if (m_linkSource) {
            painter->setPen(QPen(accentColor, 1.6, Qt::DashLine));
            painter->drawPath(roundedPath(2.0, kCardRadius - 2.0));
        }
        painter->restore();
        // 全览（<35%）：附件卡统一画页图标 + 文件名/时长；其它卡仍是一行识别文本。
        painter->save();
        painter->setClipRect(rect);
        if (m_card.kind == BoardCardKind::Attachment) {
            paintCompactAttachmentCard(painter, rect, lod);
        } else {
            paintLowZoomPreview(painter, lod,
                                rect.adjusted(kCardPad, 8.0, -kCardPad, -8.0));
        }
        painter->restore();
        if (playbackBadgeVisible()) {
            // <35% 的极简档也要看得出"正在播"（决定票 05：低缩放只留色块 + 正在播）。
            static const int kLiveAlpha[] = {235, 200, 155, 115, 90, 115, 155, 200};
            const QFont liveFont = board_type::font(board_type::kMicro, QFont::DemiBold);
            painter->setFont(liveFont);
            const QFontMetrics liveMetrics(liveFont);
            const QString liveText = QStringLiteral("正在播");
            const qreal liveWidth = liveMetrics.horizontalAdvance(liveText) + 18.0;
            const QRectF chip(rect.right() - liveWidth - 4.0, rect.top() + 6.0, liveWidth, 16.0);
            QColor liveBackground = accentColor;
            liveBackground.setAlpha(24);
            painter->setPen(Qt::NoPen);
            painter->setBrush(liveBackground);
            painter->drawRect(chip);
            QColor dot = accentColor;
            dot.setAlpha(kLiveAlpha[qBound(0, m_livePhase, 7)]);
            painter->setBrush(dot);
            painter->drawEllipse(QPointF(chip.left() + 7.0, chip.center().y()), 2.5, 2.5);
            painter->setPen(accentColor);
            painter->drawText(QRectF(chip.left() + 12.0, chip.top(), chip.width() - 12.0,
                                     chip.height()),
                              Qt::AlignVCenter | Qt::AlignLeft, liveText);
        }
        // 语音在紧凑媒体块里已经画了波形，不再叠完整播放条（会与文本互相覆盖）。
        return;
    }

    // 卡面不再自绘投影：`boundingRect` 就是卡片本体，投影画在框外会在拖动/缩放后留下残影；
    // 时间线那张卡的阴影靠 HoverCardFrame 的 6px 绘制余量，板上没有这份余量（连线锚点按
    // boundingRect 算）。这里用 1px 描边 + 圆角维持边界，不再叠一层看不见的“假阴影”。
    QPainterPath cardPath;
    cardPath.addRoundedRect(rect, kCardRadius, kCardRadius);
    painter->save();
    painter->setClipPath(cardPath);
    painter->fillPath(cardPath, cardColor);

    // 角色只剩一条 3px 边条：结论不再整条紫色卡头，问题也不再整块染青。
    // 卡面因此与时间线的只读卡片是同一张白卡，角色靠边条 + 卡头那一行说清楚。
    if (m_card.role != BoardCardRole::Note) {
        painter->fillRect(QRectF(rect.left(), rect.top(), 3.0, rect.height()), color);
    }
    painter->restore();

    QPen border(borderColor, 1.0);
    if (m_card.role == BoardCardRole::Question) {
        border = QPen(color, 1.2, Qt::DashLine);
    }
    if (m_editor != nullptr) {
        // 正在编辑的那一张：描边换成强调色，和旁边只是被选中的卡分开。
        border = QPen(accentColor, 1.2);
    }
    painter->setPen(border);
    painter->setBrush(Qt::NoBrush);
    painter->drawRoundedRect(rect, kCardRadius, kCardRadius);

    // 正文、标题、徽标都在卡面内裁掉：QGraphicsView 的 BoundingRectViewportUpdate 只重绘
    // boundingRect，画到外面的文字在拖动/缩放后不会消失，会散在画布上（就是“文字散落”）。
    painter->save();
    painter->setClipPath(cardPath);

    QFont eyebrowFont = board_type::font(board_type::kLabel, QFont::Medium);
    const QFontMetrics eyebrowMetrics(eyebrowFont);
    if (hasEyebrow()) {
        const QRectF line(kCardPad, kCardPad, rect.width() - 2.0 * kCardPad, kEyebrowHeight);
        qreal labelLeft = line.left();
        const bool roleInk = m_card.kind == BoardCardKind::Note
            && m_card.role != BoardCardRole::Note;
        if (roleInk) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(color);
            painter->drawEllipse(QPointF(labelLeft + kEyebrowDot / 2.0, line.center().y()),
                                 kEyebrowDot / 2.0, kEyebrowDot / 2.0);
            labelLeft += kEyebrowDot + kEyebrowDotGap;
        }

        // 右侧只留一条状态：来源不在 / 已排除 / 正在播（与时间线那枚状态字同一种位置）。
        const QString state = stateText();
        QString rightText;
        QColor rightInk = mutedColor;
        if (!state.isEmpty()) {
            rightText = state;
            rightInk = stateColor(m_card.sourceState);
        } else if (m_card.excluded) {
            rightText = QStringLiteral("已排除");
            rightInk = QColor(0xEF, 0x44, 0x44);
        } else if (playbackBadgeVisible()) {
            rightText = QStringLiteral("正在播");
            rightInk = accentColor;
        }

        qreal rightReserve = 0.0;
        if (!rightText.isEmpty()) {
            const qreal textWidth = eyebrowMetrics.horizontalAdvance(rightText);
            const bool live = rightText == QStringLiteral("正在播");
            rightReserve = textWidth + (live ? 12.0 : 0.0);
            if (live) {
                static const int kLiveAlpha[] = {235, 200, 155, 115, 90, 115, 155, 200};
                const int pulse = kLiveAlpha[qBound(0, m_livePhase, 7)];
                QColor dot = rightInk;
                dot.setAlpha(pulse);
                painter->setPen(Qt::NoPen);
                painter->setBrush(dot);
                painter->drawEllipse(QPointF(line.right() - textWidth - 7.0, line.center().y()),
                                     2.8, 2.8);
            }
            painter->setFont(eyebrowFont);
            painter->setPen(rightInk);
            painter->drawText(QRectF(line.right() - textWidth, line.top(), textWidth,
                                     line.height()),
                              Qt::AlignRight | Qt::AlignVCenter | Qt::TextSingleLine, rightText);
        } else if (m_card.role == BoardCardRole::Question) {
            // 问题卡的问号还在，但收成卡头右端一个小记号，不再压在正文上。
            QFont mark = board_type::font(13, QFont::DemiBold);
            painter->setFont(mark);
            painter->setPen(QColor(color.red(), color.green(), color.blue(), 120));
            painter->drawText(QRectF(line.right() - 12.0, line.top(), 12.0, line.height()),
                              Qt::AlignRight | Qt::AlignVCenter, QStringLiteral("?"));
            painter->setFont(eyebrowFont);
        }

        const qreal labelWidth =
            qMax<qreal>(0.0, line.right() - labelLeft - (rightReserve > 0.0
                                                             ? rightReserve + 10.0
                                                             : 0.0));
        painter->setFont(eyebrowFont);
        painter->setPen(eyebrowInk());
        painter->drawText(QRectF(labelLeft, line.top(), labelWidth, line.height()),
                          Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                          eyebrowMetrics.elidedText(eyebrowText(), Qt::ElideRight,
                                                    int(labelWidth)));
    }

    QFont textFont = board_card_style::textFont(m_card);

    // 低缩放只画色块 + 一行预览（不请求缩略图、不排正文）。
    if (lod < 0.5) {
        // 35%–50%：附件卡同样用统一的页图标；其它卡保留一行识别文本。
        if (m_card.kind == BoardCardKind::Attachment) {
            paintCompactAttachmentCard(painter, rect, lod);
        } else {
            paintLowZoomPreview(
                painter, lod,
                QRectF(kCardPad, headerHeight() + 2.0, rect.width() - 2.0 * kCardPad,
                       qMax<qreal>(8.0, rect.bottom() - headerHeight() - 6.0)));
        }
        if (playbackBadgeVisible()) {
            // 低缩放（<50%）：还剩一枚「正在播」，压在媒体块上方。
            static const int kLiveAlpha[] = {235, 200, 155, 115, 90, 115, 155, 200};
            const int pulse = kLiveAlpha[qBound(0, m_livePhase, 7)];
            painter->setFont(eyebrowFont);
            const QString liveText = QStringLiteral("正在播");
            const qreal liveWidth = eyebrowMetrics.horizontalAdvance(liveText) + 20.0;
            const QRectF chip(rect.width() - kCardPad - liveWidth, 8, liveWidth, 18);
            QColor liveBackground = accentColor;
            liveBackground.setAlpha(24);
            painter->setPen(Qt::NoPen);
            painter->setBrush(liveBackground);
            painter->drawRoundedRect(chip, 5, 5);
            QColor dot = accentColor;
            dot.setAlpha(pulse);
            painter->setBrush(dot);
            painter->drawEllipse(QPointF(chip.left() + 8.0, chip.center().y()), 3.0, 3.0);
            painter->setPen(accentColor);
            painter->drawText(QRectF(chip.left() + 14.0, chip.top(), chip.width() - 14.0,
                                     chip.height()),
                              Qt::AlignVCenter | Qt::AlignLeft, liveText);
        }
        painter->restore();
        if (isSelected()) {
            painter->setPen(QPen(accentColor, 2));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(rect.adjusted(1, 1, -1, -1), kCardRadius - 1.0,
                                     kCardRadius - 1.0);
        }
        if (m_linkSource) {
            painter->setPen(QPen(accentColor, 1.6, Qt::DashLine));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(rect.adjusted(2, 2, -2, -2), kCardRadius - 2.0,
                                     kCardRadius - 2.0);
        }
        return;
    }

    if (hasThumbnail()) {
        // 视频在播时不再向抽帧队列要帧：画面归场景播放器，抽帧要让路给播放解码名额（07）。
        // 已经留下"最后一帧"的卡也不用再抽：那一帧就是它停住的地方。
        // 图片则**每次绘制都问一句**：放大一档或换到高 DPI 屏后要换成更大的解码框。
        const bool video = m_card.sourceKind == AttachmentKind::kVideo;
        const bool hasPoster = video && !m_lastVideoFrame.isNull();
        const qreal dpr = widget != nullptr
            ? widget->devicePixelRatioF()
            : (scene() != nullptr && !scene()->views().isEmpty()
                   ? scene()->views().constFirst()->devicePixelRatioF()
                   : 1.0);
        if (!m_playbackActive && !hasPoster && !m_thumbFailed) {
            ensureThumbnail(lod, dpr);
        }
        paintThumbnail(painter, lod, dpr);
    }

    painter->setFont(textFont);
    painter->setPen(textColor);

    const QString title = displayTitle();
    if (!title.isEmpty()) {
        QFont titleFont = board_type::font(board_type::kCardTitle, QFont::DemiBold);
        const QFontMetrics titleMetrics(titleFont);
        painter->setFont(titleFont);
        painter->setPen(Theme::color(ThemeColor::TextPrimary));
        // 没有缩略图/播放条的附件（其它文件、丢失的媒体）在文件名前放一枚统一页图标，
        // 与时间线文件行、最小缩放下的附件卡是同一套。
        qreal titleX = kCardPad;
        qreal titleWidth = rect.width() - 2.0 * kCardPad;
        if (m_card.kind == BoardCardKind::Attachment && !hasThumbnail() && !hasVoicePlayer()) {
            const qreal iconSide = 16.0;
            const QRect iconRect(qRound(kCardPad), qRound(titleTop()),
                                 qRound(iconSide), qRound(iconSide));
            painter->save();
            attachment_icon_paint::paintAttachmentIcon(
                *painter, iconRect, m_card.sourceKind, m_card.sourcePath,
                m_card.sourceState != BoardSourceState::Live);
            painter->restore();
            titleX += iconSide + 6.0;
            titleWidth = qMax<qreal>(0.0, titleWidth - iconSide - 6.0);
        }
        const QString shown = titleMetrics.elidedText(title, Qt::ElideRight, int(titleWidth));
        painter->drawText(QPointF(titleX, titleTop() + titleMetrics.ascent()), shown);
        painter->setFont(textFont);
        painter->setPen(textColor);
    }

    if (m_editor == nullptr) {
        const QRectF area = textRect();
        if (!m_shownText.isEmpty()) {
            painter->save();
            painter->setPen(textColor);
            bodyTextLayout().draw(painter, area.topLeft());
            painter->restore();
        }
        if (m_toggleVisible) {
            const QString label = m_card.expanded ? QStringLiteral("收起")
                                                  : QStringLiteral("展开全文");
            card_text::paintLinkRow(*painter, m_toggleRect.toRect(), label, m_toggleHovered);
        }
    }

    paintVoicePlayer(painter);

    const QString meta = metaText();
    if (!meta.isEmpty()) {
        QFont metaFont = board_type::font(board_type::kLabel);
        const QFontMetrics metaMetrics(metaFont);
        painter->setFont(metaFont);
        painter->setPen(mutedColor);
        const qreal y = boundingRect().height() - kCardPad - metaMetrics.height();
        const QString shown = metaMetrics.elidedText(
            meta, Qt::ElideRight, int(rect.width() - 2.0 * kCardPad));
        painter->drawText(QPointF(kCardPad, y + metaMetrics.ascent()), shown);
        painter->setFont(textFont);
    }
    painter->restore();

    if (isSelected()) {
        painter->setPen(QPen(accentColor, 2));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(rect.adjusted(1, 1, -1, -1), kCardRadius - 1.0,
                                 kCardRadius - 1.0);
    }
    if (m_linkSource) {
        painter->setPen(QPen(accentColor, 1.6, Qt::DashLine));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(rect.adjusted(2, 2, -2, -2), kCardRadius - 2.0,
                                 kCardRadius - 2.0);
    }
    if (m_editor == nullptr
        && (m_resizing || m_handleHover || isSelected())) {
        const QRectF handle = resizeHandleRect();
        QColor grip = accentColor;
        grip.setAlpha(isSelected() || m_resizing ? 38 : 24);
        painter->setPen(Qt::NoPen);
        painter->setBrush(grip);
        painter->drawRoundedRect(handle.adjusted(3, 3, -2, -2), 4, 4);
        painter->setPen(QPen(accentColor, 1.2));
        for (int i = 1; i <= 3; ++i) {
            const qreal offset = 3.0 + i * 3.0;
            painter->drawLine(QPointF(handle.right() - offset, handle.bottom() - 2),
                              QPointF(handle.right() - 2, handle.bottom() - offset));
        }
    }
}

QVariant BoardCardItem::itemChange(GraphicsItemChange change, const QVariant &value)
{
    if (change == ItemPositionChange && scene() != nullptr) {
        m_posBeforeChange = pos();
        const QPointF snapped =
            m_ignoreSnap ? value.toPointF() : boardSnapToGrid(value.toPointF());
        if (m_moving && !m_movePushed) {
            m_movePushed = true;
            emit moveStarted(m_card.id);
        }
        return snapped;
    }
    if (change == ItemPositionHasChanged) {
        m_card.rect.moveTo(pos());
        if (m_posBeforeChange != pos()) {
            emit moved(m_card.id, m_posBeforeChange, pos());
        }
    }
    return QGraphicsObject::itemChange(change, value);
}

void BoardCardItem::updateHoverCursor(const QPointF &pos)
{
    if (m_cachedHeight < 0.0) {
        computeLayout();
    }
    const bool onHandle = m_editor == nullptr && resizeHandleRect().contains(pos);
    const bool onToggle = m_toggleVisible && m_editor == nullptr && toggleRect().contains(pos);
    const bool onVoiceButton = m_editor == nullptr && hasVoicePlayer()
        && voicePlayButtonRect().contains(pos);
    const bool onVoiceProgress = m_editor == nullptr && hasVoicePlayer()
        && voiceProgressRect().contains(pos);
    const bool onVoice = onVoiceButton || onVoiceProgress;
    // 悬停读数（与时间线语音条同一条）：读数写进时间标签，离开进度条就回到当前位置。
    const qint64 hoverMs = onVoiceProgress ? voiceSeekValueAt(pos.x()) : -1;
    if (hoverMs != m_voiceHoverMs) {
        m_voiceHoverMs = hoverMs;
        update();
    }
    if (onHandle != m_handleHover || onToggle != m_toggleHovered
        || onVoice != m_voiceHovered) {
        m_handleHover = onHandle;
        m_toggleHovered = onToggle;
        m_voiceHovered = onVoice;
        update();
        if (!m_resizing) {
            if (onHandle) {
                setCursor(Qt::SizeFDiagCursor);
            } else if (onToggle || onVoice) {
                setCursor(Qt::PointingHandCursor);
            } else {
                unsetCursor(); // 回到视图的默认/连线十字光标
            }
        }
    }
}

qreal BoardCardItem::dragStartDistanceScene() const
{
    qreal scale = 1.0;
    if (scene() != nullptr && !scene()->views().isEmpty()) {
        scale = qAbs(scene()->views().constFirst()->transform().m11());
    }
    const qreal screen = qMax(4, QApplication::startDragDistance());
    return screen / qMax<qreal>(0.05, scale);
}

void BoardCardItem::selectForControlPress(QGraphicsSceneMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || isSelected()) {
        return;
    }
    const Qt::KeyboardModifiers mods = event->modifiers();
    if ((mods & (Qt::ControlModifier | Qt::ShiftModifier)) == 0 && scene() != nullptr) {
        scene()->clearSelection();
    }
    setSelected(true);
}

void BoardCardItem::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        m_gestureCancelled = false; // 新的一次按下重新开始
    }
    if (event->button() == Qt::LeftButton && m_editor == nullptr
        && m_card.kind == BoardCardKind::Attachment
        && m_card.sourceKind == AttachmentKind::kVideo && hasThumbnail()
        && !m_playbackActive && playButtonRect().contains(event->pos())) {
        // 视频卡上的播放三角：就地播放，不开始拖卡（票 05）。
        selectForControlPress(event);
        emit playbackToggleRequested(m_card.id);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_editor == nullptr && hasVoicePlayer()) {
        // 语音卡的内联播放条：按钮 = 播放/暂停，进度条 = 松手才定位（与时间线语音条同一条）。
        if (voicePlayButtonRect().contains(event->pos())) {
            selectForControlPress(event);
            emit playbackToggleRequested(m_card.id);
            event->accept();
            return;
        }
        if (voiceProgressRect().contains(event->pos())) {
            selectForControlPress(event);
            m_voiceDragging = true;
            m_voiceDragMs = voiceSeekValueAt(event->pos().x());
            update();
            event->accept();
            return;
        }
    }
    if (event->button() == Qt::LeftButton && m_toggleVisible && m_editor == nullptr
        && toggleRect().contains(event->pos())) {
        selectForControlPress(event);
        emit expandToggleRequested(m_card.id);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && m_editor == nullptr
        && resizeHandleRect().contains(event->pos())
        && (isSelected() || m_handleHover)) {
        selectForControlPress(event);
        m_resizing = true;
        m_resizePushed = false;
        m_resizeStarted = false;
        m_resizeStartRect =
            QRectF(m_card.rect.topLeft(), QSizeF(m_card.rect.width(), boundingRect().height()));
        m_resizeStartScenePos = event->scenePos();
        setCursor(Qt::SizeFDiagCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        m_moving = true;
        m_movePushed = false;
        m_dragStarted = false;
        m_moveStartScenePos = event->scenePos();
        m_moveStartItemPos = pos();
    }
    QGraphicsObject::mousePressEvent(event);
}

void BoardCardItem::mouseMoveEvent(QGraphicsSceneMouseEvent *event)
{
    if (m_gestureCancelled) {
        // 撤销/重做已经把手势收掉：手还按着也不再交给 Qt 的默认拖动，
        // 否则 `ItemIsMovable` 会继续把卡挪走（看起来就像“撤销后又自己动了”）。
        event->accept();
        return;
    }
    if (m_voiceDragging) {
        m_voiceDragMs = voiceSeekValueAt(event->pos().x());
        update();
        event->accept();
        return;
    }
    if (m_resizing) {
        if (!m_resizeStarted) {
            const QPointF delta = event->scenePos() - m_resizeStartScenePos;
            if (std::hypot(delta.x(), delta.y()) < dragStartDistanceScene()) {
                event->accept();
                return;
            }
            m_resizeStarted = true;
        }
        if (!m_resizePushed) {
            m_resizePushed = true;
            emit resizeStarted(m_card.id);
        }
        const QRectF next =
            boardResizedFromCorner(m_resizeStartRect, event->scenePos() - m_resizeStartScenePos,
                                   kBoardCardMinWidth, kBoardCardMinHeight);
        prepareGeometryChange();
        m_card.fixedSize = true;
        m_card.rect = next;
        if (m_card.expanded) {
            // 展开态拖手柄：宽度照常改；高度如果拉得比完整正文还矮，就自动收起成固定尺寸，
            // 否则保持展开（多出来的高度留白）。先按展开态排一次，用同一次排版带出的
            // 完整高度判断；只有真的跨过“收起”那条线才再排一次。
            m_card.expanded = true;
            invalidateLayout();
            computeLayout();
            if (next.height() + 0.5 < m_contentHeight) {
                m_card.expanded = false;
                invalidateLayout();
                computeLayout();
            }
        } else {
            invalidateLayout();
            computeLayout();
        }
        m_card.rect.setHeight(m_cachedHeight);
        update();
        emit resized(m_card.id, m_card.rect);
        event->accept();
        return;
    }
    if (m_moving && !m_dragStarted) {
        const QPointF delta = event->scenePos() - m_moveStartScenePos;
        if (std::hypot(delta.x(), delta.y()) < dragStartDistanceScene()) {
            event->accept(); // 点击抖动：不挪卡，也不触发 8px 吸附
            return;
        }
        m_dragStarted = true;
    }
    if (m_moving && m_dragStarted && isSelected()) {
        if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
            const QVector<BoardCardItem *> selected = boardScene->selectedCardItems();
            if (selected.size() > 1) {
                // 多选拖动：按“按下的那张卡”的吸附后位置算总位移，整组一起搬；
                // 组内其他卡不逐张吸格，否则相对位置会被各自吸歪。
                const QPointF target = boardSnapToGrid(
                    m_moveStartItemPos + (event->scenePos() - m_moveStartScenePos));
                const QPointF delta = target - pos();
                if (!delta.isNull()) {
                    if (!m_movePushed) {
                        m_movePushed = true;
                        emit moveStarted(m_card.id);
                    }
                    QStringList ids;
                    ids.reserve(selected.size());
                    for (BoardCardItem *card : selected) {
                        if (card != nullptr) {
                            ids.append(card->id());
                        }
                    }
                    boardScene->moveCardsBy(ids, delta);
                }
                event->accept();
                return;
            }
        }
    }
    QGraphicsObject::mouseMoveEvent(event);
}

void BoardCardItem::cancelGestureState()
{
    // 只清“手还按着”的临时状态，不动卡片内容/选中态；撤销/重做之后下一次移动
    // 从新的卡片位置重新起算，不再拿旧手势里的起点做目标。
    m_moving = false;
    m_movePushed = false;
    m_dragStarted = false;
    m_resizing = false;
    m_resizePushed = false;
    m_resizeStarted = false;
    m_voiceDragging = false;
    m_gestureCancelled = true;
    unsetCursor();
}

void BoardCardItem::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    m_gestureCancelled = false;
    if (m_voiceDragging) {
        m_voiceDragging = false;
        const qint64 target = voiceSeekValueAt(event->pos().x());
        m_voicePositionMs = target;
        update();
        emit voiceSeekRequested(m_card.id, target);
        event->accept();
        return;
    }
    if (m_resizing) {
        m_resizing = false;
        const bool started = m_resizeStarted;
        m_resizeStarted = false;
        const bool onHandle = resizeHandleRect().contains(event->pos());
        m_handleHover = onHandle;
        if (onHandle) {
            setCursor(Qt::SizeFDiagCursor);
        } else {
            unsetCursor();
        }
        update();
        if (started) {
            emit resizeFinished(m_card.id);
        }
        event->accept();
        return;
    }
    const bool didDrag = m_dragStarted;
    m_moving = false;
    m_dragStarted = false;
    QGraphicsObject::mouseReleaseEvent(event);
    if (didDrag) {
        emit moveFinished(m_card.id);
    }
}

void BoardCardItem::hoverMoveEvent(QGraphicsSceneHoverEvent *event)
{
    updateHoverCursor(event->pos());
    QGraphicsObject::hoverMoveEvent(event);
}

void BoardCardItem::hoverLeaveEvent(QGraphicsSceneHoverEvent *event)
{
    if (m_voiceHoverMs >= 0) {
        m_voiceHoverMs = -1;
        update();
    }
    if (m_handleHover || m_toggleHovered || m_voiceHovered) {
        m_handleHover = false;
        m_toggleHovered = false;
        m_voiceHovered = false;
        update();
    }
    if (!m_resizing) {
        unsetCursor();
    }
    QGraphicsObject::hoverLeaveEvent(event);
}

void BoardCardItem::mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        if (m_toggleVisible && m_editor == nullptr && toggleRect().contains(event->pos())) {
            event->accept();
            return;
        }
        if (m_card.kind == BoardCardKind::Note) {
            beginEditing();
            event->accept();
            return;
        }
        // 图片卡双击 = 打开原图（独立图片查看窗，按原图质量解码）。
        if (m_card.kind == BoardCardKind::Attachment
            && m_card.sourceKind == AttachmentKind::kImage) {
            emit openRequested(m_card.id);
            event->accept();
            return;
        }
        // 视频卡双击仍然"打开来源"（独立视频窗接管同一个播放模型）；就地播放走播放三角。
        if (m_card.kind == BoardCardKind::Attachment
            && m_card.sourceKind == AttachmentKind::kVideo) {
            emit openRequested(m_card.id);
            event->accept();
            return;
        }
        // 语音卡双击 = 就地播放/暂停（卡内播放条在低缩放下也画）；"打开来源"仍在右键菜单。
        if (m_card.kind == BoardCardKind::Attachment
            && m_card.sourceKind == AttachmentKind::kVoice) {
            emit playbackToggleRequested(m_card.id);
            event->accept();
            return;
        }
        // 其余格式的附件双击 = 用系统默认程序打开（与时间线里那一行一致）。
        if (m_card.kind == BoardCardKind::Attachment) {
            emit openRequested(m_card.id);
            event->accept();
            return;
        }
        // 时间线条目双击仍然“打开来源”。
        if (m_card.kind == BoardCardKind::Entry) {
            emit openRequested(m_card.id);
            event->accept();
            return;
        }
    }
    QGraphicsObject::mouseDoubleClickEvent(event);
}

void BoardCardItem::contextMenuEvent(QGraphicsSceneContextMenuEvent *event)
{
    emit contextMenuRequested(m_card.id, event->screenPos());
    event->accept();
}

void BoardCardItem::beginEditing()
{
    if (m_editor != nullptr || m_card.kind != BoardCardKind::Note) {
        return;
    }
    emit editStarted(m_card.id);

    QFont editFont = board_card_style::textFont(m_card);
    const qreal bodyWidth = qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad);
    const int naturalLines = displayText().isEmpty()
        ? 1
        : qMax(1, card_text::naturalLines(displayText(), int(bodyWidth), editFont));
    const qreal naturalHeight = naturalLines * QFontMetrics(editFont).lineSpacing();
    const qreal editorHeight = qBound<qreal>(kBoardEditorMinHeight, naturalHeight + kBoardEditorChrome,
                                             kBoardEditorMaxHeight);
    m_editingHeight = contentTop() + editorHeight + metaBottom();

    auto *panel = new QWidget;
    Theme::setTransparentBackground(panel);
    auto *panelLayout = new QVBoxLayout(panel);
    panelLayout->setContentsMargins(0, 0, 0, 0);
    panelLayout->setSpacing(8);

    auto *edit = new BoardNoteEdit(panel);
    m_editText = edit;
    edit->setPlaceholderText(QStringLiteral("写一句…"));
    edit->setPlainText(m_card.text);
    edit->setFont(editFont);
    edit->document()->setDefaultFont(editFont);
    edit->document()->setDocumentMargin(0);
    QTextOption editOption = edit->document()->defaultTextOption();
    editOption.setAlignment(board_card_style::textAlignment(m_card));
    edit->document()->setDefaultTextOption(editOption);
    edit->setAcceptRichText(false);
    edit->setFrameShape(QFrame::NoFrame);
    edit->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    edit->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // 与板右栏/来源栏同一根细滚动条；文字超出一张卡时才出现。
    edit->setVerticalScrollBar(new ThinScrollBar(Qt::Vertical, edit));
    edit->setStyleSheet(
        QStringLiteral("QTextEdit { background: transparent; color:%1; border:none; padding:0;"
                       " selection-background-color:%2; }")
            .arg(board_card_style::textInk(m_card).name(),
                 Theme::color(ThemeColor::AccentColor).name()));
    edit->saveHandler = [this]() { commitEditing(); };
    edit->cancelHandler = [this]() { cancelEditing(); };
    panelLayout->addWidget(edit, 1);

    auto *buttons = new QHBoxLayout;
    buttons->setContentsMargins(0, 0, 0, 0);
    buttons->setSpacing(8);
    buttons->addStretch(1);
    // 与时间线行内编辑卡同一套底排：70×36、圆角 10，取消是浅灰底，保存是绿色实心。
    // 卡被拖到很窄时两颗按钮一起收，不越过卡面（最小 40）。
    //
    // 颜色一律取**主题角色**，不取固定灰：`Gray100` 在暗色主题里仍是浅灰 #F3F4F6，
    // 便签在暗色板上编辑时那颗「取消」就会白得跟亮色主题一样（按钮一悬停又变回深灰，
    // 就是"获取焦点时背景不同步"的观感）。取消改为 SecondaryBackground 底 / HoverColor
    // 悬停：亮色下仍是原来的 #F3F4F6，暗色下是深灰底 + 稍亮一档的悬停。
    //
    // 另外，换主题时 `Theme::apply` 只按色值替换样式表，而亮色主题里
    // SecondaryBackground 与 HoverColor 恰好同值（#F3F4F6）——替换表按字段顺序只会
    // 认到先出现的那一个，打开着的编辑器就会得到"两个状态同色"之类的结果。所以每颗
    // 按钮都登记一次主题回调，换主题后按当前角色**重写**样式；纯白字写成 QSS 关键字
    // `white`，也不会被"浅色卡片底 #ffffff → 暗色 #1c1c1e"那条替换误染。
    const int editorButtonWidth =
        qBound(40, int((bodyWidth - buttons->spacing()) / 2.0), 70);
    const auto styleEditorButton = [editorButtonWidth](QPushButton *button, bool primary) {
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(editorButtonWidth, 36);
        const QColor background = primary ? Theme::color(ThemeColor::StatusGreen)
                                          : Theme::color(ThemeColor::SecondaryBackground);
        const QString foreground = primary
                                       ? QStringLiteral("white")
                                       : Theme::color(ThemeColor::SecondaryText).name();
        const QColor hover = primary ? Theme::color(ThemeColor::StatusGreen).darker(108)
                                     : Theme::color(ThemeColor::HoverColor);
        button->setStyleSheet(
            QStringLiteral("QPushButton { background:%1; color:%2; border:none; border-radius:10px; }"
                           "QPushButton:hover { background:%3; }")
                .arg(background.name(), foreground, hover.name()));
        board_type::apply(button, board_type::kControl, QFont::Medium);
    };
    auto *cancel = new QPushButton(QStringLiteral("取消"), panel);
    auto *save = new QPushButton(QStringLiteral("保存"), panel);
    styleEditorButton(cancel, false);
    styleEditorButton(save, true);
    Theme::onThemeChanged(cancel, [styleEditorButton, cancel]() { styleEditorButton(cancel, false); });
    Theme::onThemeChanged(save, [styleEditorButton, save]() { styleEditorButton(save, true); });
    connect(cancel, &QPushButton::clicked, this, [this]() { cancelEditing(); });
    connect(save, &QPushButton::clicked, this, [this]() { commitEditing(); });
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    panelLayout->addLayout(buttons);

    auto *proxy = new QGraphicsProxyWidget(this);
    proxy->setWidget(panel);
    proxy->setZValue(10);
    m_editor = proxy;
    // 编辑中仍然可以拖卡：文本区域由代理控件吃掉（拖字选词），卡头/边框仍走
    // 下面的 mousePressEvent；不要再把整张卡锁死。
    setFlag(ItemIsMovable, true);

    prepareGeometryChange();
    invalidateLayout();
    computeLayout();
    proxy->setPos(textRect().topLeft());
    proxy->resize(textRect().size());
    update();

    connect(edit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            this, [this](const QSizeF &) { relayoutEditor(); });
    edit->setFocus(Qt::MouseFocusReason);
    edit->moveCursor(QTextCursor::End);
    m_editor->setFocus(Qt::MouseFocusReason);
    QTimer::singleShot(0, this, [this]() {
        relayoutEditor();
        focusEditor();
    });
}

void BoardCardItem::focusEditor()
{
    if (m_editor == nullptr || m_editor->scene() == nullptr) {
        return;
    }
    // 嵌入式 QTextEdit 的键盘焦点要经过 QGraphicsView/场景；先把视图拿回来，
    // 否则窗口重新激活时焦点会停在搜索框上，打字打不进卡里。
    if (scene() != nullptr && !scene()->views().isEmpty()) {
        scene()->views().first()->setFocus(Qt::OtherFocusReason);
    }
    m_editor->setFocus(Qt::OtherFocusReason);
    if (m_editText != nullptr) {
        m_editText->setFocus(Qt::OtherFocusReason);
    }
}

void BoardCardItem::relayoutEditor()
{
    if (m_editor == nullptr || m_editText == nullptr || m_layoutingEditor) {
        return;
    }
    m_layoutingEditor = true;
    const int documentHeight = int(std::ceil(m_editText->document()->size().height()));
    const qreal editorHeight = qBound<qreal>(kBoardEditorMinHeight,
                                             documentHeight + kBoardEditorChrome,
                                             kBoardEditorMaxHeight);
    const qreal newHeight = contentTop() + editorHeight + metaBottom();
    if (qAbs(newHeight - m_editingHeight) > 0.5) {
        prepareGeometryChange();
        m_editingHeight = newHeight;
        invalidateLayout();
        computeLayout();
        m_editor->resize(QSizeF(qMax<qreal>(40.0, cardWidth() - 2.0 * kCardPad),
                               qMax<qreal>(kBoardEditorMinHeight, m_bodyTextHeight)));
        update();
        emit editorLayoutChanged(m_card.id);
    }
    m_layoutingEditor = false;
}

void BoardCardItem::commitEditingNow()
{
    commitEditing();
}

void BoardCardItem::cancelEditingNow()
{
    cancelEditing();
}

void BoardCardItem::debugCommitEditing(const QString &text)
{
    if (m_editText == nullptr) {
        return;
    }
    m_editText->setPlainText(text);
    commitEditing();
}

void BoardCardItem::finishEditing(bool save)
{
    if (m_editor == nullptr) {
        return;
    }
    QGraphicsProxyWidget *proxy = m_editor;
    const QString text = save && m_editText != nullptr ? m_editText->toPlainText().trimmed()
                                                       : m_card.text;
    m_editor = nullptr;
    m_editText = nullptr;
    // 先把编辑器摘出场景、收掉焦点，再改卡片高度：
    // - 它还挂在场景里删，会留下这一拍的鼠标/绘制事件（“点保存/取消点了十几下才崩”的根源）；
    // - 焦点必须在这一拍还掉，否则场景的焦点项会指向一个正在销毁的 QGraphicsProxyWidget。
    if (QWidget *panel = proxy->widget()) {
        panel->hide();
        panel->clearFocus();
    }
    proxy->clearFocus();
    if (proxy->scene() != nullptr) {
        proxy->scene()->removeItem(proxy);
    }
    prepareGeometryChange();
    m_editingHeight = -1.0;
    if (save) {
        m_card.text = text;
    }
    invalidateLayout();
    computeLayout();
    if (!m_card.fixedSize) {
        m_card.rect.setHeight(m_cachedHeight);
    }
    proxy->deleteLater();
    setFlag(ItemIsMovable, true);
    update();
    if (save) {
        emit textEdited(m_card.id, m_card.text);
    }
    emit editFinished(m_card.id);
}

void BoardCardItem::commitEditing()
{
    finishEditing(true);
}

void BoardCardItem::cancelEditing()
{
    finishEditing(false);
}

} // namespace jiwei
