// 分析板视图：画点阵底、平移/缩放、空白处双击、选中卡片的删除键。
//
// 平移不用滚动条（板窗不显示滚动条），直接改视图 transform；但 QGraphicsView
// 重算滚动范围时仍以 sceneRect 为界，所以 sceneRect 不是固定的大画布：它由
// “内容 bbox + 最小缩放下的半个视口”推出（见 boardPannableBounds），保证任何内容
// 都能拖到视口中间。适应/缩放仍走 resetTransform + scale。
#pragma once

#include <QByteArray>
#include <QGraphicsView>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QVector>

#include "data/BoardModel.h"

class QResizeEvent;
class QTimer;

namespace jiwei
{

class BoardCardItem;

class BoardView : public QGraphicsView
{
    Q_OBJECT

public:
    explicit BoardView(QGraphicsScene *scene, QWidget *parent = nullptr);

    /// 把内容放进视口。`minZoom` 是下限：按钮「适应」用默认的 25%，
    /// 打开板时传 `kBoardOpenMinZoom`，先给一个读得清正文的视角。
    void fitToContent(const QRectF &content, qreal minZoom = 0.25);
    /// 打开已有板：恢复上次保存的视角中心与缩放（越界夹到 25%–250%）。
    void restoreView(const QPointF &center, qreal zoom);
    void zoomBy(qreal factor);
    /// 回到 100%：同时把低缩放批量连线的状态切回来（起播视频时用）。
    void resetZoom();

    /// 视角/布局切换（适应、收起/展开侧栏）前清掉可能残留的拖拽快照与平移态。
    /// 正常松手后这些状态本来就是空的；上一次手势没收尾时，残留的快照会让下一张卡
    /// 看起来“选中了却不动”。
    void cancelInteraction();

    /// 板内视频浮层（票 05）用的两问：正在拖动画布 / 当前的 Space 与 Esc 归谁。
    bool isPanning() const { return m_panning; }
    void setSpacePlaysVideo(bool enabled) { m_spacePlaysVideo = enabled; }
    void setEscapeStopsPlayback(bool enabled) { m_escapeStopsPlayback = enabled; }

    /// 连线模式：从 `fromId` 出发，下一次点某张卡完成连线；Esc/点空白取消。
    void beginLink(const QString &fromId);
    void endLink();
    bool linkModeActive() const { return !m_linkFromId.isEmpty(); }

    /// 当前正在就地编辑的卡：点在它外面就先把编辑器提交掉（“点别处提交”）。
    /// 空字符串表示没有编辑器。
    void setEditingCardId(const QString &cardId);

    /// 探针（ADR-0108）：合成一段来回拖动，量每帧合并前后的更新次数与耗时。
    struct PanBurstStats
    {
        int events = 0;
        int updates = 0;
        int snapshotBuilds = 0;
        int snapshotPaints = 0;
        qint64 paintMicros = 0;
        qint64 maxPaintMicros = 0;
        qint64 snapshotBuildMicros = 0;
        qint64 maxSnapshotBuildMicros = 0;
        qint64 micros = 0;
    };
    PanBurstStats debugPanBurst(int events, bool coalescing, int intervalMs = 16);
    /// 探针：抓一帧“拖动中的快照”和同位置“完整重绘”的对照图。
    void debugPanSnapshotFrame(const QString &snapshotPath, const QString &fullPath);
    /// 探针：立即生成空闲快照（正常路径由 180ms 定时器触发）。
    void debugPreparePanSnapshot();
    int debugPanUpdateCount() const { return m_panUpdates; }
    void debugResetPanUpdateCount() { m_panUpdates = 0; }
    /// 探针（架构审查 08）：这一进程里 paintEvent 被调了多少次 / 清零。
    /// 低缩放空闲时如果还在涨，说明绘制过程中有人给自己排了下一帧。
    int debugPaintCount() const { return m_paintEvents; }
    void debugResetPaintCount() { m_paintEvents = 0; }
    qint64 debugLastPaintMicros() const { return m_lastPaintMicros; }
    /// 探针：空闲整场景快照生成了几次（内容 revision 门控的判据）。
    int debugIdleSnapshotBuildCount() const { return m_idleSnapshotBuilds; }
    /// 探针（ADR-0116）：关掉点阵只留底色，用来量“网格本身”那一笔。
    void debugSetGridVisible(bool visible) { m_gridVisible = visible; }
    /// 探针（ADR-0117）：合成一段“拖一张卡”，量手势期间预生成整场景快照的次数与绘制峰值。
    struct CardDragBurstStats
    {
        int steps = 0;
        int idleSnapshotBuilds = 0;
        qint64 idleSnapshotBuildMicros = 0;
        int gestureSnapshotBuilds = 0;
        int gestureSnapshotPaints = 0;
        qint64 paintMicros = 0;
        qint64 maxPaintMicros = 0;
        qint64 totalMicros = 0;
    };
    /// 探针：在给定卡上跑一段拖卡（空 = 视口里第一张可见卡）；`intervalMs` 模拟两拍之间
    /// 留给事件循环的时间。播放中/不播放都走同一条 `moveCardsBy` 路径。
    CardDragBurstStats debugCardDragBurst(int steps, int intervalMs = 10,
                                          const QString &cardId = QString());
    /// 探针（ADR-0118 的扩展）：合成一段“拖区域”，量搬快照前后一帧的成本。
    CardDragBurstStats debugFrameDragBurst(int steps, int intervalMs = 10);
    /// 探针：抓一帧“拖卡中的快照帧”和同位置“完整重绘”的对照图（ADR-0118）。
    void debugCardDragFrame(const QString &snapshotPath, const QString &fullPath);
    /// 探针 A/B（ADR-0117）：false 时恢复旧行为（手势期间也预生成整场景快照）。
    void debugSetGestureGuard(bool enabled) { m_gestureGuard = enabled; }
    /// 拖动快照里的“活 item”。卡 / 区域 / 连线都是 `QGraphicsObject`，用 `QPointer`
    /// 盯住销毁；批量连线覆盖层是纯 `QGraphicsItem`（不是 QObject），没有 QPointer 可用，
    /// 它的生命周期由“补丁 / 整板替换一发生就作废快照”兜住。
    struct DragLiveItem
    {
        QGraphicsItem *item = nullptr;
        QPointer<QObject> guard;
        bool objectBacked = false;
        bool alive() const { return item != nullptr && (!objectBacked || !guard.isNull()); }
    };

    /// 拖动快照 / 手势状态（测试用）。
    bool debugDragSnapshotActive() const { return m_dragSnapshotActive; }
    bool debugGestureActive() const { return m_gestureActive; }
    bool debugWheelPanning() const { return m_wheelPanning; }
    bool debugDragLiveContains(const QGraphicsItem *item) const
    {
        if (item == nullptr) {
            return false;
        }
        for (const DragLiveItem &live : m_dragLive) {
            if (live.item == item && live.alive()) {
                return true;
            }
        }
        return false;
    }
    /// 探针 A/B（ADR-0118）：false 时拖卡/拖区域/改大小仍按常规整屏重绘。
    void debugSetDragSnapshot(bool enabled) { m_dragSnapshotEnabled = enabled; }

signals:
    void emptyDoubleClicked(const QPointF &scenePos);
    void deleteSelectedRequested();
    void undoRequested();
    void redoRequested();
    void fitRequested();
    /// 来源栏拖进来：载荷是来源引用的小 JSON，落点是场景坐标。
    void sourceDropped(const QByteArray &data, const QPointF &scenePos);
    /// 连线模式：点到了目标卡 / 取消（点空白、Esc、右键）。
    void linkTargetClicked(const QString &cardId);
    void linkCancelled();
    /// 编辑器开着时点了别处：先提交草稿，再照常处理这一下点击。
    void editingDismissRequested();
    /// 编辑器开着时按了 Esc：丢掉草稿并关掉编辑器。
    void editingCancelRequested();
    /// 视图变换/尺寸变了：板内视频浮层按新的缩放与落点重算几何（票 05）。
    void viewportChanged();
    /// 一次平移 / 缩放输入（可能很密）：浮层立刻让位，最后一次输入后 300 ms 贴回。
    void interactionNudged();
    /// Space：当前选中/正在播的视频播放/暂停（由板窗决定 Space 归画面还是归平移）。
    void playPauseRequested();
    /// Esc：停止正在播的板内视频。
    void stopPlaybackRequested();

protected:
    void drawBackground(QPainter *painter, const QRectF &rect) override;
    /// 每次上屏前按当前缩放切换“密集板连线批量绘制”。
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;

private:
    QString cardIdAt(const QPoint &viewportPos) const;
    /// 卡片、区域、连线都算“可交互”：点在它们上面时不要开始平移画布。
    bool interactiveAt(const QPoint &viewportPos) const;
    void zoomAt(const QPoint &viewportPos, qreal factor);
    /// 平移的唯一入口：鼠标拖动与滚轮都往这里攒，一帧最多真正 translate 一次。
    void panBy(const QPointF &delta);
    /// 把这一拍攒下的平移一次应用；空位移直接返回。
    void applyPendingPan();
    /// 滚轮平移的一小段“会话”：低缩放时复用整场景快照，停手 160ms 后恢复完整画质。
    void beginWheelPan();
    void endWheelPan();
    /// 内容 bbox / 视口变了：把 sceneRect 重设为“内容 + 最小缩放下半视口”。
    /// `replace` = 整板重建；否则与当前范围取并集（只扩不缩，避免视角被拉回）。
    void updatePannableSceneRect(bool replace = false);
    /// 缩放跨过 0.35 阈值时切换批量连线层；`paintEvent` 里只做状态检查，不排帧。
    void updateLinkBatching();
    void scheduleIdlePanSnapshot();
    void buildIdlePanSnapshot();
    void invalidateIdlePanSnapshot();
    /// 手势（拖卡/拖区域/改大小/编辑）开始与结束：手势期间不预生成整场景快照（ADR-0117）。
    void startGesture();
    void endGesture();
    /// 拖卡时的快照（ADR-0118）：抓一张没有这些 item 的整场景图，拖动帧只搬它，
    /// 再把活的卡/线/区域画上去。02c 起拖区域、改卡大小、改区域大小也走这一条。
    enum class DragSnapshotKind
    {
        None,
        CardDrag,
        CardResize,
        FrameDrag,
        FrameResize,
    };
    bool beginDragSnapshot(const QVector<QGraphicsItem *> &liveItems);
    bool beginCardDragSnapshot(const QString &cardId);
    bool beginFrameDragSnapshot(const QString &frameId);
    bool beginFrameDragSnapshotFor(const QString &frameId, const QVector<BoardCardItem *> &cards);
    bool beginFrameResizeSnapshot(const QString &frameId);
    void scheduleDragSnapshot(DragSnapshotKind kind, const QString &id);
    void buildPendingDragSnapshot();
    void endDragSnapshot();
    void paintDragLive(QPainter *painter);
    void drawSnapshotCropped(QPainter *painter, const QPixmap &snapshot, const QRectF &target);
    /// 拖动快照（ADR-0109）：抓视口外一圈，拖动只 blit 它；超出边距再抓一张。
    void beginPanSnapshot();
    void refreshPanSnapshot();

    bool m_panning = false;
    /// 这一次按住之后是否**真的移动过**：只有移动过才让视频画面让位、才抓平移快照。
    /// 空板上单纯点一下不触发「画面暂停显示…」。
    bool m_panSnapshotStarted = false;
    QPoint m_lastPan;
    /// 鼠标移动先攒到这里，按一帧一次应用（ADR-0108）；松手立即补最后一拍。
    QPointF m_pendingPan;
    int m_panUpdates = 0;
    bool m_panCoalescing = true;
    QTimer *m_panTimer = nullptr;
    /// 滚轮平移会话：低缩放时借用整场景快照；滚轮停手后由 m_wheelEndTimer 收尾。
    bool m_wheelPanning = false;
    QTimer *m_wheelEndTimer = nullptr;
    /// 拖动期间的画面快照；offset 是视口坐标里已经累计的拖动位移（DIP）。
    QPixmap m_panSnapshot;
    QPointF m_panSnapshotOffset;
    bool m_panSnapshotWholeScene = false;
    QRectF m_panSceneRect;
    int m_panSnapshotBuilds = 0;
    int m_panSnapshotPaints = 0;
    bool m_gridVisible = true;
    /// 探针计数：paintEvent 调用次数（架构审查 08 的空闲自激判据）。
    int m_paintEvents = 0;
    int m_idleSnapshotBuilds = 0;
    qint64 m_idleSnapshotBuildMicros = 0;
    bool m_gestureActive = false;
    bool m_gestureGuard = true;
    bool m_dragSnapshotEnabled = true;
    bool m_dragSnapshotActive = false;
    QPixmap m_dragSnapshot;
    QRectF m_dragSceneRect;
    QVector<DragLiveItem> m_dragLive;
    int m_dragSnapshotBuilds = 0;
    int m_dragSnapshotPaints = 0;
    QPixmap m_idlePanSnapshot;
    QRectF m_idleSceneRect;
    qreal m_idleSnapshotScale = -1.0;
    /// 抓这张空闲快照时场景的 content revision；相同就不必重抓（动画 update 不涨）。
    quint64 m_idleSnapshotRevision = 0;
    QTimer *m_idleSnapshotTimer = nullptr;
    /// 是否已经按“内容 + 半视口”设过 sceneRect：第一次不并旧的默认画布。
    bool m_pannableSceneRectApplied = false;
    qint64 m_lastPaintMicros = 0;
    qint64 m_paintMicrosTotal = 0;
    qint64 m_maxPaintMicros = 0;
    qint64 m_snapshotBuildMicrosTotal = 0;
    qint64 m_maxSnapshotBuildMicros = 0;
    bool m_spaceDown = false;
    /// 板内视频在播（或选中了视频卡）时 Space 归"播放/暂停"，不再开始平移。
    bool m_spacePlaysVideo = false;
    /// 有板内视频在播时 Esc 归"停止"。
    bool m_escapeStopsPlayback = false;
    QString m_linkFromId;
    QString m_editingCardId;
    DragSnapshotKind m_pendingSnapshotKind = DragSnapshotKind::None;
    QString m_pendingSnapshotId;
    /// 这一下的按下先把编辑器提交掉了，且落点是空白：随后的双击不要再顺手新建便签。
    bool m_editorDismissedOnPress = false;
};

} // namespace jiwei
