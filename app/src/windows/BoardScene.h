// 分析板场景：把 BoardDocument 变成区域/卡片/连线项，并把移动、编辑、打开来源、
// 右键与连线删除信号转给窗口。
//
// 区域在卡片下面、连线在区域与卡片之间（z：区域 -10 / 连线 -5 / 卡片 1+）。
// 卡片之间不分类型、默认同一层；点击或选中的卡抬到所有卡之上（焦点直觉：谁在前台谁可见）。
// 区域拖动时由场景把“拖动开始时中心在区域里的卡”一起平移；删区域由窗口决定（不删卡）。
#pragma once

#include <QGraphicsScene>
#include <QHash>
#include <QPointer>
#include <QPoint>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include "data/BoardModel.h"
#include "windows/BoardDocumentPatch.h"
#include "windows/BoardLinkGraph.h"
#include "windows/BoardSceneUpdate.h"

namespace jiwei
{

class BoardCardItem;
class BoardFrameItem;
class BoardLinkItem;
class BoardLinkOverlayItem;
struct MediaCaches;
class BoardScene : public QGraphicsScene
{
    Q_OBJECT

public:
    /// `media` 由板窗持有租约；卡只在可见时向它要缩略图。允许为空（测试/纯场景）。
    explicit BoardScene(MediaCaches *media, QString dataPath, QObject *parent = nullptr);
    ~BoardScene() override;

    /// 数据目录可能运行时切换：附件路径按它解析。
    void setDataPath(const QString &dataPath);

    /// 清空并按文档重建。整板替换（打开/换模板/换数据目录）仍走这里；
    /// 结构性编辑与撤销/重做走 `applyDocumentPatch`，不再整块重建（ADR-0105）。
    void setDocument(const BoardDocument &document);

    /// 清空所有场景项（窗口析构用）。先压住 selectionChanged 的抬卡回调：
    /// `QGraphicsScene::clear()` 删选中项时会发信号，这时向量里还是旧指针。
    void clearContents();

    /// 增量变更（ADR-0105）：只增删/更新补丁里变了的卡、线、区域。
    /// `document` 是应用补丁**之后**的整份文档：连线密度与悬空端点以它为准。
    /// 保留候选 01 的邻域刷新：只对改动过的卡重算相邻连线。
    void applyDocumentPatch(const BoardDocument &document, const BoardDocumentPatch &patch);
    /// 同一份补丁的翻译已经由窗口算好：场景直接用它，避免同一拍翻两遍。
    void applyDocumentPatch(const BoardDocument &document, const BoardDocumentPatch &patch,
                            const BoardSceneUpdate &update);

    /// 探针：整板重建 / 增量应用各发生了几次（撤销/重做应只涨后者）。
    int debugFullBuildCount() const { return m_fullBuilds; }
    int debugIncrementalApplyCount() const { return m_incrementalApplies; }

    /// 内容 revision：结构 / 几何 / 绘制内容（含持久播放面）变化的单调计数。
    /// **纯动画 update() 不涨**（视频位置 tick、呼吸点、悬停高亮）——视图的空闲快照
    /// 只按它失效，不再因为“场景有 changed”就整场景重画（ADR-0117 的判据从枚举手势
    /// 收成“内容有没有变”）。
    quint64 contentRevision() const { return m_contentRevision; }
    /// 探针：增量维护的邻接表与“从当前连线重建一份”逐项一致。
    bool debugLinkGraphConsistent() const;

    const QVector<BoardCardItem *> &cardItems() const { return m_cards; }
    /// 当前选中的卡（不含区域/连线）；多选拖动用它取整组。
    QVector<BoardCardItem *> selectedCardItems() const;
    const QVector<BoardFrameItem *> &frameItems() const { return m_frames; }
    const QVector<BoardLinkItem *> &linkItems() const { return m_links; }
    BoardCardItem *cardItem(const QString &id) const;
    BoardFrameItem *frameItem(const QString &id) const;
    BoardLinkItem *linkItem(const QString &id) const;
    /// 区域拖动时跟着走的那些卡（中心落在区域内）；拖起与快照取的是同一份口径。
    QVector<BoardCardItem *> cardsInsideFrame(const QString &frameId) const;
    /// 这一次区域拖动真正会移动的卡（`beginFrameDrag` 算好，整个手势不变）。
    const QVector<BoardCardItem *> &frameDragCards() const { return m_frameDragCards; }

    /// 卡片同层：把这一张抬到所有卡之上（区域/连线的层级不动）。窗口/场景在
    /// 点击、选中、开始编辑时调用；只影响本次会话的叠放，不写进板文件。
    void raiseCardItem(BoardCardItem *item);

    /// 所有区域/卡片的世界包围盒（不含留白与连线；被筛选隐藏的卡也算）。
    /// 视图用它推 sceneRect；不在每次拖动中刷新，只在整批落定后算一次。
    QRectF contentBounds() const { return m_contentBounds; }
    /// 当前**看得见**的区域/卡片包围盒（筛选/搜索隐藏掉的卡不算）。
    /// “适应”按钮用它：与眼睛看到的一致；可平移范围仍用 `contentBounds()`。
    QRectF visibleContentBounds() const;

    /// 视图按“内容 bbox + 最小缩放下的半个视口”算出的可平移范围（sceneRect）。
    /// 只从这里改 sceneRect：它同时是 Qt 滚动范围的来源，也是平移的硬边界。
    void setPannableSceneRect(const QRectF &rect);

    /// 卡片几何变了（移动/缩放/展开/编辑高度/来源刷新）：只刷新与这些卡相连的连线，
    /// 再整片重算一次区域提示。空集合直接返回。
    void cardsGeometryChanged(const QSet<QString> &cardIds);

    /// 打断场景里还没松手的拖动 / 缩放（撤销/重做落在手势中途时用）。
    /// 只清手势临时状态，不改文档、卡片内容或选中态。
    void cancelActiveGesture();

    /// 区域拖动 / 探针：一次移动这些卡，刷新一次邻域，只发一条 `cardsMoved`。
    void moveCardsBy(const QStringList &cardIds, const QPointF &delta);

    /// 搜索 / 类型筛选把卡片隐藏后，把端点不可见的连线也藏起来。
    void refreshLinkVisibility();
    /// 只重算与这些卡相连的线（增量筛选/补丁邻域，ADR-0119/0120）。
    void refreshLinkVisibility(const QSet<QString> &cardIds);

    /// 密集板在低缩放（<35%）时，把 1000 条连线收进一个覆盖层批量 drawLines；
    /// 各连线 item 仍留在场景里负责命中/选择，只是不再自己 paint。
    void setLinksBatched(bool batched);
    bool linksBatched() const { return m_linksBatched; }
    /// 低缩放批量连线层（未启用/未创建时为空）。拖动时视图把它也当“活 item”
    /// 每帧重画，否则快照里的线在松手前不会跟着卡走。
    QGraphicsItem *linkOverlayItem() const;
    /// 正在拖动画布：覆盖层用无抗锯齿的细线，松手恢复；只在低缩放密集板上有影响。
    void setPanActive(bool active);

    /// 探针（ADR-0107）：批量绘制画了多少条线、合并成几次 drawLines。
    int debugBatchLinkDrawCount() const { return m_batchLinkDraws; }
    int debugBatchGroupCount() const { return m_batchGroups; }
    void debugResetBatchCounters()
    {
        m_batchLinkDraws = 0;
        m_batchGroups = 0;
    }

    /// 区域里没有卡时显示提示；有卡时收起。移动/编辑后窗口会再叫一次。
    void refreshFrameHints();

signals:
    void cardMoveStarted(const QString &id);
    /// 一拍一条：单卡拖动时 ids 只有一张，区域拖动时是一整批；窗口按 delta 更新文档。
    void cardsMoved(const QStringList &ids, const QPointF &delta);
    /// 叠放顺序变了（点选抬卡 / 多选整体抬卡）。原生视频宿主不能像场景 item 那样
    /// 被别的卡自然盖住，必须据此重算“这张卡还是不是最上层”。
    void cardsRaised();
    /// 这些卡的几何 / 可见性变了（拖动、缩放、展开、编辑高度、筛选隐藏）：原生视频
    /// 浮层与其它场景外宿主据此重算落点与遮挡。场景 item 自己不受影响。
    void geometryChanged(const QStringList &ids);
    /// 一份文档补丁已经落到场景（撤销/重做/结构编辑）：整批卡的几何可能都变了，
    /// 场景外宿主据此刷新一次；它不替 `geometryChanged` 决定邻域。
    void documentApplied(const BoardDocumentPatch &patch);
    void cardResizeStarted(const QString &id);
    void cardResized(const QString &id, const QRectF &rect);
    void cardEditStarted(const QString &id);
    void cardEditFinished(const QString &id);
    void cardTextEdited(const QString &id, const QString &text);
    void cardExpandToggleRequested(const QString &id);
    void cardOpenRequested(const QString &id);
    void cardPlaybackToggleRequested(const QString &id);
    void cardVoiceSeekRequested(const QString &id, qint64 positionMs);
    void cardContextMenuRequested(const QString &id, const QPoint &globalPos);
    void frameMoveStarted(const QString &id);
    void frameMoved(const QString &id, const QPointF &pos);
    void frameResizeStarted(const QString &id);
    void frameResized(const QString &id, const QRectF &rect);
    /// 一次拖动/缩放松手：窗口据此把这一手势的补丁落进历史。
    void gestureFinished();
    /// 内容包围盒变了（整板重建、结构补丁、一次手势落定）：视图重算可平移范围。
    /// `replace` = 整板重建：允许按新内容缩小；否则只扩不缩，避免移走最外圈的卡时
    /// 滚动范围把当前视角拉回去。
    void contentBoundsChanged(bool replace);
    void frameContextMenuRequested(const QString &id, const QPoint &globalPos);
    void frameRenameRequested(const QString &id);
    void linkDeleteRequested(const QString &id, const QPoint &globalPos);
    /// 手动弯折：窗口据此压撤销起点 / 在松手时把新弯折写进文档。
    void linkShapeEditStarted(const QString &id);
    void linkShapeEditFinished(const QString &id, const QPointF &bend);

protected:
    void mousePressEvent(QGraphicsSceneMouseEvent *event) override;
    void mouseReleaseEvent(QGraphicsSceneMouseEvent *event) override;

private:
    friend class BoardLinkOverlayItem;

    void beginFrameDrag(const QString &frameId);
    void onFrameMoved(const QString &frameId, const QPointF &pos);
    void onCardMoved(const QString &id, const QPointF &oldPos, const QPointF &newPos);

    /// 内容真的变了（不是 `update()` 动画）：推进 revision，让视图的空闲快照失效。
    void markContentChanged() { ++m_contentRevision; }

    /// 建项 + 接线；`setDocument` 与增量 upsert 共用同一份（不复制两份建卡逻辑）。
    void insertCardItem(const BoardCard &card);
    void insertFrameItem(const BoardFrame &frame);
    bool insertLinkItem(const BoardLink &link, int linkCount);
    void updateLinkItem(const BoardLink &link);
    void updateCardItem(const BoardCard &card);
    void updateFrameItem(const BoardFrame &frame);
    void deleteLinkItem(BoardLinkItem *item);
    /// 选中几张卡就按原来的相对顺序一起抬到最上面（框选/多选）。
    void raiseSelectedCards();
    void refreshLinkDensity();
    /// 用卡片/区域的**模型矩形**重算内容 bbox（不触发正文排版；不扫连线）。
    /// `replace` 只影响发出去的信号：整板重建允许缩小可平移范围，增量变更只扩不缩。
    void refreshContentBounds(bool replace = false);

    MediaCaches *m_media = nullptr;
    QString m_dataPath;
    QVector<BoardCardItem *> m_cards;
    QVector<BoardFrameItem *> m_frames;
    QVector<BoardLinkItem *> m_links;
    QHash<QString, BoardCardItem *> m_cardById;
    QHash<QString, BoardFrameItem *> m_frameById;
    QHash<QString, BoardLinkItem *> m_linkById;
    BoardLinkGraph m_linkGraph;
    /// 当前是不是“密集板”（>250 条线）：补丁不再每次给 1000 条线重设同一面旗。
    bool m_dense = false;
    /// 区域拖动/批量移动时压住每张卡各自的 moved，等整批落定再刷新一次。
    bool m_batching = false;
    /// 增量应用期间压住卡片/区域的 moved：程序性 setPos 不是用户拖动。
    int m_applyDepth = 0;
    int m_fullBuilds = 0;
    int m_incrementalApplies = 0;
    int m_batchLinkDraws = 0;
    int m_batchGroups = 0;
    BoardLinkOverlayItem *m_linkOverlay = nullptr;
    bool m_linksBatched = false;
    bool m_panActive = false;
    /// 场景重建中：`clear()` 会删掉选中的 item 并触发 selectionChanged，
    /// 这时向量/索引里还留着旧指针，不能再按选中态抬卡。
    bool m_rebuilding = false;
    /// 选中态变了先记一笔，等这一次鼠标交互结束再抬卡：不在 QGraphicsScene
    /// 分发鼠标按下/拖动的中途改 z（那会让“点一张卡直接拖”的第一下抓不稳）。
    bool m_sceneMouseDown = false;
    bool m_raisePending = false;
    QPointer<BoardCardItem> m_pressedCard;
    /// 下一次“抬到最上面”用的 z。所有卡默认同层（`1 + BoardCard::z`）。
    qreal m_topCardZ = 1.0;
    /// 内容 bbox（世界坐标）。只由 refreshContentBounds 更新；视图据此推 sceneRect。
    QRectF m_contentBounds;
    /// 内容 revision：只在渲染结果真的变了时 +1；纯动画 `update()` 不动它。
    quint64 m_contentRevision = 1;

    QString m_draggingFrameId;
    QPointF m_frameDragLastPos;
    QVector<BoardCardItem *> m_frameDragCards;
};

} // namespace jiwei
