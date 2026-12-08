#include "windows/BoardView.h"

#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMimeData>
#include <QPainter>
#include <QResizeEvent>
#include <QSet>
#include <QStyle>
#include <QStyleOptionGraphicsItem>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

#include <QCoreApplication>

#include "theme/Theme.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardFrameItem.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardScene.h"
#include "windows/BoardSource.h"

namespace jiwei
{

namespace
{
constexpr int kPanSnapshotMargin = 160;
/// 拖动中的快照按半分辨率抓：抓图成本约 1/4，松手立刻用完整画质重画。
constexpr qreal kPanSnapshotScale = 0.5;
/// 连线批量绘制在 0.35 附近加 0.02 滞回：进出各差 0.01，避免触控板来回
/// 缩放时给上千条线反复 setFlag。进入 < 0.34，退出 >= 0.36。
constexpr qreal kLinksBatchEnterZoom = 0.34;
constexpr qreal kLinksBatchLeaveZoom = 0.36;
}

BoardView::BoardView(QGraphicsScene *scene, QWidget *parent)
    : QGraphicsView(scene, parent)
{
    setFrameShape(QFrame::NoFrame);
    setDragMode(QGraphicsView::NoDrag);
    setTransformationAnchor(QGraphicsView::NoAnchor);
    setResizeAnchor(QGraphicsView::NoAnchor);
    setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
    setOptimizationFlag(QGraphicsView::DontSavePainterState);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing
                   | QPainter::SmoothPixmapTransform);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAcceptDrops(true);
    // 拖动合并（ADR-0108）：鼠标一帧可以来很多个事件，重绘只按一帧一次付。
    m_panTimer = new QTimer(this);
    m_panTimer->setSingleShot(true);
    // 8ms = 半帧：拖动时比 16ms 多一倍的更新机会，又不像 0ms 那样变成“每个事件一帧”。
    // 16/8/4/0 的对照见 ADR-0108 的探针数。
    m_panTimer->setInterval(8);
    connect(m_panTimer, &QTimer::timeout, this, [this]() { applyPendingPan(); });
    // 滚轮没有“松开”这一下：停手 160ms 后收尾，恢复完整画质并重新排空闲快照。
    m_wheelEndTimer = new QTimer(this);
    m_wheelEndTimer->setSingleShot(true);
    m_wheelEndTimer->setInterval(160);
    connect(m_wheelEndTimer, &QTimer::timeout, this, [this]() { endWheelPan(); });

    // 空闲时预生成整场景快照：用户真正按下拖动时不再付抓图。
    m_idleSnapshotTimer = new QTimer(this);
    m_idleSnapshotTimer->setSingleShot(true);
    m_idleSnapshotTimer->setInterval(80);
    connect(m_idleSnapshotTimer, &QTimer::timeout, this, [this]() { buildIdlePanSnapshot(); });
    if (QGraphicsView::scene() != nullptr) {
        connect(QGraphicsView::scene(), &QGraphicsScene::changed, this,
                [this](const QList<QRectF> &) {
                    if (!m_panning) {
                        scheduleIdlePanSnapshot();
                    }
                });
    }
    // 手势期间不预生成整场景快照（ADR-0117）：拖卡/拖区域/改大小/编辑时场景每一下都在变，
    // 80ms 空闲表会在手还没松时插进来把整张板重画一遍（25% 下约 10ms），表现为周期性顿一下。
    if (auto *boardScene = qobject_cast<BoardScene *>(QGraphicsView::scene())) {
        connect(boardScene, &BoardScene::cardMoveStarted, this, [this](const QString &id) {
            startGesture();
            scheduleDragSnapshot(DragSnapshotKind::CardDrag, id);
        });
        connect(boardScene, &BoardScene::cardResizeStarted, this, [this](const QString &id) {
            startGesture();
            scheduleDragSnapshot(DragSnapshotKind::CardResize, id);
        });
        connect(boardScene, &BoardScene::frameMoveStarted, this, [this](const QString &id) {
            startGesture();
            scheduleDragSnapshot(DragSnapshotKind::FrameDrag, id);
        });
        connect(boardScene, &BoardScene::frameResizeStarted, this, [this](const QString &id) {
            startGesture();
            scheduleDragSnapshot(DragSnapshotKind::FrameResize, id);
        });
        connect(boardScene, &BoardScene::cardEditStarted, this,
                [this](const QString &) { startGesture(); });
        // 拖连线弯折也是手势：不然每个弯折步都会被 80ms 空闲表当成“内容变了”，
        // 在 25% 下插一次整场景 render。
        connect(boardScene, &BoardScene::linkShapeEditStarted, this,
                [this](const QString &) { startGesture(); });
        connect(boardScene, &BoardScene::linkShapeEditFinished, this,
                [this](const QString &, const QPointF &) { endGesture(); });
        connect(boardScene, &BoardScene::gestureFinished, this, [this]() { endGesture(); });
        connect(boardScene, &BoardScene::cardEditFinished, this,
                [this](const QString &) { endGesture(); });
        // 内容 bbox 一变就重设可平移范围：载入、结构补丁、一次拖动落定都走这里。
        connect(boardScene, &BoardScene::contentBoundsChanged, this,
                [this](bool replace) {
                    if (replace) {
                        // 整板替换（打开 / 换模板 / 换数据目录）：快照里的 item 已经
                        // 不是场景里的那一批了，继续搬它只会画到已释放的对象上。
                        endDragSnapshot();
                    }
                    updatePannableSceneRect(replace);
                });
        // 补丁一落场景就作废快照：撤销/重做可能在按住拖动时删掉活 item。
        // 快照里的 QPointer 只兜底，真正的边界是这一条（见 `m_dragLive` 的注释）。
        connect(boardScene, &BoardScene::documentApplied, this,
                [this](const BoardDocumentPatch &) { endDragSnapshot(); });
    }
    // 场景可能在视图创建前就装好了内容；先按当前视口补一次。
    updatePannableSceneRect();

    // 换主题：底纹、点阵、卡片与连线都换了颜色，**缓存的整场景/平移快照**也必须作废，
    // 否则下一次拖动背景还在搬旧主题那张图（用户看到“背板颜色还是原来的，操作几下才变”）。
    Theme::onThemeChanged(this, [this]() {
        invalidateIdlePanSnapshot();
        if (m_wheelPanning) {
            // 滚轮会话没有松手信号：直接收尾，下一拍按新主题重新抓。
            endWheelPan();
        } else {
            m_panSnapshot = QPixmap();
            m_panSnapshotWholeScene = false;
            m_panSnapshotOffset = QPointF();
            m_panSceneRect = QRectF();
            // 鼠标拖动中换主题：下一次移动按新主题重抓，而不是继续搬旧图。
            if (m_panning) {
                m_panSnapshotStarted = false;
            }
        }
        viewport()->update();
        scheduleIdlePanSnapshot();
    });
}

void BoardView::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData() != nullptr && event->mimeData()->hasFormat(boardSourceMimeType())) {
        event->acceptProposedAction();
        return;
    }
    QGraphicsView::dragEnterEvent(event);
}

void BoardView::dragMoveEvent(QDragMoveEvent *event)
{
    if (event->mimeData() != nullptr && event->mimeData()->hasFormat(boardSourceMimeType())) {
        event->acceptProposedAction();
        return;
    }
    QGraphicsView::dragMoveEvent(event);
}

void BoardView::dropEvent(QDropEvent *event)
{
    if (event->mimeData() != nullptr && event->mimeData()->hasFormat(boardSourceMimeType())) {
        const QByteArray data = event->mimeData()->data(boardSourceMimeType());
        emit sourceDropped(data, mapToScene(event->position().toPoint()));
        event->acceptProposedAction();
        return;
    }
    QGraphicsView::dropEvent(event);
}

void BoardView::resizeEvent(QResizeEvent *event)
{
    // 视口变了，整场景快照在视口里的落点也变了：本轮手势回到常规绘制。
    if (m_wheelPanning) {
        endWheelPan();
    }
    endDragSnapshot();
    QGraphicsView::resizeEvent(event);
    // 半个视口按新尺寸换算；sceneRect 跟着变，内容四角仍能拖到中间。
    updatePannableSceneRect();
    // 视口尺寸变了：整场景快照的像素尺寸也变了，旧图不能再用。
    invalidateIdlePanSnapshot();
    scheduleIdlePanSnapshot();
    emit viewportChanged();
}

void BoardView::drawBackground(QPainter *painter, const QRectF &rect)
{
    painter->save();
    painter->fillRect(rect, Theme::color(ThemeColor::Background));
    if (!m_gridVisible) {
        // 探针 A/B：关掉点阵只留底色。量过：点阵约 0.7ms，剩下的是视口合成（ADR-0116）。
        painter->restore();
        return;
    }
    QColor grid = Theme::color(ThemeColor::BorderColor);
    grid.setAlpha(165);
    const qreal step = transform().m11() < 0.5 ? 48.0 : 24.0;
    const qreal left = std::floor(rect.left() / step) * step;
    const qreal top = std::floor(rect.top() / step) * step;
    QVector<QPointF> points;
    points.reserve(int((rect.width() / step + 1) * (rect.height() / step + 1)));
    for (qreal y = top; y <= rect.bottom(); y += step) {
        for (qreal x = left; x <= rect.right(); x += step) {
            points.append(QPointF(x, y));
        }
    }
    painter->setPen(QPen(grid, 1.2));
    painter->drawPoints(points.constData(), points.size());
    painter->restore();
}

void BoardView::paintEvent(QPaintEvent *event)
{
    ++m_paintEvents;
    QElapsedTimer paintTimer;
    paintTimer.start();
    // 状态检查，不是排帧：`setLinksBatched` 只在跨阈值时更新覆盖层，已批量时是纯比较。
    // 真正的触发点在 `zoomAt` / `fitToContent` / `resetZoom`；这里兜住探针与
    // 其它直接改 transform 的路径（架构审查 08）。
    updateLinkBatching();
    if ((m_panning || m_wheelPanning) && !m_panSnapshot.isNull()) {
        ++m_panSnapshotPaints;
        QPainter painter(viewport());
        painter.fillRect(event->rect(), Theme::color(ThemeColor::Background));
        if (m_panSnapshotWholeScene) {
            // 整块场景的低缩放快照：平移只改它在视口里的落点，永不重抓。
            drawSnapshotCropped(&painter, m_panSnapshot, mapFromScene(m_panSceneRect).boundingRect());
        } else {
            const QSizeF snapshotSize(viewport()->width() + 2.0 * kPanSnapshotMargin,
                                      viewport()->height() + 2.0 * kPanSnapshotMargin);
            drawSnapshotCropped(&painter, m_panSnapshot,
                                QRectF(QPointF(qRound(m_panSnapshotOffset.x()) - kPanSnapshotMargin,
                                               qRound(m_panSnapshotOffset.y()) - kPanSnapshotMargin),
                                       snapshotSize));
        }
        m_lastPaintMicros = paintTimer.nsecsElapsed() / 1000;
        m_paintMicrosTotal += m_lastPaintMicros;
        m_maxPaintMicros = qMax(m_maxPaintMicros, m_lastPaintMicros);
        return;
    }
    // 拖卡 / 拖区域 / 改大小（ADR-0118）：快照里没有在动的 item，拖动帧只搬快照，
    // 再把活的卡/线/区域按当前几何画上去。
    if (m_dragSnapshotActive && !m_dragSnapshot.isNull()) {
        ++m_dragSnapshotPaints;
        QPainter painter(viewport());
        painter.fillRect(event->rect(), Theme::color(ThemeColor::Background));
        drawSnapshotCropped(&painter, m_dragSnapshot,
                            mapFromScene(m_dragSceneRect).boundingRect());
        paintDragLive(&painter);
        m_lastPaintMicros = paintTimer.nsecsElapsed() / 1000;
        m_paintMicrosTotal += m_lastPaintMicros;
        m_maxPaintMicros = qMax(m_maxPaintMicros, m_lastPaintMicros);
        return;
    }
    QGraphicsView::paintEvent(event);
    m_lastPaintMicros = paintTimer.nsecsElapsed() / 1000;
    m_paintMicrosTotal += m_lastPaintMicros;
    m_maxPaintMicros = qMax(m_maxPaintMicros, m_lastPaintMicros);
}

void BoardView::drawSnapshotCropped(QPainter *painter, const QPixmap &snapshot, const QRectF &target)
{
    const QRect visible = target.intersected(QRectF(viewport()->rect())).toAlignedRect();
    if (visible.isEmpty() || target.width() <= 0.0 || target.height() <= 0.0) {
        return;
    }
    const qreal sx = snapshot.width() / target.width();
    const qreal sy = snapshot.height() / target.height();
    const QRectF source((visible.left() - target.left()) * sx, (visible.top() - target.top()) * sy,
                        visible.width() * sx, visible.height() * sy);
    painter->drawPixmap(visible, snapshot, source);
}

void BoardView::beginPanSnapshot()
{
    if (scene() == nullptr || viewport()->size().isEmpty()) {
        m_panSnapshot = QPixmap();
        return;
    }
    m_panSnapshotWholeScene = false;
    const qreal scale = transform().m11();
    const auto *boardScene = qobject_cast<BoardScene *>(scene());
    const quint64 contentRevision = boardScene != nullptr ? boardScene->contentRevision() : 0;

    // 空闲时已经按同一缩放抓过整场景、且内容没变：直接复用，拖动开始不再抓图。
    // 内容 revision 变了而 80ms 空闲表还没补上时不能复用，否则拖动第一帧是旧板。
    if (scale > 0.0 && scale <= 0.35 && !m_idlePanSnapshot.isNull()
        && m_idleSnapshotRevision == contentRevision
        && qAbs(m_idleSnapshotScale - scale) < 1e-9
        && m_idleSceneRect == scene()->sceneRect()) {
        m_panSnapshot = m_idlePanSnapshot;
        m_panSceneRect = m_idleSceneRect;
        m_panSnapshotOffset = QPointF();
        m_panSnapshotWholeScene = true;
        return;
    }

    if (scale > 0.0 && scale <= 0.35) {
        const QRectF sceneRect = scene()->sceneRect();
        const QRectF source = mapFromScene(sceneRect).boundingRect();
        const QSize imageSize = source.size().toSize();
        // 整块场景在低缩放下也就 1–2 百万像素；一次抓完，长距离拖不再重抓。
        if (!imageSize.isEmpty() && imageSize.width() <= 3000 && imageSize.height() <= 3000) {
            const qreal dpr = devicePixelRatioF() * kPanSnapshotScale;
            QPixmap snapshot(
                QSize(qCeil(imageSize.width() * dpr), qCeil(imageSize.height() * dpr)));
            snapshot.setDevicePixelRatio(dpr);
            snapshot.fill(Theme::color(ThemeColor::Background));
            QPainter painter(&snapshot);
            painter.setRenderHints(renderHints());
            QElapsedTimer buildTimer;
            buildTimer.start();
            render(&painter, QRectF(0, 0, imageSize.width(), imageSize.height()),
                   source.toRect(), Qt::IgnoreAspectRatio);
            const qint64 buildMicros = buildTimer.nsecsElapsed() / 1000;
            m_snapshotBuildMicrosTotal += buildMicros;
            m_maxSnapshotBuildMicros = qMax(m_maxSnapshotBuildMicros, buildMicros);
            painter.end();
            m_panSnapshot = snapshot;
            m_panSceneRect = sceneRect;
            m_panSnapshotOffset = QPointF();
            m_panSnapshotWholeScene = true;
            ++m_panSnapshotBuilds;
            return;
        }
    }

    const QSize viewportSize = viewport()->size();
    const QSize imageSize(viewportSize.width() + 2 * kPanSnapshotMargin,
                          viewportSize.height() + 2 * kPanSnapshotMargin);
    const qreal dpr = devicePixelRatioF() * kPanSnapshotScale;
    QPixmap snapshot(QSize(qCeil(imageSize.width() * dpr), qCeil(imageSize.height() * dpr)));
    snapshot.setDevicePixelRatio(dpr);
    snapshot.fill(Theme::color(ThemeColor::Background));

    QPainter painter(&snapshot);
    painter.setRenderHints(renderHints());
    // source 比视口四周各多一圈：render 会把视口外的场景内容也画进快照。
    const QRect source(-kPanSnapshotMargin, -kPanSnapshotMargin, imageSize.width(),
                       imageSize.height());
    QElapsedTimer buildTimer;
    buildTimer.start();
    render(&painter, QRectF(0, 0, imageSize.width(), imageSize.height()), source,
           Qt::IgnoreAspectRatio);
    const qint64 buildMicros = buildTimer.nsecsElapsed() / 1000;
    m_snapshotBuildMicrosTotal += buildMicros;
    m_maxSnapshotBuildMicros = qMax(m_maxSnapshotBuildMicros, buildMicros);
    painter.end();

    m_panSnapshot = snapshot;
    m_panSnapshotOffset = QPointF();
    ++m_panSnapshotBuilds;
}

void BoardView::refreshPanSnapshot()
{
    beginPanSnapshot();
}

void BoardView::invalidateIdlePanSnapshot()
{
    m_idlePanSnapshot = QPixmap();
    m_idleSceneRect = QRectF();
    m_idleSnapshotScale = -1.0;
    m_idleSnapshotRevision = 0;
    if (m_idleSnapshotTimer != nullptr) {
        m_idleSnapshotTimer->stop();
    }
}

void BoardView::scheduleIdlePanSnapshot()
{
    if (m_panning || (m_gestureGuard && m_gestureActive) || m_idleSnapshotTimer == nullptr) {
        return;
    }
    // 只有低缩放这一档用整场景快照；高缩放没有要预生成的东西，别让 80ms 表空转。
    const qreal scale = transform().m11();
    if (scale <= 0.0 || scale > 0.35) {
        return;
    }
    // 判据是**内容 revision**，不是“场景发过 changed”：视频位置 tick、呼吸点、
    // 悬停高亮都只改像素，不会推 revision，因此不会把整场景重新 render 一遍。
    if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
        if (!m_idlePanSnapshot.isNull()
            && m_idleSnapshotRevision == boardScene->contentRevision()
            && qAbs(m_idleSnapshotScale - scale) < 1e-9
            && m_idleSceneRect == scene()->sceneRect()) {
            return;
        }
    }
    // 不因为悬停/光标这类连续重绘把预生成一直往后推：已经排上就让它到点跑。
    if (!m_idleSnapshotTimer->isActive()) {
        m_idleSnapshotTimer->start();
    }
}

void BoardView::startGesture()
{
    // 上一手势若没有正常收尾（松手落在窗口外/面板上），旧快照还挂着；新手势必须
    // 从新的几何重抓，否则拖动的卡只会在旧图上“原地不动”。
    if (m_dragSnapshotActive) {
        endDragSnapshot();
    }
    m_gestureActive = true;
    m_pendingSnapshotKind = DragSnapshotKind::None;
    m_pendingSnapshotId.clear();
    // 手势一开始，手里那张整场景图就代表“手势前”的板；别在松手后拿它去搬。
    invalidateIdlePanSnapshot();
}

void BoardView::endGesture()
{
    if (!m_gestureActive) {
        return;
    }
    m_gestureActive = false;
    m_pendingSnapshotKind = DragSnapshotKind::None;
    m_pendingSnapshotId.clear();
    endDragSnapshot();
    // 手势改过内容：旧快照不能再拿来搬（否则松手后接着拖会看到拖动前的板）。
    invalidateIdlePanSnapshot();
    scheduleIdlePanSnapshot();
}

void BoardView::scheduleDragSnapshot(DragSnapshotKind kind, const QString &id)
{
    m_pendingSnapshotKind = kind;
    m_pendingSnapshotId = id;
    // 拖起的那一下还在 item 的位置变更回调里：不在回调中间 render() 整场景，
    // 等事件处理完再抓（首帧仍走常规绘制，下一帧起搬快照）。
    QTimer::singleShot(0, this, [this]() { buildPendingDragSnapshot(); });
}

void BoardView::buildPendingDragSnapshot()
{
    const DragSnapshotKind kind = m_pendingSnapshotKind;
    const QString id = m_pendingSnapshotId;
    m_pendingSnapshotKind = DragSnapshotKind::None;
    m_pendingSnapshotId.clear();
    if (!m_gestureActive || id.isEmpty()) {
        return;
    }
    switch (kind) {
    case DragSnapshotKind::CardDrag:
    case DragSnapshotKind::CardResize:
        beginCardDragSnapshot(id);
        break;
    case DragSnapshotKind::FrameDrag:
        beginFrameDragSnapshot(id);
        break;
    case DragSnapshotKind::FrameResize:
        beginFrameResizeSnapshot(id);
        break;
    case DragSnapshotKind::None:
        break;
    }
}

bool BoardView::beginCardDragSnapshot(const QString &cardId)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    BoardCardItem *card = boardScene != nullptr ? boardScene->cardItem(cardId) : nullptr;
    if (card == nullptr || boardScene == nullptr) {
        return false;
    }
    // 多选拖动：整组选中卡都要从快照里拿掉、每帧按当前几何重画；只把按下的
    // 那张当活 item 会让其余卡留在旧图里，松开才跳过去。
    QVector<BoardCardItem *> movingCards = boardScene->selectedCardItems();
    if (movingCards.isEmpty()) {
        movingCards.append(card);
    }
    QSet<QString> moving;
    QVector<QGraphicsItem *> live;
    live.reserve(movingCards.size());
    for (BoardCardItem *movingCard : movingCards) {
        if (movingCard == nullptr) {
            continue;
        }
        moving.insert(movingCard->id());
        live.append(movingCard);
    }
    // 低缩放时线由覆盖层画：它不在快照里更新，必须每帧跟着重画。
    // 批量模式下**不要**再把连线 item 塞进活 item：`ItemHasNoContents` 只挡场景绘制，
    // `paintDragLive()` 直接调 `paint()` 会再画一条曲线，叠在覆盖层的线上就是“两条线”。
    if (boardScene->linksBatched()) {
        if (QGraphicsItem *overlay = boardScene->linkOverlayItem()) {
            live.append(overlay);
        }
    } else {
        for (QGraphicsItem *item : scene()->items()) {
            auto *link = qgraphicsitem_cast<BoardLinkItem *>(item);
            if (link == nullptr) {
                continue;
            }
            const BoardLink &value = link->link();
            if (moving.contains(value.from) || moving.contains(value.to)) {
                live.append(link);
            }
        }
    }
    return beginDragSnapshot(live);
}

bool BoardView::beginFrameDragSnapshot(const QString &frameId)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    if (boardScene == nullptr) {
        return false;
    }
    return beginFrameDragSnapshotFor(frameId, boardScene->frameDragCards());
}

bool BoardView::beginFrameDragSnapshotFor(const QString &frameId,
                                         const QVector<BoardCardItem *> &cards)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    BoardFrameItem *frame = boardScene != nullptr ? boardScene->frameItem(frameId) : nullptr;
    if (frame == nullptr) {
        return false;
    }
    // 区域与它里面那些卡一起动：都从快照里拿掉，每帧按当前几何重画。
    // 卡名单用场景在拖起时算好的那一份（不是这时再按中心算一遍）：手势中边界卡换了归属
    // 会让快照少一张或多一张，表现是拖动时某张卡忽然消失/重影。
    QVector<QGraphicsItem *> live;
    live.append(frame);
    QSet<QString> moving;
    for (BoardCardItem *card : cards) {
        if (card == nullptr) {
            continue;
        }
        moving.insert(card->id());
        live.append(card);
    }
    // 低缩放批量连线层：拖区域时它也要每帧重画（区域里所有卡的线）。
    // 与拖卡同一条口径：批量时只留覆盖层，避免 `paintDragLive` 再画一遍曲线。
    if (boardScene->linksBatched()) {
        if (QGraphicsItem *overlay = boardScene->linkOverlayItem()) {
            live.append(overlay);
        }
    } else {
        for (QGraphicsItem *item : scene()->items()) {
            auto *link = qgraphicsitem_cast<BoardLinkItem *>(item);
            if (link == nullptr) {
                continue;
            }
            const BoardLink &value = link->link();
            if (moving.contains(value.from) || moving.contains(value.to)) {
                live.append(link);
            }
        }
    }
    return beginDragSnapshot(live);
}

bool BoardView::beginFrameResizeSnapshot(const QString &frameId)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    BoardFrameItem *frame = boardScene != nullptr ? boardScene->frameItem(frameId) : nullptr;
    if (frame == nullptr) {
        return false;
    }
    return beginDragSnapshot(QVector<QGraphicsItem *>{frame});
}

bool BoardView::beginDragSnapshot(const QVector<QGraphicsItem *> &liveItems)
{
    if (!m_dragSnapshotEnabled || m_dragSnapshotActive || scene() == nullptr
        || liveItems.isEmpty()) {
        return false;
    }
    // 只有“整场景快照”这一档：更低缩放时板才真的是一整屏，搬它才有赚。
    const qreal scale = transform().m11();
    if (!(scale > 0.0) || scale > 0.35) {
        return false;
    }
    QVector<DragLiveItem> live;
    live.reserve(liveItems.size());
    for (QGraphicsItem *item : liveItems) {
        if (item == nullptr) {
            continue;
        }
        DragLiveItem entry;
        entry.item = item;
        // 卡 / 区域 / 连线都是 QGraphicsObject：用 QPointer 盯住它被撤销/删除时
        // 的析构；覆盖层不是 QObject，objectBacked 保持 false，由补丁/整板替换
        // 作废快照来兜底（见 BoardView.h 的 DragLiveItem 注释）。
        if (auto *object = dynamic_cast<QObject *>(item)) {
            entry.guard = object;
            entry.objectBacked = true;
        }
        live.append(entry);
    }
    // 活 item 自己也要按 z 排：区域(-10) → 连线(-5) → 卡片(1+)。
    std::stable_sort(live.begin(), live.end(), [](const DragLiveItem &a, const DragLiveItem &b) {
        return a.item->zValue() < b.item->zValue();
    });

    // 渲染快照时把活 item 临时“画成透明”，**不能 setVisible(false)**：
    // 正在拖的卡就是场景的 mouse grabber；隐藏它会立刻释放鼠标抓取（选中也会丢），
    // 表现就是低缩放下拖一点点后自动停住。opacity 不改可见性/命中/抓取，子项
    // （比如编辑器的代理控件）也会一起变透明。
    QVector<QPair<QGraphicsItem *, qreal>> wasOpacity;
    wasOpacity.reserve(live.size());
    for (const DragLiveItem &entry : live) {
        wasOpacity.append({entry.item, entry.item->opacity()});
        entry.item->setOpacity(0.0);
    }

    const QRectF sceneRect = scene()->sceneRect();
    const QRectF source = mapFromScene(sceneRect).boundingRect();
    const QSize imageSize = source.size().toSize();
    bool ok = !imageSize.isEmpty() && imageSize.width() <= 3000 && imageSize.height() <= 3000;
    QPixmap snapshot;
    if (ok) {
        const qreal dpr = devicePixelRatioF() * kPanSnapshotScale;
        snapshot = QPixmap(QSize(qCeil(imageSize.width() * dpr), qCeil(imageSize.height() * dpr)));
        snapshot.setDevicePixelRatio(dpr);
        snapshot.fill(Theme::color(ThemeColor::Background));
        QPainter painter(&snapshot);
        painter.setRenderHints(renderHints());
        render(&painter, QRectF(0, 0, imageSize.width(), imageSize.height()), source.toRect(),
               Qt::IgnoreAspectRatio);
    }

    for (int i = live.size() - 1; i >= 0; --i) {
        live.at(i).item->setOpacity(wasOpacity.at(i).second);
    }
    if (!ok) {
        return false;
    }
    m_dragSnapshot = snapshot;
    m_dragSceneRect = sceneRect;
    m_dragLive = live;
    m_dragSnapshotActive = true;
    ++m_dragSnapshotBuilds;
    viewport()->update();
    return true;
}

void BoardView::endDragSnapshot()
{
    if (!m_dragSnapshotActive) {
        return;
    }
    m_dragSnapshotActive = false;
    m_dragSnapshot = QPixmap();
    m_dragLive.clear();
    viewport()->update();
}

void BoardView::paintDragLive(QPainter *painter)
{
    painter->save();
    painter->setWorldTransform(viewportTransform());
    for (const DragLiveItem &entry : m_dragLive) {
        // 撤销/重做在按住拖动时删掉一张卡：QPointer 已经空了，这一帧跳过它，
        // 不再对已释放的 item 调 isVisible()/paint()。
        if (!entry.alive() || !entry.item->isVisible()) {
            continue;
        }
        QGraphicsItem *item = entry.item;
        // 场景里的“无内容”标记同样适用于这里：批量连线由覆盖层画，
        // 这里再调一次 paint() 就是把曲线叠在覆盖层的线上。
        if (item->flags() & QGraphicsItem::ItemHasNoContents) {
            continue;
        }
        painter->save();
        painter->setWorldTransform(item->sceneTransform(), true);
        QStyleOptionGraphicsItem option;
        option.state = QStyle::State_Enabled;
        if (item->isSelected()) {
            option.state |= QStyle::State_Selected;
        }
        option.exposedRect = item->boundingRect();
        item->paint(painter, &option, viewport());
        painter->restore();
    }
    painter->restore();
}

void BoardView::buildIdlePanSnapshot()
{
    if (m_panning || (m_gestureGuard && m_gestureActive) || scene() == nullptr
        || viewport()->size().isEmpty()) {
        return;
    }
    const qreal scale = transform().m11();
    if (scale <= 0.0 || scale > 0.35) {
        invalidateIdlePanSnapshot();
        return;
    }
    const QRectF sceneRect = scene()->sceneRect();
    const QRectF source = mapFromScene(sceneRect).boundingRect();
    const QSize imageSize = source.size().toSize();
    if (imageSize.isEmpty() || imageSize.width() > 3000 || imageSize.height() > 3000) {
        invalidateIdlePanSnapshot();
        return;
    }
    const auto *boardScene = qobject_cast<BoardScene *>(scene());
    const quint64 contentRevision = boardScene != nullptr ? boardScene->contentRevision() : 0;
    const qreal dpr = devicePixelRatioF() * kPanSnapshotScale;
    QPixmap snapshot(QSize(qCeil(imageSize.width() * dpr), qCeil(imageSize.height() * dpr)));
    snapshot.setDevicePixelRatio(dpr);
    snapshot.fill(Theme::color(ThemeColor::Background));
    QPainter painter(&snapshot);
    painter.setRenderHints(renderHints());
    QElapsedTimer buildTimer;
    buildTimer.start();
    render(&painter, QRectF(0, 0, imageSize.width(), imageSize.height()), source.toRect(),
           Qt::IgnoreAspectRatio);
    painter.end();
    m_idleSnapshotBuildMicros += buildTimer.nsecsElapsed() / 1000;
    m_idlePanSnapshot = snapshot;
    m_idleSceneRect = sceneRect;
    m_idleSnapshotScale = scale;
    m_idleSnapshotRevision = contentRevision;
    ++m_idleSnapshotBuilds;
}

void BoardView::debugPreparePanSnapshot()
{
    buildIdlePanSnapshot();
}

BoardView::CardDragBurstStats BoardView::debugCardDragBurst(int steps, int intervalMs,
                                                             const QString &cardId)
{
    CardDragBurstStats stats;
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    if (boardScene == nullptr || steps <= 0) {
        return stats;
    }
    BoardCardItem *card =
        cardId.isEmpty() ? nullptr : boardScene->cardItem(cardId);
    if (card == nullptr) {
        for (QGraphicsItem *item : items(viewport()->rect())) {
            if (auto *candidate = qgraphicsitem_cast<BoardCardItem *>(item)) {
                card = candidate;
                break;
            }
        }
    }
    if (card == nullptr) {
        return stats;
    }
    stats.steps = steps;
    const QPointF startPos = card->pos();
    const int idleBefore = m_idleSnapshotBuilds;
    const qint64 idleMicrosBefore = m_idleSnapshotBuildMicros;
    const int gestureBuildsBefore = m_dragSnapshotBuilds;
    const int gesturePaintsBefore = m_dragSnapshotPaints;
    const qint64 paintBefore = m_paintMicrosTotal;
    // 与真手势同一组状态（生产由场景的 cardMoveStarted / gestureFinished 打过来）。
    startGesture();
    if (m_dragSnapshotEnabled) {
        beginCardDragSnapshot(card->id());
    }
    QElapsedTimer total;
    total.start();
    for (int i = 0; i < steps; ++i) {
        // 来回走 8 个场景单位（网格步长）：净位移 0，夹具留在原处；走的是鼠标拖卡同一条
        // cardsMoved 路径。叠上 itemChange 的吸附也不会漂。
        const qreal dx = (i % 2 == 0) ? 8.0 : -8.0;
        boardScene->moveCardsBy(QStringList{card->id()}, QPointF(dx, 0.0));
        // 真手势里事件与帧是交替来的：这里也给事件循环与 80ms 空闲表留出时间。
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        if (intervalMs > 0) {
            QThread::msleep(intervalMs);
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        stats.maxPaintMicros = qMax(stats.maxPaintMicros, m_lastPaintMicros);
    }
    endGesture();
    if (card->pos() != startPos) {
        boardScene->moveCardsBy(QStringList{card->id()}, startPos - card->pos());
    }
    stats.idleSnapshotBuilds = m_idleSnapshotBuilds - idleBefore;
    stats.idleSnapshotBuildMicros = m_idleSnapshotBuildMicros - idleMicrosBefore;
    stats.gestureSnapshotBuilds = m_dragSnapshotBuilds - gestureBuildsBefore;
    stats.gestureSnapshotPaints = m_dragSnapshotPaints - gesturePaintsBefore;
    stats.paintMicros = m_paintMicrosTotal - paintBefore;
    stats.totalMicros = total.nsecsElapsed() / 1000;
    viewport()->update();
    return stats;
}

BoardView::CardDragBurstStats BoardView::debugFrameDragBurst(int steps, int intervalMs)
{
    CardDragBurstStats stats;
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    if (boardScene == nullptr || steps <= 0) {
        return stats;
    }
    BoardFrameItem *frame = nullptr;
    QVector<BoardCardItem *> cards;
    for (BoardFrameItem *candidate : boardScene->frameItems()) {
        cards = boardScene->cardsInsideFrame(candidate->frame().id);
        if (!cards.isEmpty()) {
            frame = candidate;
            break;
        }
    }
    if (frame == nullptr || cards.isEmpty()) {
        return stats;
    }
    QStringList ids;
    ids.reserve(cards.size());
    for (BoardCardItem *card : cards) {
        ids.append(card->id());
    }
    const QPointF startPos = cards.constFirst()->pos();
    stats.steps = steps;
    const int idleBefore = m_idleSnapshotBuilds;
    const qint64 idleMicrosBefore = m_idleSnapshotBuildMicros;
    const int gestureBuildsBefore = m_dragSnapshotBuilds;
    const int gesturePaintsBefore = m_dragSnapshotPaints;
    const qint64 paintBefore = m_paintMicrosTotal;
    startGesture();
    if (m_dragSnapshotEnabled) {
        beginFrameDragSnapshotFor(frame->frame().id, cards);
    }
    QElapsedTimer total;
    total.start();
    for (int i = 0; i < steps; ++i) {
        const qreal dx = (i % 2 == 0) ? 8.0 : -8.0;
        boardScene->moveCardsBy(ids, QPointF(dx, 0.0));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        if (intervalMs > 0) {
            QThread::msleep(intervalMs);
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
        stats.maxPaintMicros = qMax(stats.maxPaintMicros, m_lastPaintMicros);
    }
    endGesture();
    const QPointF drift = cards.constFirst()->pos() - startPos;
    if (!drift.isNull()) {
        boardScene->moveCardsBy(ids, -drift);
    }
    stats.idleSnapshotBuilds = m_idleSnapshotBuilds - idleBefore;
    stats.idleSnapshotBuildMicros = m_idleSnapshotBuildMicros - idleMicrosBefore;
    stats.gestureSnapshotBuilds = m_dragSnapshotBuilds - gestureBuildsBefore;
    stats.gestureSnapshotPaints = m_dragSnapshotPaints - gesturePaintsBefore;
    stats.paintMicros = m_paintMicrosTotal - paintBefore;
    stats.totalMicros = total.nsecsElapsed() / 1000;
    viewport()->update();
    return stats;
}

void BoardView::debugCardDragFrame(const QString &snapshotPath, const QString &fullPath)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    if (boardScene == nullptr) {
        return;
    }
    BoardCardItem *card = nullptr;
    // 优先挑选中的那张（探针在开板时选了一张结论卡）：它有连线，能看出“活线跟着卡走”。
    for (QGraphicsItem *item : scene()->selectedItems()) {
        if (auto *candidate = qgraphicsitem_cast<BoardCardItem *>(item)) {
            card = candidate;
            break;
        }
    }
    if (card == nullptr) {
        for (QGraphicsItem *item : items(viewport()->rect())) {
            if (auto *candidate = qgraphicsitem_cast<BoardCardItem *>(item)) {
                card = candidate;
                break;
            }
        }
    }
    if (card == nullptr) {
        return;
    }
    const QPointF before = card->pos();
    startGesture();
    if (!beginCardDragSnapshot(card->id())) {
        endGesture();
        return;
    }
    boardScene->moveCardsBy(QStringList{card->id()}, QPointF(80.0, 48.0));
    QCoreApplication::processEvents();
    viewport()->grab().save(snapshotPath);

    endDragSnapshot();
    viewport()->repaint();
    QCoreApplication::processEvents();
    viewport()->grab().save(fullPath);

    boardScene->moveCardsBy(QStringList{card->id()}, before - card->pos());
    endGesture();
    viewport()->update();
}

QString BoardView::cardIdAt(const QPoint &viewportPos) const{
    // `QGraphicsView::items(QPoint)` 收的是视口坐标，正好是这里手上的那一份。
    const QList<QGraphicsItem *> hit = items(viewportPos);
    for (QGraphicsItem *item : hit) {
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
            return card->id();
        }
    }
    return QString();
}

bool BoardView::interactiveAt(const QPoint &viewportPos) const
{
    const QList<QGraphicsItem *> hit = items(viewportPos);
    for (QGraphicsItem *item : hit) {
        if (qgraphicsitem_cast<BoardCardItem *>(item) != nullptr
            || qgraphicsitem_cast<BoardFrameItem *>(item) != nullptr
            || qgraphicsitem_cast<BoardLinkItem *>(item) != nullptr) {
            return true;
        }
    }
    return false;
}

void BoardView::beginLink(const QString &fromId)
{
    m_linkFromId = fromId;
    setCursor(Qt::CrossCursor);
    setFocus(Qt::OtherFocusReason);
    viewport()->update();
}

void BoardView::endLink()
{
    if (m_linkFromId.isEmpty()) {
        return;
    }
    m_linkFromId.clear();
    setCursor(Qt::ArrowCursor);
    viewport()->update();
}

void BoardView::setEditingCardId(const QString &cardId)
{
    m_editingCardId = cardId;
}

void BoardView::wheelEvent(QWheelEvent *event)
{
    // 缩放会改视图变换：先把拖卡/滚轮会话收干净，再按光标缩放。
    endDragSnapshot();
    if ((event->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) != 0) {
        if (m_wheelPanning) {
            endWheelPan();
        }
        const qreal factor = event->angleDelta().y() > 0 ? 1.14 : 1.0 / 1.14;
        zoomAt(event->position().toPoint(), factor);
        event->accept();
        return;
    }
    const qreal scale = transform().m11();
    if (scale <= 0.0) {
        return;
    }
    // 触控板给 pixelDelta，普通滚轮给 angleDelta；两者都是屏幕像素。
    const QPoint pixel = event->pixelDelta();
    const QPoint delta = pixel.isNull() ? event->angleDelta() : pixel;
    if (delta.isNull()) {
        event->accept();
        return;
    }
    // 低缩放：滚轮也走整场景快照（ADR-0109 的同一档）；高缩放只合帧，不建快照。
    if (!m_panning && scale <= 0.35) {
        if (!m_wheelPanning) {
            beginWheelPan();
        }
        if (m_wheelEndTimer != nullptr) {
            m_wheelEndTimer->start();
        }
    } else if (m_wheelPanning) {
        // 鼠标拖动中 / 已放大到快照档之外：结束滚轮会话，退回逐帧常规绘制。
        endWheelPan();
    }
    emit interactionNudged();
    panBy(QPointF(delta.x() / scale, delta.y() / scale));
    event->accept();
}

void BoardView::panBy(const QPointF &delta)
{
    if (delta.isNull()) {
        return;
    }
    m_pendingPan += delta;
    if (!m_panCoalescing) {
        applyPendingPan();
        return;
    }
    // 一帧最多真正 translate 一次：鼠标与滚轮共用这一条。
    if (m_panTimer != nullptr && !m_panTimer->isActive()) {
        m_panTimer->start();
    }
}

void BoardView::beginWheelPan()
{
    if (m_wheelPanning || m_panning || scene() == nullptr) {
        return;
    }
    m_wheelPanning = true;
    m_pendingPan = QPointF();
    if (m_panTimer != nullptr) {
        m_panTimer->stop();
    }
    emit interactionNudged();
    if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
        boardScene->setPanActive(false);
    }
    beginPanSnapshot();
    if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
        boardScene->setPanActive(true);
    }
}

void BoardView::endWheelPan()
{
    if (!m_wheelPanning) {
        return;
    }
    if (m_wheelEndTimer != nullptr) {
        m_wheelEndTimer->stop();
    }
    if (m_panTimer != nullptr) {
        m_panTimer->stop();
    }
    // 把最后一拍补上，再恢复完整画质（滚轮没有 mouseRelease 那一下）。
    applyPendingPan();
    m_wheelPanning = false;
    m_panSnapshot = QPixmap();
    m_panSnapshotOffset = QPointF();
    if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
        boardScene->setPanActive(false);
    }
    viewport()->update();
    scheduleIdlePanSnapshot();
    emit viewportChanged();
}

void BoardView::zoomAt(const QPoint &viewportPos, qreal factor)
{
    const qreal current = transform().m11();
    const qreal next = current * factor;
    if (next < kBoardMinZoom || next > kBoardMaxZoom) {
        return;
    }
    emit interactionNudged();
    const QPointF before = mapToScene(viewportPos);
    scale(factor, factor);
    updateLinkBatching();
    const QPointF after = mapToScene(viewportPos);
    const QPointF delta = after - before;
    translate(delta.x(), delta.y());
    invalidateIdlePanSnapshot();
    scheduleIdlePanSnapshot();
    emit viewportChanged();
}

void BoardView::zoomBy(qreal factor)
{
    zoomAt(viewport()->rect().center(), factor);
}

void BoardView::resetZoom()
{
    resetTransform();
    updateLinkBatching();
}

void BoardView::updateLinkBatching()
{
    if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
        const qreal scale = transform().m11();
        // 已经有状态时用更宽的退出阈值：0.35 附近来回缩放不会来回翻旗。
        const bool batched = boardScene->linksBatched() ? scale < kLinksBatchLeaveZoom
                                                        : scale < kLinksBatchEnterZoom;
        boardScene->setLinksBatched(batched);
    }
}

void BoardView::cancelInteraction()
{
    // 这一层只管“手势的视图状态”，不改场景里任何 item。面板展开/收起与“适应”
    // 都可能发生在一次没收尾的拖动之后；先把快照/平移标清掉，下一张卡从第一帧
    // 就走正常绘制，不会出现“选中了但画面不动”。
    endDragSnapshot();
    m_pendingSnapshotKind = DragSnapshotKind::None;
    m_pendingSnapshotId.clear();
    m_gestureActive = false;
    m_panning = false;
    m_panSnapshotStarted = false;
    m_wheelPanning = false;
    m_pendingPan = QPointF();
    m_panSnapshot = QPixmap();
    m_panSnapshotOffset = QPointF();
    if (m_panTimer != nullptr) {
        m_panTimer->stop();
    }
    if (m_wheelEndTimer != nullptr) {
        m_wheelEndTimer->stop();
    }
    setCursor(m_spaceDown ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void BoardView::restoreView(const QPointF &center, qreal zoom)
{
    cancelInteraction();
    resetTransform();
    const qreal clamped = qBound(kBoardMinZoom, zoom, kBoardMaxZoom);
    scale(clamped, clamped);
    updateLinkBatching();
    centerOn(center);
    invalidateIdlePanSnapshot();
    scheduleIdlePanSnapshot();
    emit viewportChanged();
}

void BoardView::fitToContent(const QRectF &content, qreal minZoom)
{
    cancelInteraction();
    emit interactionNudged();
    resetTransform();
    if (content.isEmpty()) {
        centerOn(0, 0);
        emit viewportChanged();
        return;
    }
    const qreal zoom = boardFitZoom(QSizeF(viewport()->size()), content, 80.0, 1.15, minZoom);
    scale(zoom, zoom);
    updateLinkBatching();
    centerOn(content.center());
    invalidateIdlePanSnapshot();
    scheduleIdlePanSnapshot();
    emit viewportChanged();
}

void BoardView::updatePannableSceneRect(bool replace)
{
    auto *boardScene = qobject_cast<BoardScene *>(scene());
    if (boardScene == nullptr || viewport()->size().isEmpty()) {
        return;
    }
    const QRectF content = boardScene->contentBounds();
    if (content.isEmpty()) {
        return;
    }
    // 用最小缩放算（而不是当前缩放）：一次算够，之后放大只会让余量更宽裕。
    QRectF next = boardPannableBounds(content, QSizeF(viewport()->size()), kBoardMinZoom);
    if (!replace && m_pannableSceneRectApplied) {
        // 结构编辑/拖动只扩不缩：移走或删掉最外圈的卡时，别让滚动范围把视角拉回去。
        next = next.united(boardScene->sceneRect());
    }
    m_pannableSceneRectApplied = true;
    boardScene->setPannableSceneRect(next);
}

void BoardView::mousePressEvent(QMouseEvent *event)
{
    m_editorDismissedOnPress = false;
    if (!m_editingCardId.isEmpty() && event->button() == Qt::LeftButton) {
        const QString cardId = cardIdAt(event->position().toPoint());
        if (cardId != m_editingCardId) {
            // “点别处提交”：先收掉编辑器，再照常选中/平移这一下。
            // 落点是空白时记一笔，挡住紧随其后的双击——否则用户想点空白退出编辑，
            // 两下点击会被当成“双击空白新建便签”，越点越多。
            m_editorDismissedOnPress = cardId.isEmpty();
            emit editingDismissRequested();
        }
    }
    if (linkModeActive()) {
        if (event->button() == Qt::RightButton) {
            emit linkCancelled();
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton) {
            const QString target = cardIdAt(event->position().toPoint());
            if (!target.isEmpty()) {
                emit linkTargetClicked(target);
            } else {
                emit linkCancelled();
            }
            event->accept();
            return;
        }
    }
    const bool pan = event->button() == Qt::MiddleButton
                     || (event->button() == Qt::LeftButton
                         && (m_spaceDown || !interactiveAt(event->position().toPoint())));
    if (pan) {
        // 滚轮会话还没收尾就按下拖动：先把它 flush/收干净，别让两个会话抢同一张快照。
        if (m_wheelPanning) {
            endWheelPan();
        }
        m_panning = true;
        // 先只记下起点：**真正动起来**之后才让视频画面让位并抓拖动快照。
        // 空板上的单纯点一下（按下→松开，位移为 0）不应该把正在播的视频变成
        // 「画面暂停显示…」，也不该为一次点击付整屏快照的成本。
        m_panSnapshotStarted = false;
        m_lastPan = event->position().toPoint();
        m_pendingPan = QPointF();
        if (m_panTimer != nullptr) {
            m_panTimer->stop();
        }
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QGraphicsView::mousePressEvent(event);
}

void BoardView::mouseMoveEvent(QMouseEvent *event)
{
    if (m_panning) {
        const QPoint delta = event->position().toPoint() - m_lastPan;
        m_lastPan = event->position().toPoint();
        if (delta.isNull()) {
            event->accept();
            return;
        }
        // 第一次真的移动：这时才让原生视频子窗让位并抓拖动快照。快照必须在
        // `panBy` 之前抓，否则第一帧已经是移动后的画面。
        if (!m_panSnapshotStarted) {
            m_panSnapshotStarted = true;
            emit interactionNudged();
            if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
                boardScene->setPanActive(false);
            }
            beginPanSnapshot();
            if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
                boardScene->setPanActive(true);
            }
        }
        const qreal scale = transform().m11();
        if (scale > 0.0) {
            emit interactionNudged();
            panBy(QPointF(delta.x() / scale, delta.y() / scale));
        }
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void BoardView::applyPendingPan()
{
    if (m_pendingPan.isNull()) {
        return;
    }
    const QPointF delta = m_pendingPan;
    m_pendingPan = QPointF();
    const qreal scale = transform().m11();
    translate(delta.x(), delta.y());
    ++m_panUpdates;
    emit viewportChanged();
    if (!m_panSnapshot.isNull() && !m_panSnapshotWholeScene) {
        m_panSnapshotOffset += delta * scale;
        const qreal limit = kPanSnapshotMargin - 8.0;
        if (qAbs(m_panSnapshotOffset.x()) > limit || qAbs(m_panSnapshotOffset.y()) > limit) {
            refreshPanSnapshot();
        }
    }
}

void BoardView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_panning) {
        if (m_panTimer != nullptr) {
            m_panTimer->stop();
        }
        // 松手把最后一拍补上：不能留下“手指走了、画面还差几像素”。
        applyPendingPan();
        m_panning = false;
        m_panSnapshotStarted = false;
        m_panSnapshot = QPixmap();
        m_panSnapshotOffset = QPointF();
        if (auto *boardScene = qobject_cast<BoardScene *>(scene())) {
            boardScene->setPanActive(false);
        }
        // 拖动中的线是关抗锯齿画的；松手重画一帧完整画质。
        viewport()->update();
        scheduleIdlePanSnapshot();
        setCursor(m_spaceDown ? Qt::OpenHandCursor : Qt::ArrowCursor);
        emit viewportChanged();
        event->accept();
        return;
    }
    QGraphicsView::mouseReleaseEvent(event);
}

void BoardView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_editorDismissedOnPress) {
        m_editorDismissedOnPress = false;
        event->accept();
        return;
    }
    if (linkModeActive()) {
        emit linkCancelled();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton
        && !interactiveAt(event->position().toPoint())) {
        emit emptyDoubleClicked(mapToScene(event->position().toPoint()));
        event->accept();
        return;
    }
    QGraphicsView::mouseDoubleClickEvent(event);
}

void BoardView::keyPressEvent(QKeyEvent *event)
{
    if (!m_editingCardId.isEmpty()) {
        // 编辑中：Esc 取消，其余键全部交给场景 → QGraphicsProxyWidget → 文本框。
        // 以前这里先吃 Delete/Backspace/Space/Ctrl+Z，结果在编辑器里退格会删掉整张卡。
        if (event->key() == Qt::Key_Escape) {
            emit editingCancelRequested();
            event->accept();
            return;
        }
        QGraphicsView::keyPressEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Escape && linkModeActive()) {
        emit linkCancelled();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape && m_escapeStopsPlayback) {
        emit stopPlaybackRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Space && m_spacePlaysVideo) {
        // 板内有视频在播（或选中了视频卡）：Space 是播放/暂停，不再进入"按住平移"。
        emit playPauseRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        m_spaceDown = true;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        emit deleteSelectedRequested();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Undo)) {
        emit undoRequested();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo)
        || (event->key() == Qt::Key_Z
            && event->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier))) {
        // Windows 的 QKeySequence::Redo 只包含 Ctrl+Y；原型和多数编辑器习惯的
        // Ctrl+Shift+Z 也认，别让人以为“重做没实现”。
        emit redoRequested();
        event->accept();
        return;
    }
    if ((event->modifiers() & Qt::ControlModifier) != 0 && event->key() == Qt::Key_0) {
        emit fitRequested();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Plus || event->key() == Qt::Key_Equal) {
        zoomBy(1.18);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Minus) {
        zoomBy(1.0 / 1.18);
        event->accept();
        return;
    }
    QGraphicsView::keyPressEvent(event);
}

BoardView::PanBurstStats BoardView::debugPanBurst(int events, bool coalescing, int intervalMs)
{
    PanBurstStats stats;
    stats.events = qMax(0, events);
    if (m_panTimer != nullptr) {
        m_panTimer->stop();
        m_panTimer->setInterval(qMax(0, intervalMs));
    }
    m_pendingPan = QPointF();
    m_panUpdates = 0;
    m_panning = false;
    const bool previousCoalescing = m_panCoalescing;
    m_panCoalescing = coalescing;
    const int buildsBefore = m_panSnapshotBuilds;
    const int paintsBefore = m_panSnapshotPaints;
    const qint64 paintMicrosBefore = m_paintMicrosTotal;
    const qint64 buildMicrosBefore = m_snapshotBuildMicrosTotal;
    m_maxPaintMicros = 0;
    m_maxSnapshotBuildMicros = 0;
    const QTransform before = transform();

    QPoint origin(viewport()->width() / 2, viewport()->height() / 2);
    bool found = false;
    for (int y = 60; y < viewport()->height() - 60 && !found; y += 40) {
        for (int x = 60; x < viewport()->width() - 60; x += 40) {
            const QPoint candidate(x, y);
            if (!interactiveAt(candidate)) {
                origin = candidate;
                found = true;
                break;
            }
        }
    }

    if (!found) {
        m_panCoalescing = previousCoalescing;
        return stats;
    }

    QElapsedTimer timer;
    timer.start();
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(origin),
                      QPointF(viewport()->mapToGlobal(origin)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    mousePressEvent(&press);

    int direction = 1;
    QPoint point = origin;
    for (int i = 0; i < stats.events; ++i) {
        int nextX = point.x() + direction * 6;
        if (nextX < 20 || nextX > viewport()->width() - 20) {
            direction = -direction;
            nextX = point.x() + direction * 6;
        }
        point.setX(nextX);
        QMouseEvent move(QEvent::MouseMove, QPointF(point),
                         QPointF(viewport()->mapToGlobal(point)), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        mouseMoveEvent(&move);
        QThread::msleep(1);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
    }

    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point),
                        QPointF(viewport()->mapToGlobal(point)), Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    mouseReleaseEvent(&release);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
    if (m_panTimer != nullptr) {
        m_panTimer->stop();
    }
    applyPendingPan();

    stats.updates = m_panUpdates;
    stats.snapshotBuilds = m_panSnapshotBuilds - buildsBefore;
    stats.snapshotPaints = m_panSnapshotPaints - paintsBefore;
    stats.paintMicros = m_paintMicrosTotal - paintMicrosBefore;
    stats.maxPaintMicros = m_maxPaintMicros;
    stats.snapshotBuildMicros = m_snapshotBuildMicrosTotal - buildMicrosBefore;
    stats.maxSnapshotBuildMicros = m_maxSnapshotBuildMicros;
    stats.micros = timer.nsecsElapsed() / 1000;
    setTransform(before);
    updateLinkBatching();
    viewport()->update();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 2);
    m_panCoalescing = previousCoalescing;
    if (m_panTimer != nullptr) {
        m_panTimer->setInterval(8);
    }
    return stats;
}

void BoardView::debugPanSnapshotFrame(const QString &snapshotPath, const QString &fullPath)
{
    if (scene() == nullptr) {
        return;
    }
    const QTransform before = transform();
    QPoint origin(viewport()->width() / 2, viewport()->height() / 2);
    bool found = false;
    for (int y = 60; y < viewport()->height() - 60 && !found; y += 40) {
        for (int x = 60; x < viewport()->width() - 60; x += 40) {
            if (!interactiveAt(QPoint(x, y))) {
                origin = QPoint(x, y);
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return;
    }
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(origin),
                      QPointF(viewport()->mapToGlobal(origin)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    mousePressEvent(&press);
    QPoint point = origin;
    for (int i = 0; i < 4; ++i) {
        point += QPoint(24, 16);
        QMouseEvent move(QEvent::MouseMove, QPointF(point),
                         QPointF(viewport()->mapToGlobal(point)), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        mouseMoveEvent(&move);
        QThread::msleep(10);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    }
    viewport()->grab().save(snapshotPath);

    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(point),
                        QPointF(viewport()->mapToGlobal(point)), Qt::LeftButton, Qt::NoButton,
                        Qt::NoModifier);
    mouseReleaseEvent(&release);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    viewport()->grab().save(fullPath);

    setTransform(before);
    updateLinkBatching();
    viewport()->update();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
}

void BoardView::keyReleaseEvent(QKeyEvent *event)
{
    if (!m_editingCardId.isEmpty()) {
        QGraphicsView::keyReleaseEvent(event);
        return;
    }
    if (event->key() == Qt::Key_Space) {
        m_spaceDown = false;
        if (!m_panning) {
            setCursor(Qt::ArrowCursor);
        }
        event->accept();
        return;
    }
    QGraphicsView::keyReleaseEvent(event);
}

} // namespace jiwei
