#include "windows/BoardScene.h"

#include <QGraphicsSceneMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyleOptionGraphicsItem>
#include <QTransform>

#include <algorithm>
#include <utility>

#include "windows/BoardCardItem.h"
#include "windows/BoardFrameItem.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardSceneUpdate.h"
#include "theme/Theme.h"

namespace jiwei
{

namespace
{

/// 增量应用期间压住 moved：程序性 setPos 不是用户拖动。
class ApplyScope
{
public:
    explicit ApplyScope(int &depth)
        : m_depth(depth)
    {
        ++m_depth;
    }
    ~ApplyScope() { --m_depth; }

    ApplyScope(const ApplyScope &) = delete;
    ApplyScope &operator=(const ApplyScope &) = delete;

private:
    int &m_depth;
};

} // namespace

/// 低缩放批量绘制层（ADR-0107）：一个 item 画完所有可见连线，省掉 1000 次
/// QGraphicsItem paint 与 QPainter 状态切换。它不接受鼠标；命中/选择仍由各连线 item 负责。
class BoardLinkOverlayItem : public QGraphicsItem
{
public:
    explicit BoardLinkOverlayItem(BoardScene *scene)
        : m_scene(scene)
    {
        setZValue(-5);
        setAcceptedMouseButtons(Qt::NoButton);
        setFlag(ItemIsSelectable, false);
        setFlag(ItemIsFocusable, false);
        // 覆盖层的 boundingRect 是整块 sceneRect；没有这个标志，Qt 只会把
        // exposedRect 填成 boundingRect，按脏区裁剪就退化成整层重画。
        setFlag(ItemUsesExtendedStyleOption, true);
    }

    ~BoardLinkOverlayItem() override
    {
        if (m_scene != nullptr && m_scene->m_linkOverlay == this) {
            m_scene->m_linkOverlay = nullptr;
        }
    }

    QRectF boundingRect() const override
    {
        return m_scene != nullptr ? m_scene->sceneRect() : QRectF();
    }

    /// sceneRect 即将变化：覆盖层的 boundingRect 跟着 sceneRect 走，先通知场景旧矩形。
    void prepareSceneRectChange() { prepareGeometryChange(); }

    void paint(QPainter *painter, const QStyleOptionGraphicsItem *option,
               QWidget *) override
    {
        if (m_scene == nullptr || painter == nullptr) {
            return;
        }
        painter->save();
        // 覆盖层的 boundingRect 覆盖整块 sceneRect（低缩放平移要能画到任何地方），
        // 但每一帧只该画与这一块脏区相交的线。`exposedRect` 需要上面的
        // ItemUsesExtendedStyleOption 才是真实脏区，否则 Qt 会退回整份 boundingRect。
        QRectF exposed = option != nullptr ? option->exposedRect : boundingRect();
        if (exposed.isEmpty()) {
            exposed = boundingRect();
        }
        // 10px 余量：线宽、箭头与选中圆点都在路径外一点点。
        const QRectF cull = exposed.adjusted(-10.0, -10.0, 10.0, 10.0);
        if (m_scene->m_panActive) {
            // 拖动中的几帧不跟抗锯齿较劲：25% 下是 1.2px 细线，松手会重画完整画质。
            painter->setRenderHint(QPainter::Antialiasing, false);
        }
        painter->setBrush(Qt::NoBrush);
        // 每条线可能有自己的颜色与粗细；按"颜色 + 实际线宽 + 选中"缓存画笔，
        // 同一档线仍只付一次 QPen 构造，常见板（默认色/两档粗细）不会变慢。
        QHash<quint64, QPen> pens;
        int drawn = 0;
        // 覆盖层的 boundingRect 是整块 sceneRect，但这一帧只该画与脏区相交的线。
        // 低缩放时一次卡面 update / 语音 tick 只脏一张卡，这里就只付那几条线；
        // 全视口平移/缩放的场景遍历成本仍在（那是 1000 个 item 的事），不在这一笔。
        for (BoardLinkItem *link : m_scene->linkItems()) {
            if (!link->isVisible()) {
                continue;
            }
            // 水平/垂直线的外接矩形有一条边是 0，`QRectF::intersects()` 会直接判 false；
            // 先补 1px 再比，否则整条线会被误裁掉。
            if (!link->overviewBounds().adjusted(-1.0, -1.0, 1.0, 1.0).intersects(cull)) {
                continue;
            }
            const QLineF line = link->overviewLine();
            if (line.isNull()) {
                continue;
            }
            const bool selected = link->isSelected();
            const QColor color = link->overviewColor();
            const qreal width = qMax(1.2, link->link().width * 0.6);
            const quint64 key = (quint64(color.rgba()) << 16)
                | quint64(qRound(width * 10.0));
            auto found = pens.find(key);
            if (found == pens.end()) {
                found = pens.insert(key, QPen(color, width, Qt::SolidLine));
            }
            painter->setPen(found.value());
            // 普通板按缓存的真实路径画：25% 与 100% 是同一条曲线/直线/手动形状。
            // >250 条的密集板仍走端点直线，免得全览时为一千条贝塞尔付钱。
            if (link->denseLabels()) {
                painter->drawLine(line);
            } else {
                painter->drawPath(link->overviewPath());
            }
            if (selected) {
                // 选中不改线宽：在路径 25% / 75% 画两枚强调色小圆点（与正常绘制共用同一份画法）。
                QPainterPath selectedPath;
                if (link->denseLabels()) {
                    selectedPath.moveTo(line.p1());
                    selectedPath.lineTo(line.p2());
                } else {
                    selectedPath = link->overviewPath();
                }
                if (selectedPath.isEmpty()) {
                    selectedPath.moveTo(line.p1());
                    selectedPath.lineTo(line.p2());
                }
                paintBoardLinkSelectionMarkers(painter, selectedPath, link->link().width);
            }
            ++m_scene->m_batchLinkDraws;
            ++drawn;
        }
        if (drawn > 0) {
            ++m_scene->m_batchGroups;
        }
        // 覆盖层也要画手动弯折手柄：低缩放下它的内容被 ItemHasNoContents 挡掉了。
        for (BoardLinkItem *link : m_scene->linkItems()) {
            if (link == nullptr || !link->isVisible() || !link->showsBendHandle()) {
                continue;
            }
            const QPointF handle = link->bendHandlePos();
            if (!cull.contains(handle)) {
                continue;
            }
            painter->setPen(QPen(Theme::color(ThemeColor::BorderColor), 1.0));
            painter->setBrush(Theme::color(ThemeColor::CardBackground));
            painter->drawEllipse(handle, 5.0, 5.0);
        }
        painter->restore();
    }

private:
    BoardScene *m_scene = nullptr;
};

BoardScene::BoardScene(MediaCaches *media, QString dataPath, QObject *parent)
    : QGraphicsScene(parent)
    , m_media(media)
    , m_dataPath(std::move(dataPath))
{
    // 初始世界坐标；有内容后由视图按“内容 bbox + 最小缩放下的半个视口”重设。
    // Qt 的滚动范围仍以 sceneRect 为界（隐藏滚动条不改变这一点），所以它是平移的硬边界。
    setSceneRect(QRectF(-2000, -2000, 8000, 6000));
    setItemIndexMethod(QGraphicsScene::BspTreeIndex);
    // 低缩放时连线由覆盖层代画：选中态变了要让覆盖层重画一次（item 本身没有内容可刷）。
    // 抬卡延到这一次鼠标交互结束：选中常常发生在鼠标按下分发的中途，这时改 z 会让
    // 同一只手上的拖动抓不稳（“选中了但拖不动”）；松手后再抬，观感没有区别。
    connect(this, &QGraphicsScene::selectionChanged, this, [this]() {
        if (m_rebuilding) {
            return;
        }
        if (m_sceneMouseDown) {
            m_raisePending = true;
        } else {
            raiseSelectedCards();
        }
        if (m_linkOverlay != nullptr) {
            m_linkOverlay->update();
        }
    });
}

BoardScene::~BoardScene()
{
    // 场景析构时基类会删掉所有 item；若其中有选中的卡，selectionChanged 还可能再发。
    // 这时成员（m_cards 等）已经先析构了，断开自己的回调，别再让抬卡逻辑去碰它们。
    // 外部的接收者（窗口的右栏刷新）也不该在半销毁的场景上再跑一轮。
    blockSignals(true);
    disconnect(this, nullptr, this, nullptr);
}

void BoardScene::setDataPath(const QString &dataPath)
{
    if (m_dataPath == dataPath) {
        return;
    }
    m_dataPath = dataPath;
    for (BoardCardItem *item : m_cards) {
        item->setDataPath(dataPath);
    }
    markContentChanged();
}

void BoardScene::setPannableSceneRect(const QRectF &rect)
{
    if (rect.isEmpty() || rect == sceneRect()) {
        return;
    }
    // 低缩放覆盖层的 boundingRect 就是 sceneRect：先通知场景旧矩形要变，再改。
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->prepareSceneRectChange();
    }
    setSceneRect(rect);
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
}

void BoardScene::refreshContentBounds(bool replace)
{
    QRectF bounds;
    bool first = true;
    const auto add = [&bounds, &first](const QRectF &rect) {
        if (rect.isEmpty()) {
            return;
        }
        bounds = first ? rect : bounds.united(rect);
        first = false;
    };
    for (BoardFrameItem *frame : m_frames) {
        if (frame != nullptr) {
            add(frame->frame().rect);
        }
    }
    for (BoardCardItem *card : m_cards) {
        if (card != nullptr) {
            add(card->card().rect);
        }
    }
    const QRectF next = first ? QRectF() : bounds;
    if (next == m_contentBounds) {
        return;
    }
    m_contentBounds = next;
    emit contentBoundsChanged(replace);
}

QRectF BoardScene::visibleContentBounds() const
{
    QRectF bounds;
    bool first = true;
    const auto add = [&bounds, &first](const QRectF &rect) {
        if (rect.isEmpty()) {
            return;
        }
        bounds = first ? rect : bounds.united(rect);
        first = false;
    };
    for (BoardFrameItem *frame : m_frames) {
        if (frame != nullptr && frame->isVisible()) {
            add(frame->frame().rect);
        }
    }
    for (BoardCardItem *card : m_cards) {
        if (card != nullptr && card->isVisible()) {
            add(card->card().rect);
        }
    }
    return first ? QRectF() : bounds;
}

void BoardScene::setDocument(const BoardDocument &document)
{
    clearContents();
    ++m_fullBuilds;
    // 大板仍用 BSP：NoIndex 在 500 卡 / 1000 线的夹具上会把 items(rect) 退化成逐项扫描，
    // 平移时反而更慢（实测会卡住探针）。

    for (const BoardFrame &frame : document.frames) {
        insertFrameItem(frame);
    }
    for (const BoardCard &card : document.cards) {
        insertCardItem(card);
    }
    for (const BoardLink &link : document.links) {
        insertLinkItem(link, document.links.size());
    }
    m_dense = document.links.size() > 250;
    refreshLinkVisibility();
    refreshFrameHints();
    refreshContentBounds(true);
    markContentChanged();
}

void BoardScene::clearContents()
{
    // `QGraphicsScene::clear()` 删除选中项时可能再发 selectionChanged；这时 m_cards
    // 还留着即将失效的指针。先压住回调，删完再一起清向量/索引。
    const bool wasRebuilding = m_rebuilding;
    m_rebuilding = true;
    {
        // 连 BoardWindow 的 selectionChanged（刷新右栏/编辑态）也一起挡住：窗口析构时
        // 它不该在半删的场景上再跑一轮派生刷新。
        const QSignalBlocker blocker(this);
        QGraphicsScene::clear();
    }
    m_cards.clear();
    m_frames.clear();
    m_links.clear();
    m_cardById.clear();
    m_frameById.clear();
    m_linkById.clear();
    m_linkGraph = BoardLinkGraph();
    m_dense = false;
    m_draggingFrameId.clear();
    m_frameDragCards.clear();
    m_batching = false;
    m_applyDepth = 0;
    m_linksBatched = false;
    m_linkOverlay = nullptr;
    m_contentBounds = QRectF();
    m_topCardZ = 1.0;
    m_sceneMouseDown = false;
    m_raisePending = false;
    m_pressedCard = nullptr;
    m_rebuilding = wasRebuilding;
    markContentChanged();
}

void BoardScene::insertFrameItem(const BoardFrame &frame)
{
    auto *item = new BoardFrameItem(frame);
    addItem(item);
    m_frames.append(item);
    if (!frame.id.isEmpty()) {
        m_frameById.insert(frame.id, item);
    }
    connect(item, &BoardFrameItem::moveStarted, this, &BoardScene::beginFrameDrag);
    connect(item, &BoardFrameItem::moved, this, &BoardScene::onFrameMoved);
    connect(item, &BoardFrameItem::moveFinished, this,
            [this](const QString &) {
                refreshContentBounds();
                emit gestureFinished();
            });
    connect(item, &BoardFrameItem::resizeStarted, this, &BoardScene::frameResizeStarted);
    connect(item, &BoardFrameItem::resized, this,
            [this](const QString &id, const QRectF &rect) {
                refreshFrameHints();
                emit frameResized(id, rect);
            });
    connect(item, &BoardFrameItem::resizeFinished, this,
            [this](const QString &) {
                refreshContentBounds();
                emit gestureFinished();
            });
    connect(item, &BoardFrameItem::contextMenuRequested, this,
            &BoardScene::frameContextMenuRequested);
    connect(item, &BoardFrameItem::renameRequested, this, &BoardScene::frameRenameRequested);
}

void BoardScene::insertCardItem(const BoardCard &card)
{
    auto *item = new BoardCardItem(card, m_media, m_dataPath);
    // 卡片默认同一层（`1 + BoardCard::z`）：同 z 由 Qt 按插入顺序画，后来者在上。
    // 点击/选中后再由 raiseCardItem 抬到所有卡之上。
    const qreal cardZ = 1.0 + card.z;
    item->setZValue(cardZ);
    m_topCardZ = qMax(m_topCardZ, cardZ);
    addItem(item);
    m_cards.append(item);
    if (!card.id.isEmpty()) {
        m_cardById.insert(card.id, item);
    }
    connect(item, &BoardCardItem::moveStarted, this, &BoardScene::cardMoveStarted);
    connect(item, &BoardCardItem::moved, this, &BoardScene::onCardMoved);
    connect(item, &BoardCardItem::moveFinished, this,
            [this](const QString &) {
                refreshContentBounds();
                emit gestureFinished();
            });
    connect(item, &BoardCardItem::resizeStarted, this, &BoardScene::cardResizeStarted);
    connect(item, &BoardCardItem::resized, this,
            [this](const QString &id, const QRectF &rect) {
                cardsGeometryChanged(QSet<QString>{id});
                emit cardResized(id, rect);
            });
    connect(item, &BoardCardItem::resizeFinished, this,
            [this](const QString &) {
                refreshContentBounds();
                emit gestureFinished();
            });
    connect(item, &BoardCardItem::editStarted, this,
            [this, item](const QString &id) {
                // 编辑器拿到焦点时这张卡也该在最上面（探针/程序性 beginEditing 不一定先选中）。
                raiseCardItem(item);
                emit cardEditStarted(id);
            });
    connect(item, &BoardCardItem::editFinished, this,
            [this](const QString &id) {
                cardsGeometryChanged(QSet<QString>{id});
                refreshContentBounds();
                emit cardEditFinished(id);
            });
    connect(item, &BoardCardItem::editorLayoutChanged, this,
            [this](const QString &id) { cardsGeometryChanged(QSet<QString>{id}); });
    // 播放面的持久变化（起播 / 停播 / 画面让位 / poster）不是位置 tick：
    // 它改变卡面像素，但不经过文档补丁，所以由这里把 content revision 推一格。
    connect(item, &BoardCardItem::contentChanged, this, [this]() { markContentChanged(); });
    connect(item, &BoardCardItem::textEdited, this, &BoardScene::cardTextEdited);
    connect(item, &BoardCardItem::expandToggleRequested, this,
            &BoardScene::cardExpandToggleRequested);
    connect(item, &BoardCardItem::openRequested, this, &BoardScene::cardOpenRequested);
    connect(item, &BoardCardItem::playbackToggleRequested, this,
            &BoardScene::cardPlaybackToggleRequested);
    connect(item, &BoardCardItem::voiceSeekRequested, this, &BoardScene::cardVoiceSeekRequested);
    connect(item, &BoardCardItem::contextMenuRequested, this,
            &BoardScene::cardContextMenuRequested);
}

bool BoardScene::insertLinkItem(const BoardLink &link, int linkCount)
{
    if (link.id.isEmpty()) {
        return false;
    }
    BoardCardItem *from = cardItem(link.from);
    BoardCardItem *to = cardItem(link.to);
    if (from == nullptr || to == nullptr) {
        return false; // 悬空连线：模型读入时已丢掉；增量补丁也按同一口径兜底
    }
    if (BoardLinkItem *existing = m_linkById.value(link.id, nullptr)) {
        deleteLinkItem(existing);
    }
    auto *item = new BoardLinkItem(link, from, to);
    addItem(item);
    m_links.append(item);
    m_linkById.insert(link.id, item);
    m_linkGraph.add(link);
    item->setDenseLabels(linkCount > 250);
    item->setFlag(QGraphicsItem::ItemHasNoContents, m_linksBatched);
    connect(item, &BoardLinkItem::deleteRequested, this, &BoardScene::linkDeleteRequested);
    connect(item, &BoardLinkItem::geometryChanged, this, [this](const QString &) {
        if (m_linkOverlay != nullptr) {
            m_linkOverlay->update();
        }
    });
    connect(item, &BoardLinkItem::bendEditStarted, this, &BoardScene::linkShapeEditStarted);
    connect(item, &BoardLinkItem::bendEditFinished, this, &BoardScene::linkShapeEditFinished);
    return true;
}

void BoardScene::updateLinkItem(const BoardLink &link)
{
    BoardLinkItem *item = m_linkById.value(link.id, nullptr);
    if (item == nullptr) {
        insertLinkItem(link, m_links.size());
        return;
    }
    if (item->link().from != link.from || item->link().to != link.to) {
        // 端点变了就是拓扑变了：按删旧建新处理（当前编辑不会走到这里）。
        insertLinkItem(link, m_links.size());
        return;
    }
    if (item->link() == link) {
        return;
    }
    m_linkGraph.remove(item->link());
    item->setLink(link);
    m_linkGraph.add(link);
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
}

void BoardScene::updateCardItem(const BoardCard &card)
{
    BoardCardItem *item = m_cardById.value(card.id, nullptr);
    if (item == nullptr) {
        return;
    }
    item->setCard(card);
    if (item->pos() != card.rect.topLeft()) {
        item->setPos(card.rect.topLeft());
    }
    // 叠放顺序是场景的会话状态（焦点抬卡），不能因为一次正文/来源更新把卡打回底层。
}

void BoardScene::raiseCardItem(BoardCardItem *item)
{
    if (item == nullptr || !m_cards.contains(item)) {
        return;
    }
    item->setZValue(++m_topCardZ);
    markContentChanged();
    emit cardsRaised();
}

void BoardScene::raiseSelectedCards()
{
    if (m_rebuilding) {
        return; // `clear()` 期间向量/索引未清，别按旧指针找选中项
    }
    // 只问 Qt 已经维护的选中集，不再扫全部卡（500 张时选中一张也要走一遍全表）。
    QVector<BoardCardItem *> selected;
    for (QGraphicsItem *item : selectedItems()) {
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
            selected.append(card);
        }
    }
    if (selected.isEmpty()) {
        return;
    }
    // 框选/多选：保持它们原来的前后关系，只整体抬到未选中的卡之上。
    std::stable_sort(selected.begin(), selected.end(),
                     [](const BoardCardItem *left, const BoardCardItem *right) {
                         return left->zValue() < right->zValue();
                     });
    for (BoardCardItem *card : selected) {
        card->setZValue(++m_topCardZ);
    }
    markContentChanged();
    emit cardsRaised();
}

void BoardScene::mousePressEvent(QGraphicsSceneMouseEvent *event)
{
    m_sceneMouseDown = true;
    m_raisePending = false;
    m_pressedCard = nullptr;
    // 只记下按的是哪张卡；真正的 z 变化等松手后再做。选中态变化也可能发生在
    // 这次按下分发的中途，它们都会被 m_sceneMouseDown 压到 release。
    QGraphicsItem *hit = itemAt(event->scenePos(), QTransform());
    while (hit != nullptr && qgraphicsitem_cast<BoardCardItem *>(hit) == nullptr) {
        hit = hit->parentItem(); // 命中编辑器的代理控件时，向上找回它的卡
    }
    if (auto *card = qgraphicsitem_cast<BoardCardItem *>(hit)) {
        m_pressedCard = card;
    }
    QGraphicsScene::mousePressEvent(event);
}

void BoardScene::mouseReleaseEvent(QGraphicsSceneMouseEvent *event)
{
    QGraphicsScene::mouseReleaseEvent(event);
    m_sceneMouseDown = false;
    if (m_raisePending) {
        m_raisePending = false;
        raiseSelectedCards();
    } else if (m_pressedCard != nullptr) {
        // 点的是已经选中的卡：没有 selectionChanged，也要“谁被点谁到最上面”。
        raiseCardItem(m_pressedCard);
    }
    m_pressedCard = nullptr;
}

void BoardScene::updateFrameItem(const BoardFrame &frame)
{
    BoardFrameItem *item = m_frameById.value(frame.id, nullptr);
    if (item != nullptr) {
        item->setFrame(frame);
    }
}

void BoardScene::deleteLinkItem(BoardLinkItem *item)
{
    if (item == nullptr) {
        return;
    }
    m_linkGraph.remove(item->link());
    m_links.removeOne(item);
    m_linkById.remove(item->id());
    removeItem(item);
    delete item;
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
}

bool BoardScene::debugLinkGraphConsistent() const
{
    BoardLinkGraph rebuilt;
    QVector<BoardLink> live;
    live.reserve(m_links.size());
    for (BoardLinkItem *item : m_links) {
        live.append(item->link());
    }
    rebuilt.build(live);
    return rebuilt.sameTopology(m_linkGraph);
}

void BoardScene::refreshLinkDensity()
{
    const bool dense = m_links.size() > 250;
    if (dense == m_dense) {
        return; // 补丁每拍都会走到这里：密度没跨过阈值就别给 1000 条线重设同一面旗
    }
    m_dense = dense;
    for (BoardLinkItem *item : m_links) {
        item->setDenseLabels(dense);
    }
}

void BoardScene::applyDocumentPatch(const BoardDocument &document,
                                    const BoardDocumentPatch &patch)
{
    applyDocumentPatch(document, patch, boardSceneUpdate(patch));
}

void BoardScene::applyDocumentPatch(const BoardDocument &document,
                                    const BoardDocumentPatch &patch,
                                    const BoardSceneUpdate &update)
{
    if (update.isEmpty()) {
        return;
    }
    ApplyScope scope(m_applyDepth);
    ++m_incrementalApplies;

    // 先删：删线 → 删卡（顺带摘掉仍挂在它上面的线）→ 删区域。
    // 批量删除时向量只压一次：逐项 `removeOne` 在整个多选里是 O(N²)。
    // 删除期间屏蔽场景信号：`removeItem` 会从选中集里摘 item 并发 selectionChanged，
    // 那时 m_cards 还留着即将失效的指针，抬卡回调不能在这中间跑进来。
    QSet<BoardLinkItem *> removedLinks;
    QSet<BoardCardItem *> removedCards;
    QSet<BoardFrameItem *> removedFrames;
    bool removedAny = false;
    bool selectionTouched = false;
    {
        const QSignalBlocker blocker(this);
        const auto deleteLinkNow = [&](BoardLinkItem *item) {
            if (item == nullptr || removedLinks.contains(item)) {
                return;
            }
            selectionTouched = selectionTouched || item->isSelected();
            removedLinks.insert(item);
            m_linkGraph.remove(item->link());
            m_linkById.remove(item->id());
            removeItem(item);
            delete item;
            removedAny = true;
        };
        for (const QString &linkId : update.removeLinkIds) {
            deleteLinkNow(m_linkById.value(linkId, nullptr));
        }
        for (const QString &cardId : update.removeCardIds) {
            BoardCardItem *card = m_cardById.value(cardId, nullptr);
            if (card == nullptr) {
                continue;
            }
            // 只问邻接表里与这张卡相连的线，不再扫 1000 条找悬空线。
            const QSet<QString> dangling = m_linkGraph.linksTouching(QSet<QString>{cardId});
            for (const QString &linkId : dangling) {
                deleteLinkNow(m_linkById.value(linkId, nullptr));
            }
            selectionTouched = selectionTouched || card->isSelected();
            removedCards.insert(card);
            m_cardById.remove(cardId);
            removeItem(card);
            delete card;
            removedAny = true;
        }
        for (const QString &frameId : update.removeFrameIds) {
            BoardFrameItem *frame = m_frameById.value(frameId, nullptr);
            if (frame == nullptr) {
                continue;
            }
            selectionTouched = selectionTouched || frame->isSelected();
            removedFrames.insert(frame);
            m_frameById.remove(frameId);
            removeItem(frame);
            delete frame;
            removedAny = true;
        }
        const auto compactRemoved = [](auto &items, const auto &removed) {
            if (removed.isEmpty()) {
                return;
            }
            items.erase(std::remove_if(items.begin(), items.end(),
                                       [&removed](auto *item) { return removed.contains(item); }),
                        items.end());
        };
        compactRemoved(m_links, removedLinks);
        compactRemoved(m_cards, removedCards);
        compactRemoved(m_frames, removedFrames);
        if (removedAny) {
            // 信号被挡住，补一次重绘，避免删掉的 item 在屏幕上留残影。
            QGraphicsScene::update();
        }
    }
    if (selectionTouched) {
        // 信号屏蔽期间被摘掉的选中项：现在向量/索引已经一致，补发一次即可。
        emit selectionChanged();
    }

    // 后加/换：区域 → 卡 → 线（端点必须先存在）。
    for (const BoardFrame &frame : update.upsertFrames) {
        if (m_frameById.contains(frame.id)) {
            updateFrameItem(frame);
        } else {
            insertFrameItem(frame);
        }
    }
    for (const BoardCard &card : update.upsertCards) {
        if (m_cardById.contains(card.id)) {
            updateCardItem(card);
        } else {
            insertCardItem(card);
        }
    }
    for (const BoardLink &link : update.upsertLinks) {
        if (m_linkById.contains(link.id)) {
            updateLinkItem(link);
        } else {
            insertLinkItem(link, document.links.size());
        }
    }
    refreshLinkDensity();

    // 派生事实只动邻域：可见性只问与“这些变了的卡”相连的线；图由插入/删除顺手维护。
    QSet<QString> changedCards;
    changedCards.reserve(update.upsertCards.size() + update.removeCardIds.size()
                         + update.geometryCardIds.size());
    for (const BoardCard &card : update.upsertCards) {
        changedCards.insert(card.id);
    }
    for (const QString &id : update.removeCardIds) {
        changedCards.insert(id);
    }
    for (const QString &id : update.geometryCardIds) {
        changedCards.insert(id);
    }
    const QSet<QString> touchedLinks = m_linkGraph.linksTouching(changedCards);
    for (const QString &linkId : touchedLinks) {
        if (BoardLinkItem *link = m_linkById.value(linkId, nullptr)) {
            link->updateVisibility();
        }
    }
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }

    if (!update.geometryCardIds.isEmpty()) {
        QSet<QString> changed;
        for (const QString &id : update.geometryCardIds) {
            changed.insert(id);
        }
        cardsGeometryChanged(changed);
    } else if (update.frameHintsDirty) {
        // 内容只改了固定卡的正文/角色、或区域只改标题/颜色时，卡的几何与区域归属
        // 都没变：不必再跑一次 O(区域 × 卡) 的空提示重算。
        refreshFrameHints();
    }
    refreshContentBounds();
    markContentChanged();
    // 补丁是一整批变化：删掉的卡可能正是原生视频浮层当前贴着的那一张。
    // 场景之外的宿主只认这条事实，不再逐个订阅 cardsMoved / cardResized / cardEditFinished。
    emit documentApplied(patch);
}

BoardCardItem *BoardScene::cardItem(const QString &id) const
{
    return m_cardById.value(id, nullptr);
}

QVector<BoardCardItem *> BoardScene::selectedCardItems() const
{
    QVector<BoardCardItem *> cards;
    for (QGraphicsItem *item : selectedItems()) {
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
            cards.append(card);
        }
    }
    return cards;
}

BoardFrameItem *BoardScene::frameItem(const QString &id) const
{
    return m_frameById.value(id, nullptr);
}

BoardLinkItem *BoardScene::linkItem(const QString &id) const
{
    return m_linkById.value(id, nullptr);
}

void BoardScene::cardsGeometryChanged(const QSet<QString> &cardIds)
{
    if (cardIds.isEmpty()) {
        return;
    }
    const QSet<QString> touched = m_linkGraph.linksTouching(cardIds);
    for (const QString &linkId : touched) {
        if (BoardLinkItem *link = m_linkById.value(linkId, nullptr)) {
            link->updateGeometry();
        }
    }
    // 区域提示只算几何，不解码、不建控件；实测一次 0.04ms，一拍只调一次。
    refreshFrameHints();
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
    markContentChanged();
    emit geometryChanged(cardIds.values());
}

void BoardScene::cancelActiveGesture()
{
    // 按下的那张卡（可能同时带着多选整组移动）与正在拖的区域各清一次；
    // 下一次鼠标移动会从新的卡片/区域位置重新起算，不会沿撤销前的轨迹跳回去。
    if (BoardCardItem *card = m_pressedCard.data()) {
        card->cancelGestureState();
    }
    m_pressedCard = nullptr;
    if (BoardFrameItem *frame = frameItem(m_draggingFrameId)) {
        frame->cancelGestureState();
    }
    m_draggingFrameId.clear();
    m_frameDragLastPos = QPointF();
    m_frameDragCards.clear();
    m_batching = false;
    m_sceneMouseDown = false;
    m_raisePending = false;
}

void BoardScene::onCardMoved(const QString &id, const QPointF &oldPos, const QPointF &newPos)
{
    if (m_batching || m_applyDepth > 0) {
        return; // 整批移动由 moveCardsBy 落定后统一刷新；补丁应用不是用户拖动
    }
    const QPointF delta = newPos - oldPos;
    if (delta.isNull()) {
        return;
    }
    cardsGeometryChanged(QSet<QString>{id});
    emit cardsMoved(QStringList{id}, delta);
}

void BoardScene::moveCardsBy(const QStringList &cardIds, const QPointF &delta)
{
    if (cardIds.isEmpty() || delta.isNull()) {
        return;
    }
    m_batching = true;
    QStringList moved;
    QSet<QString> seen;
    for (const QString &id : cardIds) {
        if (seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        if (BoardCardItem *card = cardItem(id)) {
            // 批量移动保持组内相对位置：不在这里逐张吸格（吸附由调用方按整组算）。
            card->setIgnoreSnap(true);
            card->setPos(card->pos() + delta);
            card->setIgnoreSnap(false);
            moved.append(id);
        }
    }
    m_batching = false;
    if (moved.isEmpty()) {
        return;
    }
    cardsGeometryChanged(seen);
    emit cardsMoved(moved, delta);
}

void BoardScene::refreshLinkVisibility()
{
    for (BoardLinkItem *item : m_links) {
        item->updateVisibility();
    }
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
    markContentChanged();
    // 整批筛选后卡的可见性可能变了：把“这一整批”交给场景外宿主重算一次。
    QStringList ids;
    ids.reserve(m_cards.size());
    for (const BoardCardItem *card : m_cards) {
        ids.append(card->id());
    }
    emit geometryChanged(ids);
}

void BoardScene::refreshLinkVisibility(const QSet<QString> &cardIds)
{
    if (cardIds.isEmpty()) {
        return;
    }
    const QSet<QString> touched = m_linkGraph.linksTouching(cardIds);
    for (const QString &linkId : touched) {
        if (BoardLinkItem *item = m_linkById.value(linkId, nullptr)) {
            item->updateVisibility();
        }
    }
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
    markContentChanged();
    // 局部筛选：只有这些卡的可见性变了。
    emit geometryChanged(cardIds.values());
}

QGraphicsItem *BoardScene::linkOverlayItem() const
{
    return m_linkOverlay;
}

void BoardScene::setLinksBatched(bool batched)
{
    if (m_linksBatched == batched) {
        // **状态没变就不排帧**：`paintEvent` 每帧都会问一次，已批量时这里若还
        // `overlay->update()`，覆盖层（boundingRect = 整块 sceneRect）就会在绘制
        // 过程中给自己排下一帧——低缩放空闲时持续烧 CPU（架构审查 08）。
        return;
    }
    m_linksBatched = batched;
    if (batched && m_linkOverlay == nullptr) {
        m_linkOverlay = new BoardLinkOverlayItem(this);
        addItem(m_linkOverlay);
    }
    for (BoardLinkItem *item : m_links) {
        // 覆盖层负责画；item 仍留在场景里做命中/选择/右键删除。
        item->setFlag(QGraphicsItem::ItemHasNoContents, batched);
    }
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->setVisible(batched);
        m_linkOverlay->update();
    }
    markContentChanged();
}

void BoardScene::setPanActive(bool active)
{
    if (m_panActive == active) {
        return;
    }
    m_panActive = active;
    if (m_linkOverlay != nullptr) {
        m_linkOverlay->update();
    }
}

void BoardScene::refreshFrameHints()
{
    for (BoardFrameItem *frame : m_frames) {
        int count = 0;
        for (BoardCardItem *card : m_cards) {
            const QRectF rect(card->scenePos(), card->boundingRect().size());
            if (boardCenterInFrame(rect, frame->frame().rect)) {
                ++count;
            }
        }
        frame->setHintVisible(count == 0);
    }
    markContentChanged();
}

void BoardScene::beginFrameDrag(const QString &frameId)
{
    BoardFrameItem *frame = frameItem(frameId);
    if (frame == nullptr) {
        return;
    }
    m_draggingFrameId = frameId;
    m_frameDragLastPos = frame->pos();
    m_frameDragCards = cardsInsideFrame(frameId);
    emit frameMoveStarted(frameId);
}

QVector<BoardCardItem *> BoardScene::cardsInsideFrame(const QString &frameId) const
{
    QVector<BoardCardItem *> cards;
    BoardFrameItem *frame = frameItem(frameId);
    if (frame == nullptr) {
        return cards;
    }
    for (BoardCardItem *card : m_cards) {
        const QRectF rect(card->scenePos(), card->boundingRect().size());
        if (boardCenterInFrame(rect, frame->frame().rect)) {
            cards.append(card);
        }
    }
    return cards;
}

void BoardScene::onFrameMoved(const QString &frameId, const QPointF &pos)
{
    if (m_applyDepth > 0) {
        return; // 补丁应用里的 setPos 不是用户拖区域
    }
    if (frameId != m_draggingFrameId) {
        return;
    }
    const QPointF delta = pos - m_frameDragLastPos;
    m_frameDragLastPos = pos;
    if (!delta.isNull()) {
        QStringList ids;
        ids.reserve(m_frameDragCards.size());
        for (BoardCardItem *card : m_frameDragCards) {
            ids.append(card->id());
        }
        // 整批移动：压住每张卡各自的 moved，落定后只刷新一次邻域、只发一条批量信号。
        moveCardsBy(ids, delta);
        if (ids.isEmpty()) {
            // 空区域没有卡可刷新，但区域自己移动仍可能改变“里面有没有卡”的提示。
            refreshFrameHints();
        }
    }
    emit frameMoved(frameId, pos);
}

} // namespace jiwei
