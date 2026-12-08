#include "probes/BoardProbes.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsItem>
#include <QGraphicsSceneMouseEvent>
#include <QImage>
#include <QLinearGradient>
#include <QLineEdit>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QTextStream>
#include <QThread>
#include <QVideoFrame>
#include <QVideoSink>

#include "probes/BoardProbeFixtures.h"
#include "probes/ProbeReport.h"
#include "probes/ProcessMemory.h"
#include "theme/Theme.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardEdit.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardFrameItem.h"
#include "windows/BoardInspector.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardMediaRuntime.h"
#include "windows/BoardScene.h"
#include "windows/BoardSource.h"
#include "windows/BoardSourceRail.h"
#include "windows/BoardView.h"
#include "windows/BoardVideoOverlay.h"
#include "windows/MediaCaches.h"
#include "windows/video_thumbs.h"

#include <algorithm>

namespace jiwei
{
namespace probes
{

BoardProbes::BoardProbes(BoardWindow &window)
    : QObject(&window)
    , m_context(window.m_context)
    , m_document(window.m_document)
    , m_mediaRuntime(window.m_mediaRuntime)
    , m_scene(window.m_scene)
    , m_view(window.m_view)
    , m_inspector(window.m_inspector)
    , m_history(window.m_history)
    , m_searchEdit(window.m_searchEdit)
    , m_saveTimer(window.m_saveTimer)
    , m_mediaCacheLease(window.m_mediaCacheLease)
    , m_goalId(window.m_goalId)
    , m_loaded(window.m_loaded)
    , m_gestureActive(window.m_gestureActive)
    , m_rail(window.m_rail)
    , m_entries(window.m_entries)
    , m_goalRows(window.m_goalRows)
    , m_window(window)
{
    setObjectName(QStringLiteral("boardProbes"));
}

BoardProbes &forBoard(BoardWindow &window)
{
    if (auto *existing = window.findChild<BoardProbes *>(QString(), Qt::FindDirectChildrenOnly)) {
        return *existing;
    }
    return *new BoardProbes(window);
}

void BoardProbes::rebuildScene()
{
    m_window.rebuildScene();
}

void BoardProbes::updateHistoryButtons()
{
    m_window.updateHistoryButtons();
}

void BoardProbes::refreshInspector()
{
    m_window.refreshInspector();
}

void BoardProbes::applyBoardFilter()
{
    m_window.applyBoardFilter();
}

void BoardProbes::syncDocumentFromItems()
{
    m_window.syncDocumentFromItems();
}

void BoardProbes::pushUndo()
{
    m_window.pushUndo();
}

void BoardProbes::finishGesture()
{
    m_window.finishGesture();
}

void BoardProbes::undo()
{
    m_window.undo();
}

void BoardProbes::redo()
{
    m_window.redo();
}

bool BoardProbes::isVisible() const
{
    return m_window.isVisible();
}

BoardCard *BoardProbes::cardById(const QString &id)
{
    return m_window.cardById(id);
}

const BoardCard *BoardProbes::cardById(const QString &id) const
{
    return m_window.cardById(id);
}

int BoardProbes::width() const
{
    return m_window.width();
}

int BoardProbes::height() const
{
    return m_window.height();
}

QPixmap BoardProbes::grab()
{
    return m_window.grab();
}

quintptr BoardProbes::winId() const
{
    return quintptr(m_window.winId());
}

void BoardProbes::activateWindow()
{
    m_window.activateWindow();
}

void BoardProbes::raise()
{
    m_window.raise();
}

bool BoardProbes::close()
{
    return m_window.close();
}

void BoardProbes::stopBoardVideo()
{
    m_window.stopBoardVideo();
}

void BoardProbes::toggleBoardMedia(const QString &cardId)
{
    m_window.toggleBoardMedia(cardId);
}

void BoardProbes::addSourceAt(const BoardSourceRef &ref, const QPointF &scenePos)
{
    m_window.addSourceAt(ref, scenePos);
}

void BoardProbes::applyBoardEdit(const BoardEditResult &edit)
{
    m_window.applyBoardEdit(edit);
}

void BoardProbes::deleteCardById(const QString &id)
{
    m_window.deleteCardById(id);
}

void BoardProbes::refreshBoardMedia()
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->refresh();
    }
}

BoardVideoOverlay *BoardProbes::overlay() const
{
    return m_mediaRuntime != nullptr ? m_mediaRuntime->overlay() : nullptr;
}

QString BoardProbes::activeCardId() const
{
    return m_mediaRuntime != nullptr ? m_mediaRuntime->activeCardId() : QString();
}

void BoardProbes::refreshFromSources()
{
    m_window.refreshFromSources();
}

void BoardProbes::scheduleSave()
{
    m_window.scheduleSave();
}

void BoardProbes::writeBackCard(const QString &cardId, BoardWriteBackKind kind, bool askConfirm)
{
    m_window.writeBackCard(cardId, kind, askConfirm);
}
void BoardProbes::debugRunAnalysisProbe(const QString &reportPath, const QString &pngPath)
{
    if (m_view == nullptr || m_scene == nullptr) {
        return;
    }
    const qint64 setupStart = QDateTime::currentMSecsSinceEpoch();

    // 真实图片供附件卡要缩略图（只放在夹具数据目录里）。
    //
    // 候选 09 起是**20 张不同图片**：同一张图会让 `imageDecodesVisible=1`，掩盖
    // "首开 / 首次滚动时可见的 N 张照片在同一帧里各解一次"的问题。尺寸用 1600x1200，
    // 让同步解码的成本在首帧耗时里可观察（纯色 96x64 的夹具量不出信噪比）。
    QString thumbnailPath;
    QStringList thumbnailPaths;
    if (!m_context.dataPath.isEmpty()) {
        const QString directory = QDir(m_context.dataPath).filePath(QStringLiteral("boards"));
        QDir().mkpath(directory);
        thumbnailPath = QDir(directory).filePath(QStringLiteral("stress-thumb.png"));
        QImage legacy(96, 64, QImage::Format_ARGB32_Premultiplied);
        legacy.fill(QColor(0x7C, 0x3A, 0xED));
        legacy.save(thumbnailPath);
        for (int i = 0; i < probes::StressBoardSpec{}.imageCards; ++i) {
            const QString path = QDir(directory).filePath(
                QStringLiteral("stress-thumb-%1.png").arg(i, 2, 10, QLatin1Char('0')));
            QImage image(1600, 1200, QImage::Format_RGB32);
            QPainter painter(&image);
            QLinearGradient gradient(0.0, 0.0, image.width(), image.height());
            gradient.setColorAt(0.0, QColor::fromHsv((i * 37) % 360, 170, 205));
            gradient.setColorAt(1.0, QColor::fromHsv((i * 37 + 120) % 360, 220, 125));
            painter.fillRect(image.rect(), gradient);
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(QPen(QColor(255, 255, 255, 150), 14));
            const int step = 90 + i * 7;
            for (int x = -image.height(); x < image.width(); x += step) {
                painter.drawLine(x, 0, x + image.height(), image.height());
            }
            painter.end();
            image.save(path);
            thumbnailPaths.append(path);
        }
    }
    probes::StressBoardSpec spec;
    spec.thumbnailPath = thumbnailPath;
    spec.thumbnailPaths = thumbnailPaths;
    BoardDocument document = probes::makeStressBoard(m_goalId, spec);

    // 候选 14：500 卡 / 1000 线的板在 release 下的保存拆账。用独立 goalId 与
    // 独立 BoardStore，避免碰真实板；量完删除主文件与 .bak。
    qint64 saveBoardBytes = -1;
    int saveRounds = 0;
    qint64 saveSerializeUs = -1;
    qint64 saveSerializeUsMin = -1;
    qint64 saveSerializeUsMax = -1;
    qint64 saveTotalUs = -1;
    qint64 saveTotalUsMin = -1;
    qint64 saveTotalUsMax = -1;
    int saveSerializations = -1;
    int saveWrites = 0;
    int saveWritesTotal = 0;
    qint64 saveBytesWritten = 0;
    qint64 saveNoopSerializeUs = -1;
    int saveNoopSerializations = -1;
    int saveNoopWrites = -1;
    int saveNoopNoops = -1;
    int saveNoopBackupRotated = -1;
    int saveNoopFileChanged = -1;
    QString saveProbeError;
    if (!m_context.dataPath.isEmpty()) {
        BoardStore saveStore(m_context.dataPath);
        const QString saveGoalId = QStringLiteral("debug-analysis-board-save");
        saveStore.remove(saveGoalId);
        BoardDocument saveDocument = document;
        saveDocument.goalId = saveGoalId;
        if (saveStore.save(saveDocument, &saveProbeError)) {
            QVector<qint64> serializeSamples;
            QVector<qint64> totalSamples;
            for (int i = 0; i < 5; ++i) {
                saveDocument.cards.last().text = QStringLiteral("保存探针 %1").arg(i);
                if (!saveStore.save(saveDocument, &saveProbeError)) {
                    break;
                }
                const BoardSaveStats stats = saveStore.lastSaveStats();
                serializeSamples.append(stats.serializeMicros);
                totalSamples.append(stats.totalMicros);
                saveSerializations = qMax(saveSerializations, stats.serializations);
                saveWrites = qMax(saveWrites, stats.writes);
                saveWritesTotal += stats.writes;
                saveBytesWritten += stats.bytes;
            }
            saveRounds = serializeSamples.size();
            if (!serializeSamples.isEmpty()) {
                std::sort(serializeSamples.begin(), serializeSamples.end());
                std::sort(totalSamples.begin(), totalSamples.end());
                saveSerializeUs = serializeSamples.at(serializeSamples.size() / 2);
                saveSerializeUsMin = serializeSamples.first();
                saveSerializeUsMax = serializeSamples.last();
                saveTotalUs = totalSamples.at(totalSamples.size() / 2);
                saveTotalUsMin = totalSamples.first();
                saveTotalUsMax = totalSamples.last();
            }
            const QString savePath = saveStore.filePath(saveGoalId);
            saveBoardBytes = QFileInfo(savePath).size();

            // no-op：等内容没有变化、但时钟已经走过一秒再存一次。只推进 updatedAt
            // 的保存不得写主文件，也不得把 .bak 从上一版滚成这一版。
            const qint64 writtenAt = saveDocument.updatedAt;
            while (QDateTime::currentSecsSinceEpoch() <= writtenAt) {
                QThread::msleep(10);
            }
            const auto readBytes = [](const QString &path) {
                QFile file(path);
                return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
            };
            const QByteArray mainBefore = readBytes(savePath);
            const QByteArray backupBefore = readBytes(savePath + QStringLiteral(".bak"));
            if (saveStore.save(saveDocument, &saveProbeError)) {
                const BoardSaveStats stats = saveStore.lastSaveStats();
                saveNoopSerializeUs = stats.serializeMicros;
                saveNoopSerializations = stats.serializations;
                saveNoopWrites = stats.writes;
                saveNoopNoops = stats.noops;
                saveNoopFileChanged = readBytes(savePath) == mainBefore ? 0 : 1;
                saveNoopBackupRotated =
                    readBytes(savePath + QStringLiteral(".bak")) == backupBefore ? 0 : 1;
            }
        }
        saveStore.remove(saveGoalId);
    }

    if (m_searchEdit != nullptr) {
        m_searchEdit->clear();
    }
    m_window.setRoleFilter(0, false);
    m_document = document;
    m_history.clear();
    m_loaded = true;
    rebuildScene();
    updateHistoryButtons();

    QString selected;
    for (BoardCardItem *item : m_scene->cardItems()) {
        if (item->card().role == BoardCardRole::Conclusion) {
            m_scene->clearSelection();
            item->setSelected(true);
            selected = item->id();
            break;
        }
    }
    refreshInspector();

    // 可平移范围的回归判据（ADR-0127）：内容四角都能落到视口中心。
    // 不真去移动视图，按 Qt 的滚动范围口径反推中心可达范围。
    const auto pannableCoversContent = [this]() {
        if (m_view == nullptr || m_scene == nullptr) {
            return false;
        }
        const QRectF content = m_scene->contentBounds();
        if (content.isEmpty()) {
            return true;
        }
        const qreal zoom = m_view->transform().m11();
        if (zoom <= 0.0) {
            return false;
        }
        const QSizeF viewport = QSizeF(m_view->viewport()->size());
        const QRectF sceneRect = m_view->scene()->sceneRect();
        const qreal halfWidth = viewport.width() / (2.0 * zoom);
        const qreal halfHeight = viewport.height() / (2.0 * zoom);
        const QRectF centerable(sceneRect.left() + halfWidth, sceneRect.top() + halfHeight,
                                sceneRect.width() - 2.0 * halfWidth,
                                sceneRect.height() - 2.0 * halfHeight);
        // 滚动条是整数：允许 1px 的取整误差。
        return centerable.adjusted(-1.0, -1.0, 1.0, 1.0).contains(content);
    };

    m_view->fitToContent(boardContentBounds(m_document.frames, m_document.cards));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();

    // 空闲自激判据（架构审查 08）：25% 全览、1000 条连线时，3 秒空闲里如果
    // paintEvent 还在被排下一帧，帧数会远大于 0。先测再决定要不要改触发点。
    m_view->debugResetPaintCount();
    QElapsedTimer idleTimer;
    idleTimer.start();
    while (idleTimer.elapsed() < 3000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    const int idlePaintEvents3s = m_view->debugPaintCount();

    const bool pannableCoversContentAtFit = pannableCoversContent();

    const int imageDecodesInitial =
        m_mediaCacheLease != nullptr ? m_mediaCacheLease->images.decodes() : 0;

    const auto measurePan = [this]() {
        QVector<qint64> values;
        for (int i = 0; i < 12; ++i) {
            QElapsedTimer timer;
            timer.start();
            m_view->translate(24.0, 12.0);
            m_view->viewport()->repaint();
            values.append(timer.nsecsElapsed() / 1000);
        }
        return values;
    };
    const auto measureZoom = [this]() {
        QVector<qint64> values;
        for (int i = 0; i < 8; ++i) {
            QElapsedTimer timer;
            timer.start();
            m_view->zoomBy(i % 2 == 0 ? 1.12 : 1.0 / 1.12);
            m_view->viewport()->repaint();
            values.append(timer.nsecsElapsed() / 1000);
        }
        return values;
    };

    BoardLinkItem::debugResetPaintCount();
    m_scene->debugResetBatchCounters();
    const QVector<qint64> fitPanMicros = measurePan();
    const int fitLinkBatchDraws = m_scene->debugBatchLinkDrawCount();
    const int fitLinkBatchGroups = m_scene->debugBatchGroupCount();
    const int fitLinkDirectPaints = BoardLinkItem::debugPaintCount();
    const QVector<qint64> fitZoomMicros = measureZoom();

    // 同一段平移关掉点阵：量“网格本身”那一笔。结论见 ADR-0116（约 0.7ms，
    // 剩下的是视口合成；缓存点阵没有收益，所以没有这张票的代码）。
    m_view->debugSetGridVisible(false);
    const QVector<qint64> fitPanNoGridMicros = measurePan();
    m_view->debugSetGridVisible(true);

    // 拖卡时的手势成本（ADR-0117）：同一段里 80ms 空闲表是否插进来重画整场景。
    // 同一进程 A/B：守卫开 / 守卫关（旧行为）；再单量一次“拖卡也搬快照”（ADR-0118）。
    m_view->debugSetDragSnapshot(false);
    const BoardView::CardDragBurstStats fitCardDrag = m_view->debugCardDragBurst(40, 10);
    m_view->debugSetGestureGuard(false);
    const BoardView::CardDragBurstStats fitCardDragUnguarded = m_view->debugCardDragBurst(40, 10);
    m_view->debugSetGestureGuard(true);
    m_view->debugSetDragSnapshot(true);
    const BoardView::CardDragBurstStats fitCardDragSnapshot = m_view->debugCardDragBurst(40, 10);
    // 拖区域（02c）：同一段 40 步，先常规重绘、再搬快照。
    m_view->debugSetDragSnapshot(false);
    const BoardView::CardDragBurstStats fitFrameDrag = m_view->debugFrameDragBurst(40, 10);
    m_view->debugSetDragSnapshot(true);
    const BoardView::CardDragBurstStats fitFrameDragSnapshot = m_view->debugFrameDragBurst(40, 10);
    const QString cardDragSnapshotPath = reportPath + QStringLiteral(".card-drag-snapshot.png");
    const QString cardDragFullPath = reportPath + QStringLiteral(".card-drag-full.png");
    m_view->debugCardDragFrame(cardDragSnapshotPath, cardDragFullPath);

    // 批量绘制只接管“画”，命中仍由原连线 item 负责：在 25% 下点一条线的中点，
    // 场景仍须把它列进命中结果。
    bool lowZoomLinkHit = false;
    for (BoardLinkItem *link : m_scene->linkItems()) {
        if (link == nullptr || !link->isVisible()) {
            continue;
        }
        const QLineF line = link->overviewLine();
        if (line.isNull()) {
            continue;
        }
        lowZoomLinkHit = m_scene->items(line.pointAt(0.5)).contains(link);
        break;
    }

    // 25% 全览的剩余成本拆开：只藏线 / 只藏卡，与 100% 那组同一口径。
    for (BoardLinkItem *link : m_scene->linkItems()) {
        link->setVisible(false);
    }
    m_view->viewport()->repaint();
    const QVector<qint64> fitPanWithoutLinks = measurePan();
    for (BoardLinkItem *link : m_scene->linkItems()) {
        link->updateVisibility();
    }
    for (BoardCardItem *card : m_scene->cardItems()) {
        card->setVisible(false);
    }
    m_view->viewport()->repaint();
    const QVector<qint64> fitPanWithoutCards = measurePan();
    for (BoardCardItem *card : m_scene->cardItems()) {
        card->setVisible(true);
    }
    applyBoardFilter();

    // 正常工作时是 100% 左右；再量一遍，与 25% 全览分开报。
    m_view->resetTransform();
    m_view->centerOn(QPointF(2600.0, 1200.0));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    const bool pannableCoversContentAt100 = pannableCoversContent();
    int visibleCardsAt100 = 0;
    int visibleLinksAt100 = 0;
    for (QGraphicsItem *item : m_view->items(m_view->viewport()->rect())) {
        if (qgraphicsitem_cast<BoardCardItem *>(item) != nullptr) {
            ++visibleCardsAt100;
        } else if (qgraphicsitem_cast<BoardLinkItem *>(item) != nullptr) {
            ++visibleLinksAt100;
        }
    }
    BoardLinkItem::debugResetPaintCount();
    const QVector<qint64> panMicros = measurePan();
    const int linkPaintsDuringPan = BoardLinkItem::debugPaintCount();
    const QVector<qint64> zoomMicros = measureZoom();

    // 100% 的网格 A/B：关掉点阵再量同一段平移（与 25% 同一口径）。
    m_view->debugSetGridVisible(false);
    const QVector<qint64> panNoGridMicros = measurePan();
    m_view->debugSetGridVisible(true);

    // 卡面缓存（ADR-0106）：换到一屏新的 100% 卡片，量第一帧与紧接着的第二帧。
    // 第一帧按卡建正文排版/缩放缩略图；第二帧只应复用缓存。基线两帧都做一遍。
    BoardCardItem::debugResetPaintCacheCounters();
    m_view->resetTransform();
    m_view->centerOn(QPointF(3400.0, 1800.0));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();
    const int cardLayoutFreshRepaint = BoardCardItem::debugTextLayoutBuildCount();
    const int cardThumbnailFreshRepaint = BoardCardItem::debugThumbnailScaleCount();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();
    const int cardLayoutRepeatRepaint =
        BoardCardItem::debugTextLayoutBuildCount() - cardLayoutFreshRepaint;
    const int cardThumbnailRepeatRepaint =
        BoardCardItem::debugThumbnailScaleCount() - cardThumbnailFreshRepaint;

    // 拖动合并（ADR-0108）：同一段 120 个鼠标移动，比较“每事件一次 translate”
    // 与“一帧一次”。探针会恢复到调用前的视图位置。
    const BoardView::PanBurstStats panBurstInstant = m_view->debugPanBurst(120, false, 16);
    const BoardView::PanBurstStats panBurstCoalesced = m_view->debugPanBurst(120, true, 16);
    const BoardView::PanBurstStats panBurst8 = m_view->debugPanBurst(120, true, 8);
    const BoardView::PanBurstStats panBurst4 = m_view->debugPanBurst(120, true, 4);
    const BoardView::PanBurstStats panBurst0 = m_view->debugPanBurst(120, true, 0);
    const QString panSnapshotFramePath = reportPath + QStringLiteral(".pan-snapshot.png");
    const QString panSnapshotFullPath = reportPath + QStringLiteral(".pan-full.png");
    m_view->debugPanSnapshotFrame(panSnapshotFramePath, panSnapshotFullPath);

    // 诊断：分开量“只藏线”“只藏卡”，看大板卡在哪一层。
    for (BoardLinkItem *link : m_scene->linkItems()) {
        link->setVisible(false);
    }
    m_view->viewport()->repaint();
    const QVector<qint64> panWithoutLinks = measurePan();
    for (BoardLinkItem *link : m_scene->linkItems()) {
        link->updateVisibility();
    }
    for (BoardCardItem *card : m_scene->cardItems()) {
        card->setVisible(false);
    }
    m_view->viewport()->repaint();
    const QVector<qint64> panWithoutCards = measurePan();
    for (BoardCardItem *card : m_scene->cardItems()) {
        card->setVisible(true);
    }
    applyBoardFilter();
    if (!selected.isEmpty()) {
        if (BoardCardItem *item = m_scene->cardItem(selected)) {
            m_scene->clearSelection();
            item->setSelected(true);
        }
    }
    refreshInspector();
    m_view->viewport()->repaint();

    // 缩略图懒加载：先在低位缩放的整板截图上数一次，再以 100% 看附件，
    // 最后滚到远处的便签区——第三次的数字不应再涨。
    m_view->resetTransform();
    // 同一屏附件卡连续两帧：第二帧不应再 SmoothTransformation 缩放同一张缩略图。
    BoardCardItem::debugResetPaintCacheCounters();
    // 先冲掉上一位置排着的重绘，再 `centerOn` + 只量那一帧：否则 `centerOn` 之后的一次
    // `processEvents()` 会替我们先把首帧画完（同步时代正是那一下在解码，量到的是第二帧）。
    QCoreApplication::processEvents();
    m_view->centerOn(QPointF(1200.0, -110.0));

    // 候选 09 的首帧判据：**只量 `repaint()` 本身**（同步绘制），之后才 pump 异步解码。
    // 改前：N 张不同照片在这一帧里 `get()` 同步解完；改后：这一帧只发 request、画占位。
    auto *imageThumbs = m_mediaCacheLease != nullptr ? &m_mediaCacheLease->images : nullptr;
    const int imageDecodesBeforePaint = imageThumbs != nullptr ? imageThumbs->decodes() : 0;
    const int imageSyncDecodesBeforePaint =
        imageThumbs != nullptr ? imageThumbs->syncDecodes() : 0;
    const int imageRequestsBeforePaint =
        imageThumbs != nullptr ? imageThumbs->requestedCount() : 0;
    QElapsedTimer imageFirstPaintTimer;
    imageFirstPaintTimer.start();
    m_view->viewport()->repaint();
    const qint64 imageFirstPaintMicros = imageFirstPaintTimer.nsecsElapsed() / 1000;
    const int imageDecodesFirstPaint =
        (imageThumbs != nullptr ? imageThumbs->decodes() : 0) - imageDecodesBeforePaint;
    const int imageSyncDecodesFirstPaint =
        (imageThumbs != nullptr ? imageThumbs->syncDecodes() : 0) - imageSyncDecodesBeforePaint;
    const int imageRequestsFirstPaint =
        (imageThumbs != nullptr ? imageThumbs->requestedCount() : 0) - imageRequestsBeforePaint;

    QCoreApplication::processEvents();
    const int cardThumbnailScaleFirstRepaint = BoardCardItem::debugThumbnailScaleCount();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();
    const int cardThumbnailScaleSecondRepaint =
        BoardCardItem::debugThumbnailScaleCount() - cardThumbnailScaleFirstRepaint;

    // 首帧不等解码，但探针要等"可见的都补上了"再数总数 / 判 visible-only。
    QElapsedTimer imageSettleTimer;
    imageSettleTimer.start();
    while (imageThumbs != nullptr && imageThumbs->busy()
           && imageSettleTimer.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    const qint64 imageSettleMs = imageSettleTimer.elapsed();
    const int imageDecodesVisible = imageThumbs != nullptr ? imageThumbs->decodes() : 0;
    m_view->centerOn(QPointF(4800.0, 2100.0));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();
    // 滚到没有图片卡的便签区：不应再请求 / 解码新的图片。
    QElapsedTimer imageScrollSettleTimer;
    imageScrollSettleTimer.start();
    while (imageThumbs != nullptr && imageThumbs->busy()
           && imageScrollSettleTimer.elapsed() < 2000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    const int imageDecodesAfterScroll = imageThumbs != nullptr ? imageThumbs->decodes() : 0;

    m_view->fitToContent(boardContentBounds(m_document.frames, m_document.cards));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();

    // 拖动（ADR-0102）：走与鼠标拖动同一条 cardsMoved / 邻域刷新路径。
    const auto firstVisibleCard = [this]() -> BoardCardItem * {
        for (QGraphicsItem *item : m_view->items(m_view->viewport()->rect())) {
            if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
                return card;
            }
        }
        return m_scene->cardItems().isEmpty() ? nullptr : m_scene->cardItems().constFirst();
    };
    const auto measureCardDrag = [this](BoardCardItem *card, int steps) {
        QVector<qint64> values;
        if (card == nullptr) {
            return values;
        }
        for (int i = 0; i < steps; ++i) {
            QElapsedTimer timer;
            timer.start();
            const QPointF delta(i % 2 == 0 ? QPointF(8.0, 0.0) : QPointF(-8.0, 0.0));
            m_scene->moveCardsBy(QStringList{card->id()}, delta);
            m_view->viewport()->repaint();
            values.append(timer.nsecsElapsed() / 1000);
        }
        return values;
    };

    const QVector<qint64> dragFitMicros = measureCardDrag(firstVisibleCard(), 20);

    m_view->resetTransform();
    m_view->centerOn(QPointF(2600.0, 1200.0));
    QCoreApplication::processEvents();
    const QVector<qint64> drag100Micros = measureCardDrag(firstVisibleCard(), 20);

    int frameDragCards = 0;
    QVector<qint64> frameDragMicros;
    if (!m_scene->frameItems().isEmpty()) {
        BoardFrameItem *frame = m_scene->frameItems().constFirst();
        QStringList frameCardIds;
        for (BoardCardItem *card : m_scene->cardItems()) {
            if (boardCenterInFrame(QRectF(card->scenePos(), card->boundingRect().size()),
                                   frame->frame().rect)) {
                frameCardIds.append(card->id());
            }
        }
        frameDragCards = frameCardIds.size();
        m_view->centerOn(frame->sceneBoundingRect().center());
        QCoreApplication::processEvents();
        for (int i = 0; i < 3; ++i) {
            QElapsedTimer timer;
            timer.start();
            m_scene->moveCardsBy(frameCardIds, QPointF(8.0, 0.0));
            m_view->viewport()->repaint();
            frameDragMicros.append(timer.nsecsElapsed() / 1000);
        }
        // 探针夹具要留在原位，后面的截图不能是一块被拖走的板。
        m_scene->moveCardsBy(frameCardIds, QPointF(-24.0, 0.0));
    }

    m_view->fitToContent(boardContentBounds(m_document.frames, m_document.cards));
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    QCoreApplication::processEvents();

    // ADR-0102 的接线检查：移动一张卡，只允许相邻的连线被 updateGeometry()。
    int dragUpdatedLinks = -1;
    int dragExpectedLinks = -1;
    if (BoardCardItem *card = m_scene->cardItem(selected)) {
        BoardLinkGraph graph;
        graph.build(m_document.links);
        dragExpectedLinks = graph.linksTouching(QSet<QString>{selected}).size();
        BoardLinkItem::debugResetGeometryCount();
        m_scene->moveCardsBy(QStringList{selected}, QPointF(8.0, 0.0));
        dragUpdatedLinks = BoardLinkItem::debugGeometryCount();
        m_scene->moveCardsBy(QStringList{selected}, QPointF(-8.0, 0.0));
    }
    // ADR-0104：场景 → 文档的 O(C) 对齐，以及“加一张便签 → 撤销 → 重做”的补丁栈。
    QVector<qint64> syncMicros;
    for (int i = 0; i < 5; ++i) {
        QElapsedTimer timer;
        timer.start();
        syncDocumentFromItems();
        syncMicros.append(timer.nsecsElapsed() / 1000);
    }
    const int cardsBeforeHistory = m_document.cards.size();
    const int fullBuildsBeforeHistory = m_scene->debugFullBuildCount();
    QElapsedTimer historyAddTimer;
    historyAddTimer.start();
    debugCreateNote(QStringLiteral("历史栈探针"), QPointF(40, 40));
    const qint64 historyAddMicros = historyAddTimer.nsecsElapsed() / 1000;
    const int undoCountAfterAdd = m_history.undoCount();
    const int historyAddCardChanges = m_history.lastUndoCardCount();
    const int incrementalBeforeUndo = m_scene->debugIncrementalApplyCount();
    QElapsedTimer historyUndoTimer;
    historyUndoTimer.start();
    undo();
    const qint64 historyUndoMicros = historyUndoTimer.nsecsElapsed() / 1000;
    const int cardsAfterUndo = m_document.cards.size();
    const int sceneCardsAfterUndo = m_scene->cardItems().size();
    const int sceneLinksAfterUndo = m_scene->linkItems().size();
    const int undoFullBuilds = m_scene->debugFullBuildCount() - fullBuildsBeforeHistory;
    const int undoIncrementalApplies =
        m_scene->debugIncrementalApplyCount() - incrementalBeforeUndo;
    QElapsedTimer historyRedoTimer;
    historyRedoTimer.start();
    redo();
    const qint64 historyRedoMicros = historyRedoTimer.nsecsElapsed() / 1000;
    const int cardsAfterRedo = m_document.cards.size();
    const int sceneCardsAfterRedo = m_scene->cardItems().size();
    const int sceneLinksAfterRedo = m_scene->linkItems().size();
    const int redoFullBuilds = m_scene->debugFullBuildCount() - fullBuildsBeforeHistory - undoFullBuilds;
    const int redoIncrementalApplies =
        m_scene->debugIncrementalApplyCount() - incrementalBeforeUndo - undoIncrementalApplies;
    undo(); // 把夹具恢复原样；最后的 redo 栈留着，不影响截图
    const int cardsAfterFinalUndo = m_document.cards.size();
    const int redoCountAfterUndo = m_history.redoCount();

    // 手势路径：拖动期间不落栈，松手才落；一次移动只存一张卡，撤销/重做都回得来。
    int gestureHistoryPatchCards = -1;
    bool gestureUndoRestored = false;
    bool gestureRedoRestored = false;
    if (BoardCardItem *cardItem = m_scene->cardItem(selected)) {
        const QPointF before = cardItem->pos();
        m_window.beginGestureUndo();
        m_gestureActive = true;
        m_scene->moveCardsBy(QStringList{selected}, QPointF(8.0, 0.0));
        m_scene->moveCardsBy(QStringList{selected}, QPointF(8.0, 0.0));
        finishGesture();
        gestureHistoryPatchCards = m_history.lastUndoCardCount();
        const QPointF after = cardItem->pos();
        undo();
        BoardCardItem *restored = m_scene->cardItem(selected);
        gestureUndoRestored = restored != nullptr && restored->pos() == before;
        redo();
        BoardCardItem *redone = m_scene->cardItem(selected);
        gestureRedoRestored = redone != nullptr && redone->pos() == after;
        undo();
        if (BoardCardItem *item = m_scene->cardItem(selected)) {
            m_scene->clearSelection();
            item->setSelected(true);
        }
        refreshInspector();
    }

    // 拖起一张卡先要走的那条路：commit + O(C) 对齐 + 记一份起点（不再拷 60 份整板）。
    QVector<qint64> pushMicros;
    for (int i = 0; i < 3; ++i) {
        QElapsedTimer timer;
        timer.start();
        m_window.beginGestureUndo();
        pushMicros.append(timer.nsecsElapsed() / 1000);
    }
    m_history.clear();

    // 一次单卡补丁落到场景的成本（候选 04）：派生事实目前仍是整份重建。
    QVector<qint64> patchMicros;
    if (!m_document.cards.isEmpty()) {
        const BoardCard patchCardOriginal = m_document.cards.constFirst();
        for (int i = 0; i < 10; ++i) {
            BoardCard edited = patchCardOriginal;
            edited.text = (i % 2 == 0) ? patchCardOriginal.text + QStringLiteral("x")
                                       : patchCardOriginal.text;
            const BoardEditResult result = boardUpdateCard(m_document, edited);
            if (!result.ok) {
                break;
            }
            QElapsedTimer timer;
            timer.start();
            m_scene->applyDocumentPatch(m_document, result.patch);
            patchMicros.append(timer.nsecsElapsed() / 1000);
        }
    }

    // 拖动测量会排自动保存；夹具不落盘，报告/截图前把这一拍停掉。
    if (m_saveTimer != nullptr) {
        m_saveTimer->stop();
    }

    const auto stats = [](const QVector<qint64> &values) {
        qint64 sum = 0;
        qint64 maximum = 0;
        for (qint64 value : values) {
            sum += value;
            maximum = qMax(maximum, value);
        }
        const double average = values.isEmpty() ? 0.0 : double(sum) / values.size() / 1000.0;
        return QPair<double, double>(average, double(maximum) / 1000.0);
    };
    const QPair<double, double> fitPanStats = stats(fitPanMicros);
    const QPair<double, double> fitZoomStats = stats(fitZoomMicros);
    const QPair<double, double> fitNoGridStats = stats(fitPanNoGridMicros);
    const QPair<double, double> fitNoLinksStats = stats(fitPanWithoutLinks);
    const QPair<double, double> fitNoCardsStats = stats(fitPanWithoutCards);
    const QPair<double, double> panStats = stats(panMicros);
    const QPair<double, double> zoomStats = stats(zoomMicros);
    const QPair<double, double> noGridStats = stats(panNoGridMicros);
    const QPair<double, double> noLinksStats = stats(panWithoutLinks);
    const QPair<double, double> noCardsStats = stats(panWithoutCards);
    const QPair<double, double> dragFitStats = stats(dragFitMicros);
    const QPair<double, double> drag100Stats = stats(drag100Micros);
    const QPair<double, double> frameDragStats = stats(frameDragMicros);
    const QPair<double, double> syncStats = stats(syncMicros);
    const QPair<double, double> pushStats = stats(pushMicros);
    const QPair<double, double> patchStats = stats(patchMicros);

    // 候选 03 / ADR-0120：右栏内容在“什么都没变”的动作里整份重算。
    // 同一进程量三档：只刷新右栏 / 一次保存或筛选的 apply+refresh / 区域改大小只更新面板。
    QVector<qint64> inspectorRefreshMicros;
    QVector<qint64> inspectorFilterMicros;
    QVector<qint64> inspectorRoundMicros;
    QVector<qint64> inspectorFrameMicros;
    QVector<qint64> inspectorFramePanelMicros;
    BoardInspector::DebugStats inspectorRefreshDebug;
    BoardInspector::DebugStats inspectorFilterDebug;
    BoardInspector::DebugStats inspectorRoundDebug;
    BoardInspector::DebugStats inspectorFrameDebug;
    BoardInspector::DebugStats inspectorFramePanelDebug;
    if (m_inspector != nullptr) {
        m_window.applyBoardFilter(QSet<QString>(), true); // 先把 feed 对齐到当前文档

        m_inspector->debugResetStats();
        for (int i = 0; i < 10; ++i) {
            QElapsedTimer timer;
            timer.start();
            refreshInspector();
            inspectorRefreshMicros.append(timer.nsecsElapsed() / 1000);
        }
        inspectorRefreshDebug = m_inspector->debugStats();

        QSet<QString> oneChanged;
        if (!m_document.cards.isEmpty()) {
            oneChanged.insert(m_document.cards.constFirst().id);
        }
        m_inspector->debugResetStats();
        for (int i = 0; i < 10; ++i) {
            QElapsedTimer timer;
            timer.start();
            m_window.applyBoardFilter(oneChanged, false);
            inspectorFilterMicros.append(timer.nsecsElapsed() / 1000);
        }
        inspectorFilterDebug = m_inspector->debugStats();

        m_inspector->debugResetStats();
        for (int i = 0; i < 10; ++i) {
            QElapsedTimer timer;
            timer.start();
            m_window.applyBoardFilter(oneChanged, false);
            refreshInspector();
            inspectorRoundMicros.append(timer.nsecsElapsed() / 1000);
        }
        inspectorRoundDebug = m_inspector->debugStats();

        m_scene->clearSelection();
        BoardFrameItem *frameItem =
            m_document.frames.isEmpty() ? nullptr : m_scene->frameItem(m_document.frames.constFirst().id);
        if (frameItem != nullptr) {
            frameItem->setSelected(true);
            m_inspector->debugResetStats();
            for (int i = 0; i < 10; ++i) {
                QElapsedTimer timer;
                timer.start();
                refreshInspector();
                inspectorFrameMicros.append(timer.nsecsElapsed() / 1000);
            }
            inspectorFrameDebug = m_inspector->debugStats();

            // 真实改大小每一拍矩形都在变：量的是生产处理器那一句（只改尺寸读数）。
            m_inspector->debugResetStats();
            const BoardFrame baseFrame = m_window.inspectorSelection().frame;
            for (int i = 0; i < 10; ++i) {
                QRectF rect = baseFrame.rect;
                rect.setWidth(baseFrame.rect.width() + i + 1.0);
                QElapsedTimer timer;
                timer.start();
                m_inspector->updateSelectedFrameRect(rect);
                inspectorFramePanelMicros.append(timer.nsecsElapsed() / 1000);
            }
            inspectorFramePanelDebug = m_inspector->debugStats();
            m_scene->clearSelection();
            if (BoardCardItem *card = m_scene->cardItem(selected)) {
                card->setSelected(true);
            }
            refreshInspector();
        }
    }
    const QPair<double, double> inspectorRefreshStats = stats(inspectorRefreshMicros);
    const QPair<double, double> inspectorFilterStats = stats(inspectorFilterMicros);
    const QPair<double, double> inspectorRoundStats = stats(inspectorRoundMicros);
    const QPair<double, double> inspectorFrameStats = stats(inspectorFrameMicros);
    const QPair<double, double> inspectorFramePanelStats = stats(inspectorFramePanelMicros);

    int visibleCards = 0;
    for (QGraphicsItem *item : m_view->items(m_view->viewport()->rect())) {
        if (qgraphicsitem_cast<BoardCardItem *>(item) != nullptr) {
            ++visibleCards;
        }
    }
    const auto buttonState = [this](const QString &name) {
        return m_inspector != nullptr ? m_inspector->debugButtonState(name) : QStringLiteral("-");
    };
    const QString selectedRole = selected.isEmpty()
        ? QStringLiteral("-")
        : (cardById(selected) != nullptr
               ? boardCardRoleLabel(cardById(selected)->role)
               : QStringLiteral("-"));

    // 25% 全览的整场景快照：长距离拖不再每 160px 重抓。探针在 fit 位置单独量一次。
    m_view->fitToContent(boardContentBounds(m_document.frames, m_document.cards));
    QCoreApplication::processEvents();
    m_view->debugPreparePanSnapshot();
    const BoardView::PanBurstStats fitPanBurst = m_view->debugPanBurst(120, true, 8);
    m_view->fitToContent(boardContentBounds(m_document.frames, m_document.cards));
    QCoreApplication::processEvents();

    const qint64 setupMs = QDateTime::currentMSecsSinceEpoch() - setupStart;
    // 候选 04：增量维护的线邻接表必须与“从当前连线重建一份”一致。
    const bool linkGraphConsistent = m_scene->debugLinkGraphConsistent();

    const bool videoHostVisible = overlay() != nullptr && overlay()->hostVisible();
    const QRect videoHostRect = overlay() != nullptr ? overlay()->hostRect() : QRect();
    const QRect videoControlRect =
        overlay() != nullptr ? overlay()->controlRect() : QRect();

    // 探针开关：收起左右两栏（或只收一边）再截图，核对“侧栏只占宽度、不让画布横跳”
    // 与“画布吃满两栏宽度”的布局；不影响上面的性能测量。
    const QStringList probeArguments = QApplication::arguments();
    const int collapseArg = probeArguments.indexOf(QStringLiteral("--board-collapse-panels"));
    QString collapseMode;
    QPoint anchorWindow;
    QPointF anchorScene;
    QPoint anchorBefore;
    if (collapseArg >= 0) {
        collapseMode = QStringLiteral("both");
        if (collapseArg + 1 < probeArguments.size()
            && !probeArguments.at(collapseArg + 1).startsWith(QLatin1Char('-'))) {
            collapseMode = probeArguments.at(collapseArg + 1).toLower();
        }
        anchorWindow = m_window.mapToGlobal(m_window.rect().center());
        anchorScene = m_view->mapToScene(m_view->viewport()->mapFromGlobal(anchorWindow));
        anchorBefore = m_view->viewport()->mapToGlobal(m_view->mapFromScene(anchorScene));
        if (collapseMode != QStringLiteral("inspector")) {
            m_window.setRailExpanded(false);
        }
        if (collapseMode != QStringLiteral("rail")) {
            m_window.setInspectorExpanded(false);
        }
        QCoreApplication::processEvents();
    }
    const QPoint anchorAfter =
        collapseMode.isEmpty()
            ? QPoint()
            : m_view->viewport()->mapToGlobal(m_view->mapFromScene(anchorScene));

    QFile report(reportPath);
    if (report.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream out(&report);
        out << "analysis-board\n";
        out << "goal=" << m_goalId << "\n";
        out << "theme=" << (Theme::isDark() ? "dark" : "light") << "\n";
        out << "window=" << width() << "x" << height() << "\n";
        out << "railWidth="
            << (m_window.m_railPanel != nullptr ? m_window.m_railPanel->width() : -1) << "\n";
        out << "railVisible="
            << (m_window.m_railPanel != nullptr && m_window.m_railPanel->isVisible() ? 1 : 0)
            << "\n";
        out << "inspectorWidth="
            << (m_window.m_inspector != nullptr ? m_window.m_inspector->width() : -1) << "\n";
        out << "inspectorVisible="
            << (m_window.m_inspector != nullptr && m_window.m_inspector->isVisible() ? 1 : 0)
            << "\n";
        out << "viewWidth="
            << (m_window.m_view != nullptr ? m_window.m_view->width() : -1) << "\n";
        out << "collapseMode=" << (collapseMode.isEmpty() ? QStringLiteral("none") : collapseMode)
            << "\n";
        out << "collapseAnchorDx=" << (anchorAfter.x() - anchorBefore.x()) << "\n";
        out << "collapseAnchorDy=" << (anchorAfter.y() - anchorBefore.y()) << "\n";
        out << "frames=" << m_document.frames.size() << "\n";
        out << "cards=" << m_document.cards.size() << "\n";
        out << "links=" << m_document.links.size() << "\n";
        // 候选 14：保存拆账（一次变化的保存 / 一次 no-op 保存）。
        out << "saveBoardBytes=" << saveBoardBytes << "\n";
        out << "saveRounds=" << saveRounds << "\n";
        out << "saveSerializeUs=" << saveSerializeUs << "\n";
        out << "saveSerializeUsMin=" << saveSerializeUsMin << "\n";
        out << "saveSerializeUsMax=" << saveSerializeUsMax << "\n";
        out << "saveTotalUs=" << saveTotalUs << "\n";
        out << "saveTotalUsMin=" << saveTotalUsMin << "\n";
        out << "saveTotalUsMax=" << saveTotalUsMax << "\n";
        out << "saveSerializations=" << saveSerializations << "\n";
        out << "saveWrites=" << saveWrites << "\n";
        out << "saveWritesTotal=" << saveWritesTotal << "\n";
        out << "saveBytesWritten=" << saveBytesWritten << "\n";
        out << "saveNoopSerializeUs=" << saveNoopSerializeUs << "\n";
        out << "saveNoopSerializations=" << saveNoopSerializations << "\n";
        out << "saveNoopWrites=" << saveNoopWrites << "\n";
        out << "saveNoopNoops=" << saveNoopNoops << "\n";
        out << "saveNoopBackupRotated=" << saveNoopBackupRotated << "\n";
        out << "saveNoopFileChanged=" << saveNoopFileChanged << "\n";
        out << "saveProbeError="
            << (saveProbeError.isEmpty() ? QStringLiteral("-") : saveProbeError) << "\n";
        out << "zoomPercent=" << QString::number(m_view->transform().m11() * 100.0, 'f', 1)
            << "\n";
        out << "visibleCards=" << visibleCards << "\n";
        out << "selected=" << selected << "\n";
        out << "selectedRole=" << selectedRole << "\n";
        out << "writeBackButton=" << buttonState(QStringLiteral("writeBack")) << "\n";
        out << "processButton=" << buttonState(QStringLiteral("process")) << "\n";
        out << "openWrittenButton=" << buttonState(QStringLiteral("openWritten")) << "\n";
        out << "mediaCacheId=" << (m_mediaCacheLease != nullptr ? m_mediaCacheLease->id : 0)
            << "\n";
        // 票 05 的最小探针字段（完整 --debug-board-media 是 07）。
        out << "hostVisible=" << (videoHostVisible ? 1 : 0) << "\n";
        out << "hostRect=" << videoHostRect.x() << "," << videoHostRect.y() << " "
            << videoHostRect.width() << "x" << videoHostRect.height() << "\n";
        out << "controlRect=" << videoControlRect.x() << "," << videoControlRect.y() << " "
            << videoControlRect.width() << "x" << videoControlRect.height() << "\n";
        out << "imageDecodesInitial=" << imageDecodesInitial << "\n";
        // 候选 09：首帧只量同步绘制本身；`image*FirstPaint` 是这一帧里真的解了几张 /
        // 发了几次异步请求。`ImageDecodesVisible` 仍是"可见的都补上之后"的总解码数。
        out << "imageFirstPaintUs=" << imageFirstPaintMicros << "\n";
        out << "imageDecodesFirstPaint=" << imageDecodesFirstPaint << "\n";
        out << "imageSyncDecodesFirstPaint=" << imageSyncDecodesFirstPaint << "\n";
        out << "imageRequestsFirstPaint=" << imageRequestsFirstPaint << "\n";
        out << "imageSettleMs=" << imageSettleMs << "\n";
        out << "imageRequestsTotal="
            << (imageThumbs != nullptr ? imageThumbs->requestedCount() : 0) << "\n";
        out << "imageSyncDecodesTotal="
            << (imageThumbs != nullptr ? imageThumbs->syncDecodes() : 0) << "\n";
        out << "imageCancelsTotal="
            << (imageThumbs != nullptr ? imageThumbs->cancelledCount() : 0) << "\n";
        out << "imagePendingAtReport="
            << (imageThumbs != nullptr && imageThumbs->busy() ? 1 : 0) << "\n";
        out << "imageDecodesVisible=" << imageDecodesVisible << "\n";
        out << "imageDecodesAfterScroll=" << imageDecodesAfterScroll << "\n";
        out << "imageThumbnailSources="
            << (m_mediaCacheLease != nullptr ? m_mediaCacheLease->images.sourceCount() : 0)
            << "\n";
        out << "videoThumbnailEntries="
            << (m_mediaCacheLease != nullptr ? m_mediaCacheLease->videos.entryCount() : 0)
            << "\n";
        out << "setupMs=" << setupMs << "\n";
        out << "fitZoomPercent=25.0\n";
        out << "idlePaintEvents3s=" << idlePaintEvents3s << "\n";
        out << "pannableCoversContentAtFit="
            << (pannableCoversContentAtFit ? "true" : "false") << "\n";
        out << "pannableCoversContentAt100="
            << (pannableCoversContentAt100 ? "true" : "false") << "\n";
        out << "fitPanAvgMs=" << QString::number(fitPanStats.first, 'f', 2) << "\n";
        out << "fitPanMaxMs=" << QString::number(fitPanStats.second, 'f', 2) << "\n";
        out << "fitZoomAvgMs=" << QString::number(fitZoomStats.first, 'f', 2) << "\n";
        out << "fitZoomMaxMs=" << QString::number(fitZoomStats.second, 'f', 2) << "\n";
        out << "fitPanWithin16ms=" << (fitPanStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "fitZoomWithin16ms=" << (fitZoomStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "fitPanWithin20ms=" << (fitPanStats.first <= 20.0 ? "true" : "false") << "\n";
        out << "fitZoomWithin20ms=" << (fitZoomStats.first <= 20.0 ? "true" : "false") << "\n";
        out << "fitPanWithoutLinksAvgMs=" << QString::number(fitNoLinksStats.first, 'f', 2)
            << "\n";
        out << "fitPanWithoutCardsAvgMs=" << QString::number(fitNoCardsStats.first, 'f', 2)
            << "\n";
        out << "fitPanNoGridAvgMs=" << QString::number(fitNoGridStats.first, 'f', 2) << "\n";
        out << "fitCardDragSteps=" << fitCardDrag.steps << "\n";
        out << "fitCardDragIdleBuilds=" << fitCardDrag.idleSnapshotBuilds << "\n";
        out << "fitCardDragIdleBuildMs="
            << QString::number(fitCardDrag.idleSnapshotBuildMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragMaxPaintMs="
            << QString::number(fitCardDrag.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragPaintMs="
            << QString::number(fitCardDrag.paintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragTotalMs="
            << QString::number(fitCardDrag.totalMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragUnguardedIdleBuilds=" << fitCardDragUnguarded.idleSnapshotBuilds << "\n";
        out << "fitCardDragUnguardedIdleBuildMs="
            << QString::number(fitCardDragUnguarded.idleSnapshotBuildMicros / 1000.0, 'f', 2)
            << "\n";
        out << "fitCardDragUnguardedTotalMs="
            << QString::number(fitCardDragUnguarded.totalMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragUnguardedPaintMs="
            << QString::number(fitCardDragUnguarded.paintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragUnguardedMaxPaintMs="
            << QString::number(fitCardDragUnguarded.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragSnapshotBuilds=" << fitCardDragSnapshot.gestureSnapshotBuilds << "\n";
        out << "fitCardDragSnapshotPaints=" << fitCardDragSnapshot.gestureSnapshotPaints << "\n";
        out << "fitCardDragSnapshotPaintMs="
            << QString::number(fitCardDragSnapshot.paintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragSnapshotMaxPaintMs="
            << QString::number(fitCardDragSnapshot.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitCardDragSnapshotTotalMs="
            << QString::number(fitCardDragSnapshot.totalMicros / 1000.0, 'f', 2) << "\n";
        out << "fitFrameDragSteps=" << fitFrameDrag.steps << "\n";
        out << "fitFrameDragPaintMs=" << QString::number(fitFrameDrag.paintMicros / 1000.0, 'f', 2)
            << "\n";
        out << "fitFrameDragMaxPaintMs="
            << QString::number(fitFrameDrag.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitFrameDragTotalMs=" << QString::number(fitFrameDrag.totalMicros / 1000.0, 'f', 2)
            << "\n";
        out << "fitFrameDragSnapshotBuilds=" << fitFrameDragSnapshot.gestureSnapshotBuilds << "\n";
        out << "fitFrameDragSnapshotPaints=" << fitFrameDragSnapshot.gestureSnapshotPaints << "\n";
        out << "fitFrameDragSnapshotPaintMs="
            << QString::number(fitFrameDragSnapshot.paintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitFrameDragSnapshotMaxPaintMs="
            << QString::number(fitFrameDragSnapshot.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitFrameDragSnapshotTotalMs="
            << QString::number(fitFrameDragSnapshot.totalMicros / 1000.0, 'f', 2) << "\n";
        out << "cardDragSnapshotFrame=" << cardDragSnapshotPath << "\n";
        out << "cardDragFullFrame=" << cardDragFullPath << "\n";
        out << "fitLinkBatchDraws=" << fitLinkBatchDraws << "\n";
        out << "fitLinkBatchGroups=" << fitLinkBatchGroups << "\n";
        out << "fitLinkDirectPaints=" << fitLinkDirectPaints << "\n";
        out << "lowZoomLinkHit=" << (lowZoomLinkHit ? "true" : "false") << "\n";
        out << "linksBatchedAtFit=" << (m_scene->linksBatched() ? "true" : "false") << "\n";
        out << "measureZoomPercent=100.0\n";
        out << "visibleCardsAt100=" << visibleCardsAt100 << "\n";
        out << "visibleLinksAt100=" << visibleLinksAt100 << "\n";
        out << "linkPaintsDuringPan=" << linkPaintsDuringPan << "\n";
        out << "cardLayoutFreshRepaint=" << cardLayoutFreshRepaint << "\n";
        out << "cardLayoutRepeatRepaint=" << cardLayoutRepeatRepaint << "\n";
        out << "cardThumbnailFreshRepaint=" << cardThumbnailFreshRepaint << "\n";
        out << "cardThumbnailRepeatRepaint=" << cardThumbnailRepeatRepaint << "\n";
        out << "cardThumbnailScaleFirstRepaint=" << cardThumbnailScaleFirstRepaint << "\n";
        out << "cardThumbnailScaleSecondRepaint=" << cardThumbnailScaleSecondRepaint << "\n";
        out << "panBurstEvents=" << panBurstInstant.events << "\n";
        out << "panBurstUpdatesInstant=" << panBurstInstant.updates << "\n";
        out << "panBurstUpdatesCoalesced=" << panBurstCoalesced.updates << "\n";
        out << "panBurstInstantMs=" << QString::number(panBurstInstant.micros / 1000.0, 'f', 2)
            << "\n";
        out << "panBurstCoalescedMs="
            << QString::number(panBurstCoalesced.micros / 1000.0, 'f', 2) << "\n";
        out << "panBurst8Updates=" << panBurst8.updates << "\n";
        out << "panBurst8Ms=" << QString::number(panBurst8.micros / 1000.0, 'f', 2) << "\n";
        out << "panBurst8SnapshotBuilds=" << panBurst8.snapshotBuilds << "\n";
        out << "panBurst8SnapshotPaints=" << panBurst8.snapshotPaints << "\n";
        out << "panBurst8PaintMs=" << QString::number(panBurst8.paintMicros / 1000.0, 'f', 2)
            << "\n";
        out << "panBurst8MaxPaintMs="
            << QString::number(panBurst8.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "panBurst8BuildMs=" << QString::number(panBurst8.snapshotBuildMicros / 1000.0,
                                                       'f', 2)
            << "\n";
        out << "panBurst8MaxBuildMs="
            << QString::number(panBurst8.maxSnapshotBuildMicros / 1000.0, 'f', 2) << "\n";
        out << "panBurst4Updates=" << panBurst4.updates << "\n";
        out << "panBurst4Ms=" << QString::number(panBurst4.micros / 1000.0, 'f', 2) << "\n";
        out << "panBurst0Updates=" << panBurst0.updates << "\n";
        out << "panBurst0Ms=" << QString::number(panBurst0.micros / 1000.0, 'f', 2) << "\n";
        out << "panSteps=" << panMicros.size() << "\n";
        out << "panAvgMs=" << QString::number(panStats.first, 'f', 2) << "\n";
        out << "panMaxMs=" << QString::number(panStats.second, 'f', 2) << "\n";
        out << "zoomSteps=" << zoomMicros.size() << "\n";
        out << "zoomAvgMs=" << QString::number(zoomStats.first, 'f', 2) << "\n";
        out << "zoomMaxMs=" << QString::number(zoomStats.second, 'f', 2) << "\n";
        out << "panWithoutLinksAvgMs=" << QString::number(noLinksStats.first, 'f', 2) << "\n";
        out << "panWithoutCardsAvgMs=" << QString::number(noCardsStats.first, 'f', 2) << "\n";
        out << "panNoGridAvgMs=" << QString::number(noGridStats.first, 'f', 2) << "\n";
        out << "panWithin16ms=" << (panStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "zoomWithin16ms=" << (zoomStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "dragFitSteps=" << dragFitMicros.size() << "\n";
        out << "dragFitAvgMs=" << QString::number(dragFitStats.first, 'f', 2) << "\n";
        out << "dragFitMaxMs=" << QString::number(dragFitStats.second, 'f', 2) << "\n";
        out << "drag100Steps=" << drag100Micros.size() << "\n";
        out << "drag100AvgMs=" << QString::number(drag100Stats.first, 'f', 2) << "\n";
        out << "drag100MaxMs=" << QString::number(drag100Stats.second, 'f', 2) << "\n";
        out << "frameDragCards=" << frameDragCards << "\n";
        out << "frameDragAvgMs=" << QString::number(frameDragStats.first, 'f', 2) << "\n";
        out << "frameDragMaxMs=" << QString::number(frameDragStats.second, 'f', 2) << "\n";
        out << "dragFitWithin16ms=" << (dragFitStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "drag100Within16ms=" << (drag100Stats.first <= 16.0 ? "true" : "false") << "\n";
        out << "frameDragWithin16ms="
            << (frameDragStats.first <= 16.0 ? "true" : "false") << "\n";
        out << "dragUpdatedLinks=" << dragUpdatedLinks << "\n";
        out << "dragExpectedLinks=" << dragExpectedLinks << "\n";
        out << "dragOnlyNeighbors="
            << (dragUpdatedLinks >= 0 && dragUpdatedLinks == dragExpectedLinks ? "true" : "false")
            << "\n";
        out << "syncCardsAvgMs=" << QString::number(syncStats.first, 'f', 3) << "\n";
        out << "pushUndoAvgMs=" << QString::number(pushStats.first, 'f', 3) << "\n";
        out << "patchApplyAvgMs=" << QString::number(patchStats.first, 'f', 3) << "\n";
        // 候选 03 / ADR-0120：三档右栏刷新（10 次合计的扫卡/复制/建内容计数）。
        out << "inspectorRefreshAvgMs=" << QString::number(inspectorRefreshStats.first, 'f', 3)
            << "\n";
        out << "inspectorRefreshMaxMs=" << QString::number(inspectorRefreshStats.second, 'f', 3)
            << "\n";
        out << "inspectorFilterAvgMs=" << QString::number(inspectorFilterStats.first, 'f', 3)
            << "\n";
        out << "inspectorFilterMaxMs=" << QString::number(inspectorFilterStats.second, 'f', 3)
            << "\n";
        out << "inspectorRoundAvgMs=" << QString::number(inspectorRoundStats.first, 'f', 3)
            << "\n";
        out << "inspectorRoundMaxMs=" << QString::number(inspectorRoundStats.second, 'f', 3)
            << "\n";
        out << "inspectorFrameAvgMs=" << QString::number(inspectorFrameStats.first, 'f', 3)
            << "\n";
        out << "inspectorFrameMaxMs=" << QString::number(inspectorFrameStats.second, 'f', 3)
            << "\n";
        out << "inspectorFramePanelAvgMs="
            << QString::number(inspectorFramePanelStats.first, 'f', 3) << "\n";
        out << "inspectorFramePanelMaxMs="
            << QString::number(inspectorFramePanelStats.second, 'f', 3) << "\n";
        out << "inspectorRefreshScanCards=" << inspectorRefreshDebug.scanCards << "\n";
        out << "inspectorRefreshCardsCopied=" << inspectorRefreshDebug.cardsCopied << "\n";
        out << "inspectorRefreshContentBuilds=" << inspectorRefreshDebug.contentBuilds << "\n";
        out << "inspectorFilterScanCards=" << inspectorFilterDebug.scanCards << "\n";
        out << "inspectorFilterCardsCopied=" << inspectorFilterDebug.cardsCopied << "\n";
        out << "inspectorFilterContentBuilds=" << inspectorFilterDebug.contentBuilds << "\n";
        out << "inspectorRoundScanCards=" << inspectorRoundDebug.scanCards << "\n";
        out << "inspectorRoundCardsCopied=" << inspectorRoundDebug.cardsCopied << "\n";
        out << "inspectorRoundContentBuilds=" << inspectorRoundDebug.contentBuilds << "\n";
        out << "inspectorFrameScanCards=" << inspectorFrameDebug.scanCards << "\n";
        out << "inspectorFrameCardsCopied=" << inspectorFrameDebug.cardsCopied << "\n";
        out << "inspectorFrameContentBuilds=" << inspectorFrameDebug.contentBuilds << "\n";
        out << "inspectorFramePanelScanCards=" << inspectorFramePanelDebug.scanCards << "\n";
        out << "inspectorFramePanelCardsCopied=" << inspectorFramePanelDebug.cardsCopied << "\n";
        out << "inspectorFramePanelContentBuilds=" << inspectorFramePanelDebug.contentBuilds
            << "\n";
        out << "historyUndoCountAfterAdd=" << undoCountAfterAdd << "\n";
        out << "historyAddCardChanges=" << historyAddCardChanges << "\n";
        out << "historyAddMs=" << QString::number(historyAddMicros / 1000.0, 'f', 2) << "\n";
        out << "historyUndoMs=" << QString::number(historyUndoMicros / 1000.0, 'f', 2) << "\n";
        out << "historyRedoMs=" << QString::number(historyRedoMicros / 1000.0, 'f', 2) << "\n";
        out << "historyUndoFullBuilds=" << undoFullBuilds << "\n";
        out << "historyRedoFullBuilds=" << redoFullBuilds << "\n";
        out << "historyIncrementalApplies=" << (undoIncrementalApplies + redoIncrementalApplies)
            << "\n";
        out << "historyUndoSceneCards=" << sceneCardsAfterUndo << "\n";
        out << "historyRedoSceneCards=" << sceneCardsAfterRedo << "\n";
        out << "historyUndoSceneLinks=" << sceneLinksAfterUndo << "\n";
        out << "historyRedoSceneLinks=" << sceneLinksAfterRedo << "\n";
        out << "historyUndoCardCount=" << cardsAfterUndo << "\n";
        out << "historyRedoCardCount=" << cardsAfterRedo << "\n";
        out << "historyFinalUndoCardCount=" << cardsAfterFinalUndo << "\n";
        out << "historyRedoCountAfterUndo=" << redoCountAfterUndo << "\n";
        out << "gestureHistoryPatchCards=" << gestureHistoryPatchCards << "\n";
        out << "gestureUndoRestored=" << (gestureUndoRestored ? "true" : "false") << "\n";
        out << "gestureRedoRestored=" << (gestureRedoRestored ? "true" : "false") << "\n";
        out << "historyPatchRestores="
            << (cardsAfterUndo == cardsBeforeHistory
                        && cardsAfterRedo == cardsBeforeHistory + 1
                        && cardsAfterFinalUndo == cardsBeforeHistory
                    ? "true"
                    : "false")
            << "\n";
        out << "linkGraphConsistent=" << (linkGraphConsistent ? "true" : "false") << "\n";
        out << "thumbnailVisibleOnly="
            << (imageDecodesVisible == imageDecodesAfterScroll ? "true" : "false") << "\n";
        out << "panSnapshotFrame=" << panSnapshotFramePath << "\n";
        out << "panSnapshotFullFrame=" << panSnapshotFullPath << "\n";
        out << "fitPanBurst8Updates=" << fitPanBurst.updates << "\n";
        out << "fitPanBurst8Ms=" << QString::number(fitPanBurst.micros / 1000.0, 'f', 2) << "\n";
        out << "fitPanBurst8PaintMs="
            << QString::number(fitPanBurst.paintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitPanBurst8MaxPaintMs="
            << QString::number(fitPanBurst.maxPaintMicros / 1000.0, 'f', 2) << "\n";
        out << "fitPanBurst8BuildMs="
            << QString::number(fitPanBurst.snapshotBuildMicros / 1000.0, 'f', 2) << "\n";
        out << "fitPanBurst8MaxBuildMs="
            << QString::number(fitPanBurst.maxSnapshotBuildMicros / 1000.0, 'f', 2) << "\n";
        out << "fitPanBurst8SnapshotBuilds=" << fitPanBurst.snapshotBuilds << "\n";
        out << "fitPanBurst8SnapshotPaints=" << fitPanBurst.snapshotPaints << "\n";
        out << "screenshot=" << pngPath << "\n";
    }
    if (!pngPath.isEmpty()) {
        grab().save(pngPath);
    }
    // 探针夹具留在内存里，不把 500 卡写回板文件。
    m_loaded = false;
}


void BoardProbes::debugSkipPlaybackForMediaProbe()
{
    m_debugSkipPlayback = true;
}


void BoardProbes::debugRunBoardMediaProbe(const QString &reportPath, const QString &pngPath,
                                          qint64 openMs, quint64 baselinePrivateBytes,
                                          quint64 baselineWsBytes)
{
    if (m_view == nullptr || m_scene == nullptr || m_context.playback == nullptr) {
        return;
    }
    auto *lines = new QStringList;
    lines->append(QStringLiteral("phase=entered qtDecodes=%1")
                      .arg(video_thumbs::qtDecoderCallCount()));
    writeProbeReport(reportPath, *lines);
    auto *gate = m_context.decodeGate.get();
    if (gate != nullptr) {
        gate->resetStats();
    }
    if (m_mediaCacheLease != nullptr) {
        m_mediaCacheLease->videos.resetStats();
    }

    quint64 peakPrivate = 0;
    const auto notePeak = [&peakPrivate]() {
        const auto snapshot = probes::processMemorySnapshot();
        peakPrivate = std::max(peakPrivate, snapshot.privateBytes);
    };
    const auto pump = [&notePeak](int milliseconds) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < milliseconds) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
            notePeak();
        }
    };
    const auto rectText = [](const QRect &rect) {
        return QStringLiteral("%1,%2 %3x%4")
            .arg(rect.x())
            .arg(rect.y())
            .arg(rect.width())
            .arg(rect.height());
    };
    const auto phase = [this, lines, gate, &rectText, reportPath](const QString &name, const QString &extra = {}) {
        const auto memory = probes::processMemorySnapshot();
        const int requested = m_mediaCacheLease != nullptr
                                  ? m_mediaCacheLease->videos.requestedCount()
                                  : 0;
        const int decoded = m_mediaCacheLease != nullptr
                                ? m_mediaCacheLease->videos.decodedCount()
                                : 0;
        const QRect hostRect = overlay() != nullptr ? overlay()->hostRect() : QRect();
        const QRect controlRect =
            overlay() != nullptr ? overlay()->controlRect() : QRect();
        QString line = QStringLiteral(
                           "phase=%1 privateMB=%2 wsMB=%3 thumbsRequested=%4 thumbsDecoded=%5 "
                           "gateWaits=%6 gateWaitMs=%7 hostVisible=%8 hostRect=%9 controlRect=%10 "
                           "zoom=%11 qtDecodes=%12")
                           .arg(name)
                           .arg(double(memory.privateBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                           .arg(double(memory.workingSetBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                           .arg(requested)
                           .arg(decoded)
                           .arg(gate != nullptr ? gate->waitCount() : 0)
                           .arg(gate != nullptr ? gate->waitMillis() : 0.0, 0, 'f', 1)
                           .arg(overlay() != nullptr && overlay()->hostVisible() ? 1 : 0)
                           .arg(rectText(hostRect))
                           .arg(rectText(controlRect))
                           .arg(m_view->transform().m11(), 0, 'f', 2)
                           // 生产路径必须一直是 0（08 修订）：Shell 失败也不会退回 Qt 解码器。
                           .arg(video_thumbs::qtDecoderCallCount());
        if (!extra.isEmpty()) {
            line += QLatin1Char(' ') + extra;
        }
        lines->append(line);
        // 每拍都落一次盘：探针万一卡住，报告里能看出卡在哪一拍（不是空文件）。
        writeProbeReport(reportPath, *lines);
    };

    const int videoCards = [this]() {
        int count = 0;
        for (const BoardCard &card : m_document.cards) {
            if (card.kind == BoardCardKind::Attachment
                && card.sourceKind == AttachmentKind::kVideo) {
                ++count;
            }
        }
        return count;
    }();
    lines->append(QStringLiteral(
                      "phase=baseline privateMB=%1 wsMB=%2 thumbsRequested=0 thumbsDecoded=0 "
                      "gateWaits=0 gateWaitMs=0.0 hostVisible=0 hostRect=0,0 0x0 "
                      "controlRect=0,0 0x0 zoom=0.00 qtDecodes=0")
                      .arg(double(baselinePrivateBytes) / (1024.0 * 1024.0), 0, 'f', 1)
                      .arg(double(baselineWsBytes) / (1024.0 * 1024.0), 0, 'f', 1));
    lines->append(QStringLiteral("videoCards=%1 openMs=%2").arg(videoCards).arg(openMs));

    pump(120);
    phase(QStringLiteral("open"), QStringLiteral("openMs=%1").arg(openMs));

    // ---- 25% 全览：低于 50% 不该要任何缩略图 ----
    const QRectF bounds = boardContentBounds(m_document.frames, m_document.cards);
    QElapsedTimer fitTimer;
    fitTimer.start();
    m_view->fitToContent(bounds);
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    pump(120);
    phase(QStringLiteral("fit25"),
          QStringLiteral("fitMs=%1").arg(fitTimer.elapsed()));
    const int requestedAt25 = m_mediaCacheLease != nullptr
                                  ? m_mediaCacheLease->videos.requestedCount()
                                  : 0;
    m_view->viewport()->repaint();
    pump(200);
    phase(QStringLiteral("fit25repaint"),
          QStringLiteral("requestedAt25=%1").arg(requestedAt25));

    // ---- 100%：一屏一屏看 ----
    QElapsedTimer toFullTimer;
    toFullTimer.start();
    m_view->resetTransform();
    if (BoardCardItem *first = m_scene->cardItems().value(0)) {
        m_view->centerOn(first->sceneBoundingRect().center());
    }
    QCoreApplication::processEvents();
    m_view->viewport()->repaint();
    const qint64 toFullMs = toFullTimer.elapsed();
    QElapsedTimer firstThumbTimer;
    firstThumbTimer.start();
    qint64 firstThumbMs = -1;
    const auto waitThumbs = [this, &notePeak, &pump](int limitMs) {
        QElapsedTimer timer;
        timer.start();
        while (m_mediaCacheLease != nullptr && m_mediaCacheLease->videos.busy()
               && timer.elapsed() < limitMs) {
            pump(30);
        }
        notePeak();
        return timer.elapsed();
    };
    const int decodedBeforeFull = m_mediaCacheLease != nullptr
                                      ? m_mediaCacheLease->videos.decodedCount()
                                      : 0;
    waitThumbs(8000);
    if (m_mediaCacheLease != nullptr
        && m_mediaCacheLease->videos.decodedCount() > decodedBeforeFull) {
        firstThumbMs = firstThumbTimer.elapsed();
    }
    phase(QStringLiteral("fit100"),
          QStringLiteral("to100Ms=%1 firstThumbMs=%2").arg(toFullMs).arg(firstThumbMs));

    // 逐卡可见：每一张都真的搬到视口中央、逼一次绘制。同步的那一下（搬 + 重绘）与
    // 异步等帧分开量：`maxCardMoveMs` 对应"翻板 ≈300ms"，等帧是抽帧线程的账。
    qint64 slowestCardMoveMs = 0;
    qint64 slowestCardWaitMs = 0;
    qint64 maxCardWaitMs = 0;
    QString slowestCard;
    QHash<QString, QString> cardFields;
    const auto recordCard = [&cardFields](BoardCardItem *item) {
        if (item == nullptr) {
            return;
        }
        cardFields.insert(item->id(),
                          QStringLiteral("requested=%1 decoded=%2 skipReason=%3 firstFrameMs=%4")
                              .arg(item->debugThumbnailRequested() ? 1 : 0)
                              .arg(item->debugThumbnailDecoded() ? 1 : 0)
                              .arg(item->debugVideoSkipReason())
                              .arg(item->debugThumbnailFirstFrameMs()));
    };
    for (const BoardCard &card : std::as_const(m_document.cards)) {
        BoardCardItem *item = m_scene->cardItem(card.id);
        if (item == nullptr) {
            continue;
        }
        // 抽帧入口只在"板窗是活动窗"时请求（05 的产品行为）：夹具窗口被控制台抢焦点，
        // 会漏掉一张。每张都重新要一次活动态，让 20 张的计数稳定。
        raise();
        activateWindow();
        QElapsedTimer cardTimer;
        cardTimer.start();
        m_view->centerOn(item->sceneBoundingRect().center());
        QCoreApplication::processEvents();
        m_view->viewport()->repaint();
        QCoreApplication::processEvents();
        const qint64 moveMs = cardTimer.elapsed();
        if (moveMs > slowestCardMoveMs) {
            slowestCardMoveMs = moveMs;
            slowestCard = card.id;
        }
        const qint64 waitMs = waitThumbs(8000);
        maxCardWaitMs = std::max(maxCardWaitMs, waitMs);
        if (waitMs > slowestCardWaitMs) {
            slowestCardWaitMs = waitMs;
        }
        recordCard(item);
    }
    phase(QStringLiteral("eachCard"),
          QStringLiteral("maxCardMoveMs=%1 maxCardWaitMs=%2 slowestCard=%3")
              .arg(slowestCardMoveMs)
              .arg(maxCardWaitMs)
              .arg(slowestCard));

    // ---- 候选 01：一拍装配成本（不播放，直接把一拍走 100 次）----
    // 旧路径 = 一次信号里 facts 重建 3 遍；新路径 = 文档变化才重建、每拍只重算走带/卡面。
    // 同进程 A/B；生产路径不受影响（计时的开关默认关）。
    int mediaCardCount = 0;
    for (const BoardCard &card : std::as_const(m_document.cards)) {
        const BoardMediaRole role = boardMediaRoleOf(card);
        if (role == BoardMediaRole::Video || role == BoardMediaRole::Voice) {
            ++mediaCardCount;
        }
    }
    const int syncSamples = 100;
    qint64 refreshTotalUs = 0;
    qint64 refreshMaxUs = 0;
    qint64 documentTotalUs = 0;
    qint64 documentMaxUs = 0;
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->debugSetSyncTiming(true);
        m_mediaRuntime->debugResetSyncStats();
    }
    QElapsedTimer sampleTimer;
    for (int i = 0; i < syncSamples; ++i) {
        sampleTimer.restart();
        if (m_mediaRuntime != nullptr) {
            m_mediaRuntime->refresh();
        }
        const qint64 refreshMicros = sampleTimer.nsecsElapsed() / 1000;
        refreshTotalUs += refreshMicros;
        refreshMaxUs = qMax(refreshMaxUs, refreshMicros);

        sampleTimer.restart();
        if (m_mediaRuntime != nullptr) {
            m_mediaRuntime->documentChanged(m_document, m_context.dataPath);
        }
        const qint64 documentMicros = sampleTimer.nsecsElapsed() / 1000;
        documentTotalUs += documentMicros;
        documentMaxUs = qMax(documentMaxUs, documentMicros);
    }
    BoardMediaRuntime::SyncStats syncStats;
    if (m_mediaRuntime != nullptr) {
        syncStats = m_mediaRuntime->debugSyncStats();
        m_mediaRuntime->debugSetSyncTiming(false);
    }
    const double syncAvgUs =
        syncStats.count > 0 ? double(syncStats.totalMicros) / syncStats.count : 0.0;
    const double refreshAvgUs = double(refreshTotalUs) / syncSamples;
    const double threeSyncAvgUs =
        3.0 * syncAvgUs + qMax(0.0, refreshAvgUs - syncAvgUs);
    const double threeSyncMaxUs =
        3.0 * double(syncStats.maxMicros) + qMax<qint64>(0, refreshMaxUs - syncStats.maxMicros);
    phase(QStringLiteral("syncCost"),
          QStringLiteral("samples=%1 cards=%2 mediaCards=%3 newSyncsPerTick=1 "
                         "threeSyncsPerTick=3 syncAvgUs=%4 syncMaxUs=%5 "
                         "refreshAvgUs=%6 refreshMaxUs=%7 documentAvgUs=%8 documentMaxUs=%9 "
                         "threeSyncAvgUs=%10 threeSyncMaxUs=%11")
              .arg(syncSamples)
              .arg(m_document.cards.size())
              .arg(mediaCardCount)
              .arg(syncAvgUs, 0, 'f', 2)
              .arg(syncStats.maxMicros)
              .arg(refreshAvgUs, 0, 'f', 2)
              .arg(refreshMaxUs)
              .arg(double(documentTotalUs) / syncSamples, 0, 'f', 2)
              .arg(documentMaxUs)
              .arg(threeSyncAvgUs, 0, 'f', 2)
              .arg(threeSyncMaxUs, 0, 'f', 2));

    // ---- 播放：挑 30 秒那个 1080p ----
    QString playCardId;
    QString playPath;
    for (const BoardCard &card : std::as_const(m_document.cards)) {
        const QString path = boardMediaAbsolutePath(card, m_context.dataPath);
        if (!path.isEmpty() && QFileInfo(path).fileName() == QStringLiteral("board-1080p-30s.mp4")) {
            playCardId = card.id;
            playPath = path;
            break;
        }
    }
    if (playCardId.isEmpty()) {
        for (const BoardCard &card : std::as_const(m_document.cards)) {
            const QString path = boardMediaAbsolutePath(card, m_context.dataPath);
            if (!path.isEmpty()) {
                playCardId = card.id;
                playPath = path;
                break;
            }
        }
    }
    int firstFrameMs = -1;
    bool sawFrame = false;
    qint64 playedMs = 0;
    int decodedAtPlayStart = 0;
    int requestedAtPlayStart = 0;
    // 播放期间那条"名额探针"请求的 token：停播前撤掉它。否则名额一放，它立刻在停播前
    // 开始解码，把这一次解码的时间/内存记进 `afterStop`（票 10 量到的 +124.8 就是这么来的）。
    // 名额判定已经在 `playGate` 那一拍读过了，不需要让它真的解完。
    quint64 gateProbeToken = 0;
    if (!playCardId.isEmpty() && !m_debugSkipPlayback) {
        if (BoardCardItem *item = m_scene->cardItem(playCardId)) {
            m_view->centerOn(item->sceneBoundingRect().center());
        }
        m_view->resetTransform();
        raise();
        activateWindow();
        QCoreApplication::processEvents();
        m_view->viewport()->repaint();
        pump(150);

        QVideoSink *sink = overlay() != nullptr ? overlay()->videoSink() : nullptr;
        QMetaObject::Connection frameConnection;
        QElapsedTimer playTimer;
        playTimer.start();
        if (sink != nullptr) {
            frameConnection = QObject::connect(
                sink, &QVideoSink::videoFrameChanged, this,
                [&sawFrame, &firstFrameMs, &playTimer](const QVideoFrame &frame) {
                    if (!sawFrame && frame.isValid()) {
                        sawFrame = true;
                        firstFrameMs = int(playTimer.elapsed());
                    }
                });
        }
        decodedAtPlayStart = m_mediaCacheLease != nullptr
                                 ? m_mediaCacheLease->videos.decodedCount()
                                 : 0;
        requestedAtPlayStart = m_mediaCacheLease != nullptr
                                   ? m_mediaCacheLease->videos.requestedCount()
                                   : 0;
        toggleBoardMedia(playCardId);

        // 首帧最多等 3 秒；同时等宿主真的可见（缩放 / 最上层 / 活动窗）。
        QElapsedTimer visibleTimer;
        visibleTimer.start();
        while (visibleTimer.elapsed() < 3000
               && !(sawFrame && overlay() != nullptr && overlay()->hostVisible())) {
            pump(20);
        }
        const int startToVisibleMs = int(visibleTimer.elapsed());
        if (!pngPath.isEmpty()) {
            grab().save(pngPath);
        }

        // 播放期间再要一张没请求过的帧：它应当在名额上等（gateWaits>0），而不是与播放叠加。
        // 直接问抽帧备忘（不改板、不建卡）：这就是"另一个渲染点要帧"的同一条路。
        // 必须**在 30 秒放完之前**做：这段夹具正好 30 秒，放完就自然停了，名额也放了。
        const QString mediaDir = QFileInfo(playPath).absolutePath();
        const QString extraPath = QDir(mediaDir).filePath(QStringLiteral("sample-720p.mp4"));
        const int waitsBeforeGate = gate != nullptr ? gate->waitCount() : 0;
        int gateProbeRequested = 0;
        if (QFileInfo::exists(extraPath)
            && m_context.playback->state() == media_playback::MediaPlaybackState::Playing
            && m_mediaCacheLease != nullptr) {
            gateProbeRequested = 1;
            gateProbeToken =
                m_mediaCacheLease->videos.request(extraPath,
                                                  [](const video_thumbs::VideoThumbnail &) {});
            pump(800);
        }
        phase(QStringLiteral("playGate"),
              QStringLiteral("gateProbeRequested=%1 gateWaitsDelta=%2 decodedDuringPlay=%3 path=%4")
                  .arg(gateProbeRequested)
                  .arg((gate != nullptr ? gate->waitCount() : 0) - waitsBeforeGate)
                  .arg((m_mediaCacheLease != nullptr
                            ? m_mediaCacheLease->videos.decodedCount()
                            : 0)
                       - decodedAtPlayStart)
                  .arg(gateProbeRequested ? extraPath : QString()));

        // 稳态：位置 tick 只该更新控制条读数，不该每拍 show/raise 原生窗口。
        if (overlay() != nullptr) {
            overlay()->debugResetNativeOpCount();
        }
        QElapsedTimer steadyTimer;
        steadyTimer.start();
        while (steadyTimer.elapsed() < 1000
               && m_context.playback->state()
                      == media_playback::MediaPlaybackState::Playing) {
            pump(100);
        }
        phase(QStringLiteral("steady"),
              QStringLiteral("nativeOps=%1")
                  .arg(overlay() != nullptr ? overlay()->debugNativeOpCount() : -1));

        // 30 秒那一段：放满（或放完就停），期间只采内存。
        QElapsedTimer playingTimer;
        playingTimer.start();
        while (playingTimer.elapsed() < 30000
               && m_context.playback->state()
                      == media_playback::MediaPlaybackState::Playing) {
            pump(100);
        }
        playedMs = playingTimer.elapsed();
        if (frameConnection) {
            QObject::disconnect(frameConnection);
        }
        phase(QStringLiteral("play"),
              QStringLiteral("firstFrameMs=%1 startToVisibleMs=%2 playedMs=%3 "
                             "decodedDuringPlay=%4 requestedDuringPlay=%5")
                  .arg(firstFrameMs)
                  .arg(startToVisibleMs)
                  .arg(playedMs)
                  .arg((m_mediaCacheLease != nullptr
                            ? m_mediaCacheLease->videos.decodedCount()
                            : 0)
                       - decodedAtPlayStart)
                  .arg((m_mediaCacheLease != nullptr
                            ? m_mediaCacheLease->videos.requestedCount()
                            : 0)
                       - requestedAtPlayStart));
    } else {
        lines->append(QStringLiteral("phase=play skipped=%1")
                          .arg(m_debugSkipPlayback ? QStringLiteral("byProbe")
                                                   : QStringLiteral("noVideoCard")));
    }

    // ---- 停播 ----
    QElapsedTimer stopTimer;
    stopTimer.start();
    // 先撤掉播放期间那条名额探针请求：它还没开始，停播后不该再解一帧（`afterStop` 只该
    // 反映"停播把解码器还回去了"这件事）。
    if (gateProbeToken != 0 && m_mediaCacheLease != nullptr) {
        m_mediaCacheLease->videos.cancel(gateProbeToken);
        gateProbeToken = 0;
    }
    stopBoardVideo();
    pump(300);
    phase(QStringLiteral("afterStop"),
          QStringLiteral("stopMs=%1 sourceCleared=%2")
              .arg(stopTimer.elapsed())
              .arg(m_context.playback->sourceCleared() ? 1 : 0));
    // 名额一放，播放期间没解的那一张会接着解完；关板前让它收尾（不把它的时间算进停播）。
    if (m_mediaCacheLease != nullptr) {
        QElapsedTimer drain;
        drain.start();
        while (m_mediaCacheLease->videos.busy() && drain.elapsed() < 5000) {
            pump(50);
        }
    }

    // 逐卡结论：K 应当是 requested=1 decoded=0 skipReason=overPixels。
    int index = 0;
    for (const BoardCard &card : std::as_const(m_document.cards)) {
        if (card.kind != BoardCardKind::Attachment
            || card.sourceKind != AttachmentKind::kVideo) {
            continue;
        }
        const QString path = boardMediaAbsolutePath(card, m_context.dataPath);
        const QString fields = cardFields.value(card.id);
        lines->append(QStringLiteral("card[%1] %2 file=%3 path=%4")
                          .arg(index++)
                          .arg(fields)
                          .arg(QFileInfo(path).fileName())
                          .arg(path));
    }
    lines->append(QStringLiteral("peakPrivateMB=%1")
                      .arg(double(peakPrivate) / (1024.0 * 1024.0), 0, 'f', 1));

    // `close()` 只把删除排进队列；这里用**用户关窗的同一路径**（标题栏 ✕ → WM_CLOSE），
    // 而不是从 Qt 定时器回调里直接 `close()`——后者在视频解码器收尾时会重入，把板窗析构
    // 卡在事件派发里（探针实测；真窗口的 WM_CLOSE 路径不会）。
    phase(QStringLiteral("beforeClose"));
    ::PostMessageW(reinterpret_cast<HWND>(winId()), WM_CLOSE, 0, 0);
    lines->append(QStringLiteral("phase=closePosted qtDecodes=%1")
                      .arg(video_thumbs::qtDecoderCallCount()));
    writeProbeReport(reportPath, *lines);
}
void BoardProbes::debugCreateNote(const QString &text, const QPointF &scenePos)
{
    if (!m_loaded) {
        return;
    }
    pushUndo();
    BoardCard card;
    card.id = newBoardId(QStringLiteral("card"));
    card.kind = BoardCardKind::Note;
    card.role = BoardCardRole::Note;
    card.text = text;
    card.rect = QRectF(scenePos.x() - 110.0, scenePos.y() - 30.0, 220.0, 80.0);
    const BoardEditResult result = boardAddCard(m_document, card);
    if (result.changed()) {
        m_history.push(result.patch);
    }
    applyBoardEdit(result);
    scheduleSave();
}


void BoardProbes::debugEditFirstNote()
{
    for (BoardCardItem *item : m_scene->cardItems()) {
        if (item->card().kind == BoardCardKind::Note) {
            item->beginEditing();
            return;
        }
    }
}


void BoardProbes::debugCommitFirstNote(const QString &text)
{
    for (BoardCardItem *item : m_scene->cardItems()) {
        if (item->card().kind == BoardCardKind::Note) {
            item->debugCommitEditing(text);
            return;
        }
    }
}


void BoardProbes::debugAddFirstSources()
{
    if (m_entries.isEmpty() && m_goalRows.isEmpty()) {
        refreshFromSources();
    }
    if (!m_entries.isEmpty()) {
        BoardSourceRef ref;
        ref.kind = BoardCardKind::Entry;
        ref.goalId = m_goalId;
        ref.entryId = m_entries.first().id;
        addSourceAt(ref, QPointF(190, 300));
    }
    for (const TimelineEntrySnapshot &entry : m_entries) {
        if (entry.attachments.isEmpty()) {
            continue;
        }
        BoardSourceRef ref;
        ref.kind = BoardCardKind::Attachment;
        ref.goalId = m_goalId;
        ref.path = entry.attachments.first().path;
        ref.sourceKind = entry.attachments.first().kind;
        addSourceAt(ref, QPointF(190, 560));
        break;
    }
    const QVector<GoalRow> children = boardDirectChildGoals(m_goalRows, m_goalId);
    if (!children.isEmpty()) {
        BoardSourceRef ref;
        ref.kind = BoardCardKind::Goal;
        ref.goalId = children.first().id;
        addSourceAt(ref, QPointF(520, 560));
    }
}


void BoardProbes::debugSelectSourceTab(int tab)
{
    if (m_rail != nullptr) {
        m_rail->setActiveTab(tab);
    }
}


int BoardProbes::debugSourceRowCount() const
{
    return m_rail != nullptr ? m_rail->visibleRowCount() : 0;
}


void BoardProbes::debugBuildPhase4()
{
    if (!m_loaded) {
        return;
    }
    if (!m_document.links.isEmpty()) {
        return;
    }
    const auto addNote = [this](const QString &text, BoardCardRole role, const QRectF &rect,
                                const QString &frameId) {
        BoardCard card;
        card.id = newBoardId(QStringLiteral("card"));
        card.kind = BoardCardKind::Note;
        card.role = role;
        card.text = text;
        card.rect = rect;
        card.frameId = frameId;
        m_document.cards.append(card);
        return card.id;
    };
    const QString support = addNote(QStringLiteral("5 条证据：3 条支持，2 条反驳"),
                                    BoardCardRole::Note, QRectF(388, 430, 264, 70),
                                    QStringLiteral("frame-why"));
    const QString refute = addNote(QStringLiteral("反例：同岗也有人拿到 offer"),
                                   BoardCardRole::Note, QRectF(64, 300, 264, 70),
                                   QStringLiteral("frame-fact"));
    const QString hypothesis = addNote(QStringLiteral("方向不对：投的都是同类岗"),
                                       BoardCardRole::Hypothesis, QRectF(388, 305, 264, 80),
                                       QStringLiteral("frame-why"));
    const QString conclusion = addNote(QStringLiteral("先补作品集，再投 5 万"),
                                       BoardCardRole::Conclusion, QRectF(720, 205, 264, 80),
                                       QStringLiteral("frame-so"));
    const QString action = addNote(QStringLiteral("本周整理 3 个项目故事"),
                                   BoardCardRole::Action, QRectF(720, 545, 264, 70),
                                   QStringLiteral("frame-next"));

    const auto addLink = [this](const QString &from, const QString &to, BoardLinkKind kind) {
        BoardLink link;
        link.id = newBoardId(QStringLiteral("link"));
        link.from = from;
        link.to = to;
        link.kind = kind;
        m_document.links.append(link);
    };
    addLink(support, hypothesis, BoardLinkKind::Supports);
    addLink(refute, hypothesis, BoardLinkKind::Refutes);
    addLink(hypothesis, conclusion, BoardLinkKind::Supports);
    addLink(conclusion, action, BoardLinkKind::Causes);

    rebuildScene();
    if (BoardCardItem *item = m_scene->cardItem(conclusion)) {
        m_scene->clearSelection();
        item->setSelected(true);
    }
    scheduleSave();
}


void BoardProbes::debugSelectFirstFrame()
{
    if (m_scene == nullptr || m_document.frames.isEmpty()) {
        return;
    }
    const BoardFrame &frame = m_document.frames.first();
    BoardFrameItem *item = m_scene->frameItem(frame.id);
    if (item == nullptr) {
        return;
    }
    m_scene->clearSelection();
    item->setSelected(true);
    if (m_view != nullptr) {
        m_view->centerOn(item->scenePos() + item->boundingRect().center());
    }
}


void BoardProbes::debugExpandInspectorGroup(int role)
{
    if (m_inspector != nullptr && role >= 0
        && role <= static_cast<int>(BoardCardRole::Action)) {
        m_inspector->expandGroup(static_cast<BoardCardRole>(role));
    }
}


void BoardProbes::debugSetSearch(const QString &text)
{
    if (m_searchEdit != nullptr) {
        m_searchEdit->setText(text);
    }
}


void BoardProbes::debugSetFocusOnly(bool enabled)
{
    // 旧开关的语义保留：结论 + 行动；新菜单里等价于同时勾选这两类。
    m_window.setRoleFilter(enabled
                               ? (boardRoleBit(BoardCardRole::Conclusion)
                                  | boardRoleBit(BoardCardRole::Action))
                               : 0);
}


void BoardProbes::debugWriteBackFirstOutcomes()
{
    for (const BoardCard &card : m_document.cards) {
        if (card.role == BoardCardRole::Conclusion) {
            writeBackCard(card.id, BoardWriteBackKind::Decision, false);
            break;
        }
    }
    for (const BoardCard &card : m_document.cards) {
        if (card.role == BoardCardRole::Action) {
            writeBackCard(card.id, BoardWriteBackKind::SubGoal, false);
            break;
        }
    }
}


void BoardProbes::debugSwitchDataPath(const QString &path)
{
    if (!path.isEmpty()) {
        m_context.applyDataPath(path, AppContext::DataPathPersistence::ContextOnly);
    }
}


QString BoardProbes::debugVideoOverlayFields() const
{
    if (overlay() == nullptr) {
        return QStringLiteral("hostVisible=0 active=0 hiddenReason=inactive hostRect=0,0 0x0 "
                              "controlRect=0,0 0x0");
    }
    return overlay()->probeFields();
}


QString BoardProbes::debugBoardMediaState() const
{
    const auto *playback = m_context.playback;
    QString state = QStringLiteral("playing=%1 card=%2 modelState=%3 sourceCleared=%4 currentId=%5")
                        .arg(playback != nullptr
                                     && playback->state() == media_playback::MediaPlaybackState::Playing
                                 ? 1
                                 : 0)
                        .arg(activeCardId().isEmpty() ? QStringLiteral("<none>") : activeCardId())
                        .arg(playback != nullptr
                                 ? QLatin1String(media_playback::stateName(playback->state()))
                                 : QLatin1String("noBackend"))
                        .arg(playback != nullptr && playback->sourceCleared() ? 1 : 0)
                        .arg(playback == nullptr || playback->currentId().isEmpty()
                                 ? QStringLiteral("<none>")
                                 : playback->currentId());
    return state + QLatin1Char(' ') + debugVideoOverlayFields();
}


void BoardProbes::debugDeletePlayingCard()
{
    if (!activeCardId().isEmpty()) {
        deleteCardById(activeCardId());
    }
}


void BoardProbes::debugUndo()
{
    undo();
}


void BoardProbes::debugStopPlaybackIfOwner()
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->shutdown();
    }
    refreshBoardMedia();
}


void BoardProbes::debugPlayFirstVideo()
{
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVideo) {
            toggleBoardMedia(card.id);
            return;
        }
    }
}


void BoardProbes::debugSwitchFirstTwoVideos(const QString &reportPath)
{
    QVector<QString> videos;
    for (const BoardCard &card : std::as_const(m_document.cards)) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVideo) {
            videos.append(card.id);
        }
    }
    if (videos.size() < 2) {
        return;
    }
    const auto pump = [](int ms) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
    };
    const auto centerOnCard = [this](const QString &id) {
        if (BoardCardItem *item = m_scene != nullptr ? m_scene->cardItem(id) : nullptr) {
            m_view->resetTransform();
            m_view->centerOn(item->sceneBoundingRect().center());
            QCoreApplication::processEvents();
            m_view->viewport()->repaint();
        }
    };

    // 第一张：真的放到出帧为止；第二张接管同一个播放器后，第一张应当留下最后那一帧。
    centerOnCard(videos.at(0));
    toggleBoardMedia(videos.at(0));
    pump(1800);

    centerOnCard(videos.at(1));
    toggleBoardMedia(videos.at(1));
    pump(700);

    // 截图回到第一张：画面上应当是它停住的那一帧（时间/进度也停在切走的位置）。
    centerOnCard(videos.at(0));
    pump(200);

    if (!reportPath.isEmpty()) {
        BoardCardItem *first =
            m_scene != nullptr ? m_scene->cardItem(videos.at(0)) : nullptr;
        BoardCardItem *second =
            m_scene != nullptr ? m_scene->cardItem(videos.at(1)) : nullptr;
        QStringList lines;
        lines << QStringLiteral("videos=%1 first=%2 second=%3")
                     .arg(videos.size())
                     .arg(videos.at(0), videos.at(1));
        lines << QStringLiteral("firstPoster=%1 firstPositionMs=%2 firstActive=%3")
                     .arg(first != nullptr && first->hasLastVideoFrame() ? 1 : 0)
                     .arg(first != nullptr ? first->debugVideoPositionMs() : -1)
                     .arg(activeCardId() == videos.at(0) ? 1 : 0);
        lines << QStringLiteral("secondPoster=%1 secondPositionMs=%2")
                     .arg(second != nullptr && second->hasLastVideoFrame() ? 1 : 0)
                     .arg(second != nullptr ? second->debugVideoPositionMs() : -1);
        lines << QStringLiteral("active=%1 overlay=%2")
                     .arg(activeCardId(),
                          overlay() != nullptr ? overlay()->probeFields() : QString());
        writeProbeReport(reportPath, lines);
    }
}


void BoardProbes::debugPlayFirstVoice()
{
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVoice) {
            if (m_view != nullptr && m_scene != nullptr) {
                if (BoardCardItem *item = m_scene->cardItem(card.id)) {
                    m_view->centerOn(item->sceneBoundingRect().center());
                    QCoreApplication::processEvents();
                }
            }
            toggleBoardMedia(card.id);
            return;
        }
    }
}


void BoardProbes::debugRunBoardVoiceProbe(const QString &reportPath, const QString &pngPath)
{
    QString cardId;
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVoice) {
            cardId = card.id;
            break;
        }
    }
    QStringList lines;
    lines << QStringLiteral("voiceCards=%1 cardId=%2")
                 .arg(cardId.isEmpty() ? 0 : 1)
                 .arg(cardId);
    if (cardId.isEmpty()) {
        writeProbeReport(reportPath, lines);
        return;
    }
    if (BoardCardItem *item = m_scene != nullptr ? m_scene->cardItem(cardId) : nullptr) {
        if (m_view != nullptr) {
            m_view->resetTransform();
            m_view->centerOn(item->sceneBoundingRect().center());
            QCoreApplication::processEvents();
            m_view->viewport()->repaint();
        }
    }
    toggleBoardMedia(cardId);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 1500) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    const media_playback::MediaPlaybackModel model =
        m_context.playback != nullptr ? m_context.playback->snapshot()
                                      : media_playback::MediaPlaybackModel{};
    BoardCardItem *item = m_scene != nullptr ? m_scene->cardItem(cardId) : nullptr;
    lines << QStringLiteral("playing=%1")
                 .arg(model.state == media_playback::MediaPlaybackState::Playing ? 1 : 0);
    lines << QStringLiteral("positionMs=%1").arg(model.position);
    lines << QStringLiteral("durationMs=%1").arg(model.duration);
    lines << QStringLiteral("voiceRow=%1").arg(item != nullptr && item->hasVoicePlayer() ? 1 : 0);
    lines << QStringLiteral("voicePlaying=%1").arg(item != nullptr && item->voicePlaying() ? 1 : 0);
    lines << QStringLiteral("cardId=%1").arg(cardId);

    // 内联播放条的拖动：走与用户按下 → 移动 → 松手同一条 item 事件路径。
    // 并且经过 BoardScene → BoardWindow::seekBoardMedia → MediaPlayback::seek
    // 那条真实接线。报告核对"请求的毫秒数"与"模型最终位置"是否对得上。
    if (item != nullptr && item->hasVoicePlayer() && m_scene != nullptr
        && model.state != media_playback::MediaPlaybackState::NoMedia) {
        const QRectF progress = item->voiceProgressRect();
        if (progress.width() > 0.0) {
            const QPointF startLocal(progress.left() + progress.width() * 0.2,
                                     progress.center().y());
            const QPointF endLocal(progress.left() + progress.width() * 0.75,
                                   progress.center().y());
            const qint64 expected =
                model.duration > 0 ? qint64(qRound(0.75 * qreal(model.duration))) : -1;
            qint64 requested = -1;
            const QMetaObject::Connection seekConnection = QObject::connect(
                item, &BoardCardItem::voiceSeekRequested, item,
                [&requested](const QString &, qint64 positionMs) { requested = positionMs; });

            const auto sendMouse = [&](QEvent::Type type, const QPointF &local,
                                       Qt::MouseButtons buttons) {
                QGraphicsSceneMouseEvent event(type);
                event.setPos(local);
                event.setScenePos(item->mapToScene(local));
                event.setButton(Qt::LeftButton);
                event.setButtons(buttons);
                m_scene->sendEvent(item, &event);
            };
            sendMouse(QEvent::GraphicsSceneMousePress, startLocal, Qt::LeftButton);
            sendMouse(QEvent::GraphicsSceneMouseMove, endLocal, Qt::LeftButton);
            sendMouse(QEvent::GraphicsSceneMouseRelease, endLocal, Qt::NoButton);
            QObject::disconnect(seekConnection);
            for (int waited = 0; waited < 400; waited += 20) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                QThread::msleep(2);
            }
            const media_playback::MediaPlaybackModel after =
                m_context.playback != nullptr ? m_context.playback->snapshot()
                                              : media_playback::MediaPlaybackModel{};
            lines << QStringLiteral("dragRequestedMs=%1").arg(requested);
            lines << QStringLiteral("dragExpectedMs=%1").arg(expected);
            lines << QStringLiteral("positionAfterDragMs=%1").arg(after.position);
            lines << QStringLiteral("voicePositionAfterDragMs=%1")
                         .arg(item->voicePositionMs());
        }
    }

    // 切到另一条媒体（板上有视频时）再回头看语音卡：卡面的进度/时间应当停在续播点，
    // 不是归零。截图前把视口移回语音卡，否则播视频那一下会把视口带走。
    QString otherMediaId;
    for (const BoardCard &card : m_document.cards) {
        if (card.id != cardId && card.kind == BoardCardKind::Attachment
            && (card.sourceKind == AttachmentKind::kVideo
                || card.sourceKind == AttachmentKind::kVoice)) {
            otherMediaId = card.id;
            break;
        }
    }
    if (!otherMediaId.isEmpty() && item != nullptr) {
        toggleBoardMedia(otherMediaId);
        for (int waited = 0; waited < 700; waited += 20) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
        lines << QStringLiteral("voicePositionWhileOtherMedia=%1")
                     .arg(item->voicePositionMs());
        lines << QStringLiteral("voicePlayingWhileOtherMedia=%1")
                     .arg(item->voicePlaying() ? 1 : 0);
        if (m_view != nullptr) {
            m_view->centerOn(item->sceneBoundingRect().center());
            QCoreApplication::processEvents();
            m_view->viewport()->repaint();
        }
    }

    if (!pngPath.isEmpty() && isVisible()) {
        const QPixmap shot = grab();
        shot.save(pngPath);
    }
    writeProbeReport(reportPath, lines);
}


void BoardProbes::debugRunBoardVideoClickProbe(const QString &reportPath, int clicks)
{
    QString cardId;
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVideo) {
            cardId = card.id;
            break;
        }
    }
    QStringList lines;
    lines << QStringLiteral("videoCards=%1 cardId=%2 clicks=%3")
                 .arg(cardId.isEmpty() ? 0 : 1)
                 .arg(cardId)
                 .arg(clicks);
    if (cardId.isEmpty() || overlay() == nullptr) {
        writeProbeReport(reportPath, lines);
        return;
    }
    if (BoardCardItem *item = m_scene != nullptr ? m_scene->cardItem(cardId) : nullptr) {
        if (m_view != nullptr) {
            m_view->resetTransform();
            m_view->centerOn(item->sceneBoundingRect().center());
            QCoreApplication::processEvents();
        }
    }
    toggleBoardMedia(cardId);
    const auto pump = [](int ms) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
    };
    pump(900);
    for (int i = 0; i < clicks; ++i) {
        overlay()->debugClickPlayPause();
        pump(450);
        const media_playback::MediaPlaybackModel model =
            m_context.playback != nullptr ? m_context.playback->snapshot()
                                          : media_playback::MediaPlaybackModel{};
        lines << QStringLiteral("click%1=%2")
                     .arg(i + 1)
                     .arg(model.state == media_playback::MediaPlaybackState::Playing
                              ? QStringLiteral("playing")
                              : QStringLiteral("stopped"));
    }
    writeProbeReport(reportPath, lines);
}


void BoardProbes::debugRunBoardVideoPerfProbe(const QString &reportPath)
{
    QString cardId;
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Attachment
            && card.sourceKind == AttachmentKind::kVideo) {
            cardId = card.id;
            break;
        }
    }
    QStringList lines;
    lines << QStringLiteral("videoCards=%1 cardId=%2")
                 .arg(cardId.isEmpty() ? 0 : 1)
                 .arg(cardId);
    if (cardId.isEmpty() || m_view == nullptr) {
        writeProbeReport(reportPath, lines);
        return;
    }
    const auto pump = [](int ms) {
        QElapsedTimer timer;
        timer.start();
        while (timer.elapsed() < ms) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(2);
        }
    };
    const auto centerOnCard = [this, &cardId]() {
        if (BoardCardItem *item = m_scene != nullptr ? m_scene->cardItem(cardId) : nullptr) {
            m_view->resetTransform();
            m_view->centerOn(item->sceneBoundingRect().center());
            QCoreApplication::processEvents();
        }
    };

    centerOnCard();
    toggleBoardMedia(cardId);
    pump(900);
    lines << QStringLiteral("playingHostVisible=%1")
                 .arg(overlay() != nullptr && overlay()->hostVisible() ? 1 : 0);

    const BoardView::CardDragBurstStats playing =
        m_view->debugCardDragBurst(40, 10, cardId);
    lines << QStringLiteral("playingDragSteps=%1 paintAvgMs=%2 paintMaxMs=%3 "
                            "gestureBuilds=%4 idleBuilds=%5 totalMs=%6")
                 .arg(playing.steps)
                 .arg(QString::number(playing.steps > 0
                                          ? playing.paintMicros / 1000.0 / playing.steps
                                          : 0.0, 'f', 2))
                 .arg(QString::number(playing.maxPaintMicros / 1000.0, 'f', 2))
                 .arg(playing.gestureSnapshotBuilds)
                 .arg(playing.idleSnapshotBuilds)
                 .arg(QString::number(playing.totalMicros / 1000.0, 'f', 2));

    stopBoardVideo();
    pump(250);
    centerOnCard();
    const BoardView::CardDragBurstStats idle =
        m_view->debugCardDragBurst(40, 10, cardId);
    lines << QStringLiteral("idleDragSteps=%1 paintAvgMs=%2 paintMaxMs=%3 "
                            "gestureBuilds=%4 idleBuilds=%5 totalMs=%6")
                 .arg(idle.steps)
                 .arg(QString::number(idle.steps > 0
                                          ? idle.paintMicros / 1000.0 / idle.steps
                                          : 0.0, 'f', 2))
                 .arg(QString::number(idle.maxPaintMicros / 1000.0, 'f', 2))
                 .arg(idle.gestureSnapshotBuilds)
                 .arg(idle.idleSnapshotBuilds)
                 .arg(QString::number(idle.totalMicros / 1000.0, 'f', 2));
    const BoardView::PanBurstStats idlePan = m_view->debugPanBurst(40, true, 10);
    lines << QStringLiteral("idlePanPaintAvgMs=%1 idlePanPaintMaxMs=%2")
                 .arg(QString::number(idlePan.events > 0
                                          ? idlePan.paintMicros / 1000.0 / idlePan.events
                                          : 0.0, 'f', 2))
                 .arg(QString::number(idlePan.maxPaintMicros / 1000.0, 'f', 2));

    // 平移也量一段：视频画面是场景 item，跟着视图走；这里看它会不会把平移帧顶出预算。
    const BoardView::PanBurstStats playingPan = m_view->debugPanBurst(40, true, 10);
    lines << QStringLiteral("playingPanPaintAvgMs=%1 playingPanPaintMaxMs=%2")
                 .arg(QString::number(playingPan.events > 0
                                          ? playingPan.paintMicros / 1000.0 / playingPan.events
                                          : 0.0, 'f', 2))
                 .arg(QString::number(playingPan.maxPaintMicros / 1000.0, 'f', 2));

    const double playingAvg = playing.steps > 0
        ? playing.paintMicros / 1000.0 / playing.steps
        : 0.0;
    const double idleAvg = idle.steps > 0 ? idle.paintMicros / 1000.0 / idle.steps : 0.0;
    lines << QStringLiteral("deltaPaintAvgMs=%1 playingUnder16ms=%2")
                 .arg(QString::number(playingAvg - idleAvg, 'f', 2))
                 .arg(playing.maxPaintMicros < 16000 ? 1 : 0);
    writeProbeReport(reportPath, lines);
}

void BoardProbes::debugHoverFirstVideoProgress(qint64 positionMs)
{
    if (overlay() != nullptr) {
        overlay()->debugHoverProgress(positionMs);
    }
}

void BoardProbes::debugZoomTo100()
{
    if (m_view == nullptr) {
        return;
    }
    m_view->resetTransform();
    QCoreApplication::processEvents();
}






} // namespace probes
} // namespace jiwei
