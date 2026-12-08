// 分析板的一张卡（便签 + 时间线/附件/子目标引用卡）。
//
// 引用卡按快照绘制；来源在时由板窗 `setCard()` 就地更新，来源没了显示墓碑签。
// 附件卡的图片/视频缩略图复用 `MediaCaches`，且只在卡片可见、缩放 ≥ 50% 时请求。
// 图片的解码框按卡上本体的显示尺寸 × 设备像素比 × 当前缩放取档（最长边 256–2048），
// 放大后会换一张更清楚的；视频缩略图仍是异步抽帧那一份。
//
// 卡片自绘，不用 QWidget：缩放时 500 张卡不能各自变成一个窗口。只有正在编辑的那一张
// 临时挂一个 QGraphicsProxyWidget + 编辑面板（文本框 + 保存/取消）；正文默认最多 4 行，
// 超出的用「展开全文 / 收起」，状态随板保存。
#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QFont>
#include <QGraphicsObject>
#include <QImage>
#include <QString>

#include <memory>

#include "data/BoardModel.h"

class QEvent;
class QGraphicsProxyWidget;
class QGraphicsSceneContextMenuEvent;
class QGraphicsSceneHoverEvent;
class QGraphicsSceneMouseEvent;
class QTextEdit;
class QTextLayout;
class QTimer;

namespace jiwei
{

struct MediaCaches;

class BoardCardItem : public QGraphicsObject
{
    Q_OBJECT

public:
    enum { Type = UserType + 1 };
    explicit BoardCardItem(const BoardCard &card, MediaCaches *media, QString dataPath,
                           QGraphicsItem *parent = nullptr);
    ~BoardCardItem() override;

    int type() const override { return Type; }
    QRectF boundingRect() const override;
    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *widget) override;

    const BoardCard &card() const { return m_card; }
    QString id() const { return m_card.id; }
    /// 活引用就地更新：只换卡面内容与状态，**不换位置、不重建、不碰编辑器**。
    void setCard(const BoardCard &card);
    void setDataPath(const QString &dataPath);
    /// 板内视频状态（票 05）：在播时卡头出「正在播」呼吸点；画面被浮层接管时不再画播放三角；
    /// 画面让位（平移/缩放/拖卡/滚出视口）时改画「画面暂停显示…」。
    /// `positionMs` = 当前播放位置；**没在播**时它就是应用级模型记下的续播点，
    /// 卡面据此在缩略图上画一条停在原处的进度。
    void setPlaybackState(bool active, bool pictureVisible, qint64 positionMs = 0,
                          qint64 durationMs = -1, bool playing = false);
    /// 停播 / 切走时留下**最后看到的那一帧**：卡面在没有活跃画面时画它，
    /// 而不是回落到最早抽出来的缩略图。只对视频卡生效；换源时清掉。
    void setLastVideoFrame(const QImage &frame, qint64 positionMs = -1);
    bool hasLastVideoFrame() const { return !m_lastVideoFrame.isNull(); }
    /// 探针：切走后卡面记住的续播位置。
    qint64 debugVideoPositionMs() const { return m_videoPositionMs; }
    bool playbackActive() const { return m_playbackActive; }
    bool playbackPictureVisible() const { return m_pictureVisible; }
    /// 语音卡的内联播放态（票 05 改口径 / PLAN §2.6）：在播、播放/暂停、当前位置。
    /// 语音卡的进度条画在卡面里，状态由板窗按**唯一那一个播放模型**喂进来。
    /// `durationMs` 是模型量到的总长（`<0` = 不知道）：与时间线语音条同一条，优先于容器头。
    void setVoicePlayback(bool playing, qint64 positionMs, qint64 durationMs = -1);
    /// 语音卡那一行（右下角 `▶/⏸ + 进度 + 0:03 / 1:05`）真的画得出来吗。
    bool hasVoicePlayer() const;
    /// 语音卡播放按钮 / 进度条的矩形（鼠标命中与探针共用同一份几何）。
    QRectF voicePlayButtonRect() const;
    QRectF voiceProgressRect() const;
    qint64 voiceDurationMs() const { return m_voiceDurationMs; }
    qint64 voicePositionMs() const { return m_voiceDragging ? m_voiceDragMs : m_voicePositionMs; }
    bool voicePlaying() const { return m_voicePlaying; }
    /// 缩略图槽里的**本体**矩形（16:9 兜底盒或按帧比例）：板内视频宿主按它贴画面，
    /// 与卡片实际画出来的那一块是同一处（票 05 / 票 01 的尺寸函数）。
    QRectF thumbnailBodyRect() const;
    /// 探针：视频卡右上角那枚小播放钮的矩形（校验它没有压回画面正中）。
    QRectF debugVideoPlayButtonRect() const { return playButtonRect(); }
    /// 连线模式里的起点卡：画一圈强调（不改变选中态）。
    void setLinkSource(bool source);
    /// 展开/收起正文（最多 4 行 + 「展开全文」）。高度会跟着内容变。
    void setExpanded(bool expanded);
    /// 批量移动（多选/区域拖动）时由场景临时关掉逐张吸格，保持组内相对位置。
    void setIgnoreSnap(bool ignore) { m_ignoreSnap = ignore; }
    /// 双击便签进入就地编辑；窗口也用它来给新建的便签直接打开编辑器。
    void beginEditing();
    /// 把正在编辑的文字同步提交（不开启 focusOut 提交）。窗口在显式保存/重建/关窗前调。
    void commitEditingNow();
    /// 丢掉编辑器里的草稿并关闭（Esc / 点空白取消）。
    void cancelEditingNow();
    /// 把键盘焦点还给正在编辑的文本框（窗口重新激活时用）。
    void focusEditor();
    /// 打断这一张卡上还没松手的手势状态（拖动 / 缩放 / 语音进度条）。
    /// 撤销/重做可能把卡挪走或删掉；不清掉 `m_moveStart*`，下一次移动会沿旧轨迹跳回去。
    void cancelGestureState();
    /// 探针用：把编辑器里的文字换掉并提交（验证 focusOut 之外的同一条提交路径）。
    void debugCommitEditing(const QString &text);

    /// 探针（票 07）：这一张视频卡要过帧没有、真的解出没有、结论是哪一档。
    /// `decoded` 为 false 而 `requested` 为 true 且 `skipReason=overPixels` = 4K 卡被闸门挡住。
    bool debugThumbnailRequested() const { return m_thumbRequested; }
    bool debugThumbnailDecoded() const { return !m_thumbnail.isNull(); }
    /// 拖动状态（测试用）：按下后还没跨过起拖阈值时 moving=true / started=false。
    bool debugMoving() const { return m_moving; }
    bool debugDragStarted() const { return m_dragStarted; }
    QString debugVideoSkipReason() const { return m_videoSkipReason; }
    /// 从发请求到这一张帧回来花了多久（ms；没回来是 -1）。
    qint64 debugThumbnailFirstFrameMs() const { return m_thumbFirstFrameMs; }

    /// 探针（ADR-0106）：正文排版 / 缩略图缩放的次数。
    /// 同一屏连续重绘时，第二帧应只复用卡面缓存。
    static int debugTextLayoutBuildCount();
    static int debugThumbnailScaleCount();
    static void debugResetPaintCacheCounters();
    /// 探针：卡片真正重排的次数（内容/宽度/展开/固定尺寸真的变了才涨）。
    static int debugLayoutComputeCount();
    static void debugResetLayoutComputeCount();

signals:
    /// 卡面像素因为播放面变了（起播 / 停播 / 画面让位 / poster），不是位置 tick。
    /// 场景据此推进 content revision，让低缩放空闲快照只在这类变化时重抓。
    void contentChanged();
    void moveStarted(const QString &id);
    /// 位置真的变了才发：`oldPos` 是这一拍之前的位置，场景据此算一次位移。
    void moved(const QString &id, const QPointF &oldPos, const QPointF &newPos);
    /// 鼠标松手：一次拖动/缩放结束，窗口据此把这一手势的补丁落进历史。
    void moveFinished(const QString &id);
    /// 右下角手柄开始拖动（窗口借此压一次撤销快照，不移动卡片位置）。
    void resizeStarted(const QString &id);
    void resized(const QString &id, const QRectF &rect);
    void resizeFinished(const QString &id);
    void editStarted(const QString &id);
    void textEdited(const QString &id, const QString &text);
    /// 编辑器关闭（保存或取消都发）：窗口据此清掉“正在编辑哪张卡”。
    void editFinished(const QString &id);
    /// 编辑器随输入长高/缩回（窗口/场景据此重算连线锚点，不改卡片数据）。
    void editorLayoutChanged(const QString &id);
    /// 卡片正文的「展开全文 / 收起」被点了。
    void expandToggleRequested(const QString &id);
    /// 引用卡“打开来源”（时间线条目双击 / 右键菜单；语音双击改为就地播放）。
    void openRequested(const QString &id);
    /// 视频卡上那颗播放三角被点了：板窗把这一条交给唯一的播放模型（票 05）。
    void playbackToggleRequested(const QString &id);
    /// 语音卡进度条松手：板窗把定位交给唯一的播放模型（与时间线语音播放条同一条语义）。
    void voiceSeekRequested(const QString &id, qint64 positionMs);
    void contextMenuRequested(const QString &id, const QPoint &globalPos);

protected:
    QVariant itemChange(GraphicsItemChange change, const QVariant &value) override;
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseMoveEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseDoubleClickEvent(QGraphicsSceneMouseEvent *event) override;
    void hoverMoveEvent(QGraphicsSceneHoverEvent *event) override;
    void hoverLeaveEvent(QGraphicsSceneHoverEvent *event) override;
    void contextMenuEvent(QGraphicsSceneContextMenuEvent *event) override;

private:
    /// 起拖阈值（场景单位）：屏幕上的 `QApplication::startDragDistance()` 按当前缩放换算。
    /// 低缩放下 1px 抖动等于好几个世界单位；没有阈值时“点一下”会被吸附/挪位。
    qreal dragStartDistanceScene() const;
    /// 点在播放键/展开/缩放手柄这类会被控件动作提前 return 的位置时，补一次
    /// 普通选中的语义（Ctrl/Shift 保持 Qt 的多选习惯）；正常卡面仍交给 QGraphicsScene。
    void selectForControlPress(QGraphicsSceneMouseEvent *event);
    qreal headerHeight() const;
    /// 卡头那一行（角色 / 日期 / 类型 + 右侧状态）。普通便签没有这一行，正文直接从内边距开始。
    bool hasEyebrow() const;
    QString eyebrowText() const;
    QColor eyebrowInk() const;
    QRectF textRect() const;
    QRectF thumbnailRect() const;
    QRectF playButtonRect() const;
    qreal titleTop() const;
    qreal contentTop() const;
    qreal metaBottom() const;
    qreal cardWidth() const;
    /// 内容 / 宽度 / 展开 / 固定尺寸的指纹：`setCard` 先比它，键同就不重排。
    quint64 computeLayoutKey() const;
    void computeLayout() const;
    void invalidateLayout();
    QRectF toggleRect() const;
    bool hasThumbnail() const;
    bool isThumbnailKind() const;
    QRectF resizeHandleRect() const;
    void updateHoverCursor(const QPointF &pos);
    /// 视频槽的高度：有容器头显示尺寸时按比例把**整张卡的宽度**用满（最高 `kVideoSlotMaxHeight`），
    /// 读不出时仍回落到 96 的 16:9 槽。这样同一个视频在板上不再被压成一条窄画面。
    qreal thumbnailSlotHeight() const;
    bool isVoiceCard() const;
    /// 视频画面由场景播放器接管时，卡头不再重复「正在播」；语音卡仍用这一枚状态签。
    bool playbackBadgeVisible() const;
    QRectF voiceRowRect() const;
    QRectF voiceTimeRect() const;
    qint64 voiceSeekValueAt(qreal x) const;
    void paintVoicePlayer(QPainter *painter) const;
    void readMediaFacts();
    QString displayTitle() const;
    QString displayText() const;
    QString badgeText() const;
    /// 低缩放（<50%）时卡片几何仍按比例，只有这一行识别标签有**最小屏幕字号**；
    /// 否则 25% 全览下正文只剩 3px，整张板看起来就是空的。
    QString lowZoomPreviewText(bool *hasContent = nullptr) const;
    void paintLowZoomPreview(QPainter *painter, qreal lod, const QRectF &area) const;
    /// 低缩放（全览）的附件卡：统一的页图标 + 文件名/时长，不再画大三角或波形。
    void paintCompactAttachmentCard(QPainter *painter, const QRectF &rect, qreal lod) const;
    QString metaText() const;
    QString stateText() const;    QColor roleColor() const;
    /// 正文排版缓存（ADR-0106）：同一段文字、同一宽度/font/主题只排一次，重绘直接 draw。
    const QTextLayout &bodyTextLayout() const;
    void invalidateFaceCache() const;
    /// `lod` / `devicePixelRatio` 用来决定图片缩略图的解码尺寸：同一张卡在放大、
    /// 高 DPI 屏上要解得更清楚；已经够清楚时不再重复请求。
    void ensureThumbnail(qreal lod, qreal devicePixelRatio);
    void resetThumbnail();
    void paintThumbnail(QPainter *painter, qreal lod, qreal devicePixelRatio);
    void relayoutEditor();
    void finishEditing(bool save);
    void commitEditing();
    void cancelEditing();

    BoardCard m_card;
    /// `boundingRect()` 会被连线/场景频繁问（每条线两个端点），正文换行量一遍很贵；
    /// 卡面内容变化时置 -1，下一次重算。算出的“画哪段文字 / 要不要展开”也缓存在这里。
    mutable qreal m_cachedHeight = -1;
    mutable qreal m_bodyTextHeight = 0;
    /// 展开态“整段正文 + 收起那一行”需要的高度：resize 用它判断是否还保持展开，
    /// 不再单独排一遍正文。
    mutable qreal m_contentHeight = 0;
    mutable QString m_shownText;
    mutable bool m_toggleVisible = false;
    mutable QRectF m_toggleRect;
    /// 上次重排时的内容指纹（见 `computeLayoutKey`）。
    mutable quint64 m_layoutKey = 0;
    MediaCaches *m_media = nullptr;
    QString m_dataPath;
    QImage m_thumbnail;
    /// 最后一次播放/暂停时画面停住的那一帧（切走或停播后卡面用它，比重抽的缩略图准确）。
    QImage m_lastVideoFrame;
    /// 卡面缓存（ADR-0106）：正文排版行与缩放后的缩略图。内容/宽度/展开/主题变了才失效。
    mutable std::unique_ptr<QTextLayout> m_textLayout;
    mutable QString m_textLayoutText;
    mutable QFont m_textLayoutFont;
    mutable qreal m_textLayoutWidth = -1.0;
    /// 对齐也进缓存键：改左/中/右只重排这一张，不必重建整个 QTextLayout 的字体缓存口径。
    mutable Qt::Alignment m_textLayoutAlignment = Qt::AlignLeft;
    mutable bool m_textLayoutDark = false;
    mutable QImage m_scaledThumbnail;
    mutable QSize m_scaledThumbnailSize;
    mutable qint64 m_scaledThumbnailKey = 0;
    mutable bool m_scaledThumbnailDark = false;
    bool m_thumbRequested = false;
    bool m_thumbFailed = false;
    /// 票 07 探针：这一次抽帧的结论（`ok` / `overPixels` / `failed` / `pending`）。
    /// 只给 `--debug-board-media` 读；生产绘制不读它。
    QString m_videoSkipReason = QStringLiteral("pending");
    /// 票 07 探针：发请求 → 帧回来（`pending` 期间是 -1）。
    QElapsedTimer m_thumbTimer;
    qint64 m_thumbFirstFrameMs = -1;
    /// 板内视频（票 05）：在播、画面此刻是否由原生浮层接管（决定画三角还是占位文案）。
    bool m_playbackActive = false;
    bool m_pictureVisible = false;
    /// 当前这条视频**真的在放**（不是只停在暂停/续播点）。卡头「正在播」用它。
    bool m_videoPlaying = false;
    /// 视频当前/续播位置（没在播时是切走前停下的位置）。
    qint64 m_videoPositionMs = 0;
    /// 播放模型量到的视频时长（只进不退，切走后仍用它画续播进度）。
    qint64 m_videoModelDurationMs = -1;
    QTimer *m_liveTimer = nullptr;
    int m_livePhase = 0;
    /// 视频时长（容器头，来自 `MediaCaches::facts`）：构造时读一次存这里，
    /// `paint()` 不再每帧碰盘。读不出来保持 -1 → 角标写 `--:--`（与时间线同一条口径）。
    qint64 m_videoDurationMs = -1;
    /// 视频显示尺寸（同一份容器头）：决定卡上媒体槽的高度（按比例吃满卡宽）。
    QSize m_videoDisplaySize;
    /// 语音卡的时长（同一份容器头）：内联播放条在没起播时也要写得出 `0:04`。
    qint64 m_voiceDurationMs = -1;
    /// 语音卡此刻的播放态（板窗按唯一播放模型喂进来；不在播时 position=0）。
    bool m_voicePlaying = false;
    qint64 m_voicePositionMs = 0;
    /// 模型量到的时长（当前那一条才有）；`<0` 时回落到容器头那一次读数。
    qint64 m_voiceModelDurationMs = -1;
    bool m_voiceDragging = false;
    qint64 m_voiceDragMs = 0;
    /// 鼠标悬在进度条上那一点的位置（-1 = 没悬停）：与时间线语音条同一口径，
    /// 悬停读数写进时间标签，而不是另开一个气泡。
    qint64 m_voiceHoverMs = -1;
    bool m_mediaFactsRead = false;
    quint64 m_videoToken = 0;
    quint64 m_imageToken = 0;
    /// 图片缩略图**已经按多大的框解过**（`ImageThumbnailMemo` 的 box）：卡被放大或
    /// 换到高 DPI 屏后，要的框变大就再请求一张更清楚的；变小就继续用手里这张。
    QSize m_imageBox;
    bool m_linkSource = false;
    bool m_moving = false;
    bool m_movePushed = false;
    /// 起拖阈值：按下后还没超过阈值时只算点击，不挪卡、不吸格。
    bool m_dragStarted = false;
    /// 手势被撤销/重做打断：手还按着，但直到松开都不再让 Qt 的默认拖动挪这张卡。
    bool m_gestureCancelled = false;
    QPointF m_moveStartScenePos;
    QPointF m_moveStartItemPos;
    bool m_ignoreSnap = false;
    bool m_resizing = false;
    bool m_resizePushed = false;
    /// 缩放手柄也要跨过同一个阈值，避免“点右下角”把卡放大/缩小一档。
    bool m_resizeStarted = false;
    /// `ItemPositionChange` 记下旧位置，`ItemPositionHasChanged` 才发得出 old/new 两次位置。
    QPointF m_posBeforeChange;
    bool m_handleHover = false;
    bool m_toggleHovered = false;
    bool m_voiceHovered = false;
    QRectF m_resizeStartRect;
    QPointF m_resizeStartScenePos;
    /// 编辑器打开时卡片的临时高度（正文 + 按钮 + meta）；关掉后回到按内容/固定尺寸。
    qreal m_editingHeight = -1.0;
    bool m_layoutingEditor = false;
    QGraphicsProxyWidget *m_editor = nullptr;
    QTextEdit *m_editText = nullptr;
};

} // namespace jiwei
