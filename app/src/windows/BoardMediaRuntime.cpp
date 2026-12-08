#include "windows/BoardMediaRuntime.h"

#include "windows/AttachmentFileFacts.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardMediaVisibility.h"
#include "windows/BoardScene.h"
#include "windows/BoardSource.h"
#include "windows/BoardVideoOverlay.h"
#include "windows/BoardView.h"
#include "windows/MediaCaches.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGraphicsItem>
#include <QTimer>
#include <QWidget>

#include <utility>

namespace jiwei
{

BoardMediaRuntime::BoardMediaRuntime(BoardView &view, BoardScene &scene,
                                     media_playback::MediaPlayback *playback, MediaCaches *media,
                                     QObject *parent)
    : QObject(parent)
    , m_view(view)
    , m_scene(scene)
    , m_playback(playback)
    , m_media(media)
{
    m_overlay = new BoardVideoOverlay(&m_view, m_playback, &m_owner, this);
    m_overlay->setFullscreenHandler([this](const QString &cardId) {
        if (m_fullscreenHandler) {
            m_fullscreenHandler(cardId);
        }
    });
    connect(m_overlay, &BoardVideoOverlay::pictureVisibilityChanged, this,
            &BoardMediaRuntime::applyFaces);
    // 手势中画面让位：拖卡/改大小/拖区域/平移/缩放都算。手势结束后再等 300ms
    // （最后一次输入之后）把画面贴回；拖动中的那几帧因此不付视频层的回读。
    m_pictureResumeTimer = new QTimer(this);
    m_pictureResumeTimer->setSingleShot(true);
    m_pictureResumeTimer->setInterval(300);
    connect(m_pictureResumeTimer, &QTimer::timeout, this,
            &BoardMediaRuntime::resumePictureAfterGesture);
    // 只有**动的就是正在播的这张卡**才让画面让位；拖别的卡不该让视频变成占位。
    // 别的卡如果真的盖到视频中心，`cardsMoved → updateOverlayGeometry` 的 topmost
    // 判定会把它收起来——那是遮挡，不是手势。
    connect(&m_scene, &BoardScene::cardMoveStarted, this, [this](const QString &id) {
        if (!m_activeCardId.isEmpty() && id == m_activeCardId) {
            suspendPictureForGesture(false);
        }
    });
    connect(&m_scene, &BoardScene::cardResizeStarted, this, [this](const QString &id) {
        if (!m_activeCardId.isEmpty() && id == m_activeCardId) {
            suspendPictureForGesture(false);
        }
    });
    connect(&m_scene, &BoardScene::frameMoveStarted, this, [this](const QString &) {
        // 区域拖动会带着区域里的卡一起动：只有视频卡在框里才需要让位。
        for (const BoardCardItem *card : m_scene.frameDragCards()) {
            if (card != nullptr && card->id() == m_activeCardId) {
                suspendPictureForGesture(false);
                break;
            }
        }
    });
    // 区域改大小不移动卡，视频不需要因为这条手势收起。
    connect(&m_scene, &BoardScene::gestureFinished, this,
            [this]() { if (m_pictureResumeTimer != nullptr) m_pictureResumeTimer->start(); });
    // 平移/缩放没有“松手”信号：最后一次 interactionNudged 之后 300ms 贴回。
    connect(&m_view, &BoardView::interactionNudged, this,
            [this]() { suspendPictureForGesture(true); });
    connect(m_overlay, &BoardVideoOverlay::lastFrameCaptured, this,
            [this](const QString &cardId, const QImage &frame, qint64 positionMs) {
                if (BoardCardItem *item = m_scene.cardItem(cardId)) {
                    item->setLastVideoFrame(frame, positionMs);
                }
            });
    if (m_playback != nullptr) {
        connect(m_playback, &media_playback::MediaPlayback::changed, this,
                &BoardMediaRuntime::refresh);
    }
    // 用户意图直接从这里进：卡上的播放键 / 语音进度条 / Space / Esc。
    connect(&m_scene, &BoardScene::cardPlaybackToggleRequested, this,
            &BoardMediaRuntime::toggleCard);
    connect(&m_scene, &BoardScene::cardVoiceSeekRequested, this,
            &BoardMediaRuntime::seekVoice);
    connect(&m_view, &BoardView::playPauseRequested, this, &BoardMediaRuntime::toggleCurrent);
    connect(&m_view, &BoardView::stopPlaybackRequested, this, &BoardMediaRuntime::stop);
    // 画面是原生 QVideoWidget：它不跟场景变换，平移/缩放/视口尺寸变化都要重算落点。
    // 场景 item 时代删掉这条连接（ADR-0122）；换回原生宿主后必须接回来。
    connect(&m_view, &BoardView::viewportChanged, this, [this]() {
        m_geometryDirty = true;
        updateOverlayGeometry();
    });
    // 叠放顺序变了：原生画面不能被别的卡自然盖住，要主动让位。
    connect(&m_scene, &BoardScene::cardsRaised, this,
            [this]() {
                m_geometryDirty = true;
                updateOverlayGeometry();
            });
    // 卡的几何 / 可见性只认场景级事实：拖动、缩放、展开、编辑高度、筛选隐藏都走它。
    // 不再逐个订阅 cardsMoved / cardResized / cardEditFinished——那三样都从这里汇总。
    connect(&m_scene, &BoardScene::geometryChanged, this,
            [this](const QStringList &) { cardGeometryChanged(); });
    // 补丁落到场景（撤销/重做/结构编辑）：整批卡的几何可能变了，再刷新一次。
    connect(&m_scene, &BoardScene::documentApplied, this,
            [this](const BoardDocumentPatch &) { cardGeometryChanged(); });
}

BoardMediaRuntime::~BoardMediaRuntime()
{
    // 浮层先于场景/视图销毁：摘掉视频出口，不让模型留一个指向已销毁 item 的指针。
    delete m_overlay;
    m_overlay = nullptr;
}

void BoardMediaRuntime::setFullscreenHandler(std::function<void(const QString &)> handler)
{
    m_fullscreenHandler = std::move(handler);
}

void BoardMediaRuntime::documentChanged(const BoardDocument &document, const QString &dataPath,
                                        const attachment_file_facts::RoundFacts *fileFacts)
{
    m_document = &document;
    m_dataPath = dataPath;
    m_fileFacts = fileFacts;
    rebuildFacts();
    // 卡表/媒体事实换了：即使走带状态没变也要重喂一遍 faces 与浮层几何。
    m_facesDirty = true;
    m_geometryDirty = true;
    // 来源删掉 / 附件文件丢了：正在播的那一条停掉（票 06）。撤销把源拿回来只是重画卡片，
    // 这里不做任何恢复——模型停在 `NoMedia`，用户要听再点。
    if (m_playback != nullptr) {
        m_playback->dropIfNotIn(&m_owner, [this](const QString &id) {
            return boardVideoSourceStillReferenced(m_document->cards, m_dataPath, id);
        });
    }
    refresh();
}

void BoardMediaRuntime::selectionChanged(const QString &selectedCardId)
{
    m_state.selectedCardId = selectedCardId;
    m_boardPlayback.setState(m_state);
    applyKeyboard();
}

void BoardMediaRuntime::cardGeometryChanged()
{
    // 任何一张卡移动都可能改变“媒体中心是不是最上层”；先记脏，别在每个位置 tick 查场景。
    m_geometryDirty = true;
    if (m_activeCardId.isEmpty()) {
        return;
    }
    BoardCardItem *item = m_scene.cardItem(m_activeCardId);
    if (item == nullptr || item->card().sourceKind != AttachmentKind::kVideo) {
        return; // 语音卡不占画面宿主；没有视频就没有要跟手的几何
    }
    updateOverlayGeometry();
}

void BoardMediaRuntime::refresh()
{
    if (boardWindowHidden()) {
        // 后台板窗不追每一拍 UI；回前台时由 show/activate 补一次。
        m_facesDirty = true;
        return;
    }
    syncTransport();
    updateActiveCard();
    updateOverlayGeometry();

    if (m_transportPrimed && !m_facesDirty && transportIsUnchanged()) {
        // 位置 tick：视频卡面本来就不跟位置走；只有语音进度条需要这一下。
        applyActiveFacePosition();
    } else {
        applyFaces();
        m_facesDirty = false;
    }

    m_lastCurrentId = m_state.currentId;
    m_lastOwner = m_state.ownerIsThisBoard;
    m_lastPlaying = m_state.playing;
    m_lastStopped = m_state.stopped;
    m_lastDurationMs = m_state.durationMs;
    m_lastCardCount = m_state.cards.size();
    m_lastActiveCardId = m_activeCardId;
    m_transportPrimed = true;
    applyKeyboard();
}

bool BoardMediaRuntime::toggleCard(const QString &cardId)
{
    syncTransport();
    const BoardPlaybackPlan plan = m_boardPlayback.toggle(cardId);
    switch (plan.action) {
    case BoardPlaybackAction::PlayVideo:
        playVideo(plan);
        return true;
    case BoardPlaybackAction::PlayVoice:
        playVoice(plan);
        return true;
    default:
        return false;
    }
}

bool BoardMediaRuntime::toggleCurrent()
{
    syncTransport();
    const BoardPlaybackPlan plan = m_boardPlayback.space();
    switch (plan.action) {
    case BoardPlaybackAction::PlayVideo:
        playVideo(plan);
        return true;
    case BoardPlaybackAction::PlayVoice:
        playVoice(plan);
        return true;
    case BoardPlaybackAction::ToggleCurrentVideo:
        if (m_overlay != nullptr) {
            m_overlay->toggleCurrent();
            refresh();
            return true;
        }
        return false;
    default:
        return false;
    }
}

void BoardMediaRuntime::seekVoice(const QString &cardId, qint64 positionMs)
{
    if (m_playback == nullptr) {
        return;
    }
    syncTransport();
    const BoardPlaybackPlan plan = m_boardPlayback.seek(cardId, positionMs);
    if (plan.action == BoardPlaybackAction::SeekVoice) {
        m_playback->seek(plan.path, plan.positionMs);
    }
}

void BoardMediaRuntime::stop()
{
    if (m_overlay != nullptr) {
        m_overlay->stop();
    }
    refresh();
}

void BoardMediaRuntime::shutdown()
{
    if (m_pictureResumeTimer != nullptr) {
        m_pictureResumeTimer->stop();
    }
    if (m_playback != nullptr) {
        m_playback->stopIfOwner(&m_owner);
    }
    // 关板这一拍就把 item 拆掉，不只 hide：`QGraphicsVideoItem` 自己的 sink 会一直
    // 握着最后一整帧（4K 可达几十 MB），等 `deleteLater` 再还太晚，内存窗口也对不上。
    if (m_overlay != nullptr) {
        m_overlay->releaseResources();
    }
    // 板窗关掉后若全应用已经没有在响的那一条，后端对象也一并放掉；下一次播放再按需建。
    if (m_playback != nullptr) {
        m_playback->releaseBackendIfIdle();
    }
}

bool BoardMediaRuntime::spaceOwned() const
{
    return m_boardPlayback.keyboardSpaceOwned();
}

bool BoardMediaRuntime::escapeOwned() const
{
    return m_boardPlayback.keyboardEscapeOwned();
}

QVideoSink *BoardMediaRuntime::videoSink() const
{
    return m_overlay != nullptr ? m_overlay->videoSink() : nullptr;
}

QString BoardMediaRuntime::probeFields() const
{
    return m_overlay != nullptr ? m_overlay->probeFields() : QString();
}

void BoardMediaRuntime::debugClickPlayPause()
{
    if (m_overlay != nullptr) {
        m_overlay->debugClickPlayPause();
    }
}

void BoardMediaRuntime::rebuildFacts()
{
    QElapsedTimer timer;
    if (m_syncTiming) {
        timer.start();
    }
    m_state.cards.clear();
    if (m_document != nullptr) {
        m_state.cards.reserve(m_document->cards.size());
        for (const BoardCard &card : std::as_const(m_document->cards)) {
            // 只有视频/语音卡参与播放判定；便签、记录卡不进这一份状态。
            const BoardMediaRole role = boardMediaRoleOf(card);
            if (role == BoardMediaRole::None) {
                continue;
            }
            BoardPlaybackCard entry;
            entry.id = card.id;
            entry.role = role;
            entry.tombstone = card.sourceState == BoardSourceState::Deleted
                || card.sourceState == BoardSourceState::MissingFile;
            entry.path = boardMediaAbsolutePath(card, m_dataPath);
            if (!entry.path.isEmpty()) {
                // 板窗刷新时用那一轮的事实表；轮外（编辑/探针）退回"量一次、不缓存"。
                const attachment_file_facts::Facts facts =
                    m_fileFacts != nullptr ? m_fileFacts->get(entry.path)
                                           : attachment_file_facts::measure(entry.path);
                entry.exists = facts.exists;
            }
            if (entry.exists && m_media != nullptr) {
                entry.durationMs = m_media->facts.durationMs(entry.path);
            }
            if (!entry.path.isEmpty() && m_playback != nullptr) {
                entry.resumePositionMs = qMax<qint64>(
                    0, m_playback->rememberedPosition(entry.path));
            }
            m_state.cards.append(entry);
        }
    }
    if (m_syncTiming) {
        const qint64 micros = timer.nsecsElapsed() / 1000;
        ++m_syncStats.count;
        m_syncStats.totalMicros += micros;
        m_syncStats.maxMicros = qMax(m_syncStats.maxMicros, micros);
    }
}

void BoardMediaRuntime::syncTransport()
{
    if (m_playback != nullptr) {
        const media_playback::MediaPlaybackModel model = m_playback->snapshot();
        m_state.currentId = model.currentId;
        m_state.ownerIsThisBoard = m_playback->owner() == &m_owner;
        m_state.playing = model.state == media_playback::MediaPlaybackState::Playing;
        m_state.stopped = model.state == media_playback::MediaPlaybackState::NoMedia
            || model.state == media_playback::MediaPlaybackState::Stopped;
        m_state.positionMs = model.position;
        m_state.durationMs = model.duration;
        // 续播点每次从模型现取：换条那一拍 `start()` 才把旧位置写进 `m_positions`，
        // 而上一轮 `m_state.cards` 里那份还是换条前的（常常是 0）。不刷新的话，
        // 切走的那张卡会跳回 0——画面停了，进度却没停。
        for (BoardPlaybackCard &card : m_state.cards) {
            if (!card.path.isEmpty()) {
                card.resumePositionMs = qMax<qint64>(0, m_playback->rememberedPosition(card.path));
            }
        }
    } else {
        m_state.currentId.clear();
        m_state.ownerIsThisBoard = false;
        m_state.playing = false;
        m_state.stopped = true;
        m_state.positionMs = 0;
        m_state.durationMs = -1;
    }
    m_boardPlayback.setState(m_state);
}

void BoardMediaRuntime::updateActiveCard()
{
    m_activeCardId = m_boardPlayback.activeCardId();
}

void BoardMediaRuntime::updateOverlayGeometry()
{
    if (m_overlay == nullptr) {
        return;
    }
    // 手势中画面已经藏起来：不必每一步都查遮挡/改 item 几何；停手时 resume 会补一次。
    if (m_overlay->pictureSuspended()) {
        m_geometryDirty = true;
        return;
    }
    const auto clearOverlay = [this]() {
        // `m_overlayCardId` 也要算：筛选隐藏时浮层仍持有当前卡与宿主（只收了 placement），
        // 之后删除 / 停播 / 切语音必须走 `clearCard()` 真正摘掉出口。
        if (m_overlayGeometrySet || !m_overlayCardId.isEmpty()) {
            m_overlay->clearCard();
            m_overlayGeometrySet = false;
            m_overlayCardId.clear();
            m_overlayRect = QRectF();
        }
        m_geometryDirty = false;
    };
    BoardCardItem *item =
        m_activeCardId.isEmpty() ? nullptr : m_scene.cardItem(m_activeCardId);
    if (item == nullptr) {
        m_activeCardId.clear();
        clearOverlay();
        return;
    }
    if (item->card().sourceKind != AttachmentKind::kVideo) {
        // 语音卡不占画面宿主：模型在响，卡面自己画内联播放条。
        clearOverlay();
        return;
    }
    if (!item->isVisible()) {
        // 搜索 / 类型筛选把正在播的视频卡藏起来了：原生浮层没有“跟着 item 隐藏”
        // 这件事，必须由这条事实把它收起来；但**这不是停止播放**——只收 placement，
        // 宿主与 sink 保持附着，筛掉再恢复时画面能直接回来，不必重新 setVideoOutput。
        m_overlay->hideCardPicture();
        // 记下浮层仍持有的卡：之后真的删除 / 停播时，`clearOverlay` 才会走 `clearCard()`。
        m_overlayCardId = m_activeCardId;
        m_overlayRect = QRectF();
        m_overlayGeometrySet = false;
        m_geometryDirty = false;
        return;
    }
    const QRectF mediaRect = item->mapToScene(item->thumbnailBodyRect()).boundingRect();
    if (!m_geometryDirty && m_overlayGeometrySet && m_overlayCardId == m_activeCardId
        && m_overlayRect == mediaRect) {
        // 位置 tick 的常态：媒体矩形没动，不需要再查一次场景遮挡。
        return;
    }
    m_overlayCardId = m_activeCardId;
    m_overlayRect = mediaRect;
    m_overlayGeometrySet = true;
    m_geometryDirty = false;
    m_overlay->setCardGeometry(m_activeCardId, mediaRect, videoCardIsTopmost(item));
}

void BoardMediaRuntime::suspendPictureForGesture(bool startResumeTimer)
{
    if (m_overlay == nullptr) {
        return;
    }
    m_overlay->setPictureSuspended(true);
    if (m_pictureResumeTimer != nullptr) {
        if (startResumeTimer) {
            m_pictureResumeTimer->start(); // 平移/缩放：最后一次输入后 300ms 贴回
        } else {
            // 拖卡/改大小是“按住”的手势：松手前不能把画面贴回来，否则视频会落后于卡。
            m_pictureResumeTimer->stop();
        }
    }
    // 画面让位后卡面要换成「正在播」占位：faces 的 pictureVisible 由 hostVisible 决定。
    applyFaces();
}

void BoardMediaRuntime::resumePictureAfterGesture()
{
    if (m_overlay == nullptr) {
        return;
    }
    // 先把新的媒体矩形喂进去（此时 item 还藏着，不会闪到旧位置），再放开画面。
    BoardCardItem *item =
        m_activeCardId.isEmpty() ? nullptr : m_scene.cardItem(m_activeCardId);
    if (item != nullptr && item->card().sourceKind == AttachmentKind::kVideo) {
        m_overlay->setCardGeometry(
            m_activeCardId, item->mapToScene(item->thumbnailBodyRect()).boundingRect(),
            videoCardIsTopmost(item));
        m_geometryDirty = false;
    } else {
        m_geometryDirty = true;
    }
    m_overlay->setPictureSuspended(false);
    updateOverlayGeometry();
    applyFaces();
}

bool BoardMediaRuntime::boardWindowHidden() const
{
    const QWidget *window = m_view.window();
    return window != nullptr && (!window->isVisible() || window->isMinimized());
}

bool BoardMediaRuntime::transportIsUnchanged() const
{
    return m_state.currentId == m_lastCurrentId
        && m_state.ownerIsThisBoard == m_lastOwner
        && m_state.playing == m_lastPlaying
        && m_state.stopped == m_lastStopped
        && m_state.durationMs == m_lastDurationMs
        && m_state.cards.size() == m_lastCardCount
        && m_activeCardId == m_lastActiveCardId;
}

bool BoardMediaRuntime::videoCardIsTopmost(const BoardCardItem *item) const
{
    if (item == nullptr) {
        return false;
    }
    // 原生画面不能被别的卡部分遮挡；只要任何一张卡与媒体矩形相交，就必须让位。
    // （以前只测媒体中心：拖一张卡压到视频角上时，原生窗会浮在它上面，看起来像拖影。）
    const QRectF mediaRect = item->mapToScene(item->thumbnailBodyRect()).boundingRect();
    for (QGraphicsItem *hit :
         m_scene.items(mediaRect, Qt::IntersectsItemShape, Qt::DescendingOrder)) {
        if (!hit->isVisible()) {
            continue; // 被筛选藏起来的卡不参与遮挡
        }
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(hit)) {
            return card == item;
        }
    }
    return false;
}

void BoardMediaRuntime::playVideo(const BoardPlaybackPlan &plan)
{
    if (m_playback == nullptr || m_overlay == nullptr) {
        return;
    }
    // 换视频之前先把**上一张**停在的画面交出去。必须赶在 `setCardGeometry` 之前：
    // 那一步会把浮层的 `m_cardId` 直接改成新卡，之后 `toggleCard` 就认不出“这是换卡”了。
    if (m_overlay != nullptr && !m_activeCardId.isEmpty() && m_activeCardId != plan.cardId) {
        m_overlay->captureLastFrame();
    }

    BoardCardItem *item = m_scene.cardItem(plan.cardId);
    if (item != nullptr) {
        // 起播时把这张卡带进视口：画面只在"完整在视口内"时才贴上去（决定票 05），
        // 而用户点的是卡上的播放三角，本来就该看见它。低缩放（默认"适应"常低于 50%）
        // 先把视图拉到 100%——否则画面按规则隐藏，用户只会看到"正在播"却看不到视频。
        if (m_view.transform().m11() < board_media::kHostMinZoom) {
            m_view.resetZoom();
            m_view.centerOn(item->sceneBoundingRect().center());
        }
        m_view.ensureVisible(item->sceneBoundingRect(), 40, 40);
        QCoreApplication::processEvents();
        m_overlay->setCardGeometry(
            plan.cardId, item->mapToScene(item->thumbnailBodyRect()).boundingRect(),
            videoCardIsTopmost(item));
    }
    m_activeCardId = plan.cardId;
    m_overlay->toggleCard(plan.cardId, plan.path, plan.durationMs);
    refresh();
}

void BoardMediaRuntime::playVoice(const BoardPlaybackPlan &plan)
{
    if (m_playback == nullptr) {
        return;
    }
    // 视频切去语音之前，先把当前画面留下来；等模型的 changed 到达时，视频出口可能
    // 已经被摘掉了（sink 里只剩空帧）。
    if (m_overlay != nullptr) {
        m_overlay->captureLastFrame();
    }
    // 不把卡片 `ensureVisible` 滚进视口：用户点的就是卡上的播放键，卡本来就在眼前；
    // 而“点播放先滚一下板”会让卡片在屏幕上跳一截，原来那颗按钮也从指针底下跑掉——
    // 再点同一个位置就落空了。起播只改播放模型，不改视口。
    m_playback->toggle(&m_owner, plan.path, plan.path, media_playback::MediaKind::Audio,
                       plan.durationMs);
    refresh();
}

void BoardMediaRuntime::applyActiveFacePosition()
{
    if (m_activeCardId.isEmpty() || m_state.stopped) {
        return;
    }
    // 视频卡的卡面不跟播放位置走：画面可见时进度在浮层控制条上，画面不可见时也不画位置。
    // 只有语音卡的内联进度条需要这一拍。
    if (m_boardPlayback.activeIsVideo()) {
        return;
    }
    if (BoardCardItem *item = m_scene.cardItem(m_activeCardId)) {
        item->setVoicePlayback(m_state.playing, m_state.positionMs, m_state.durationMs);
    }
}

void BoardMediaRuntime::applyFaces()
{
    const bool pictureVisible = m_overlay != nullptr && m_overlay->hostVisible();
    // 只为媒体卡分发：一屏 500 张便签不该在每一拍被挨个 setPlaybackState(false)。
    QSet<QString> current;
    for (const BoardPlaybackFace &face : m_boardPlayback.faces()) {
        BoardCardItem *item = m_scene.cardItem(face.cardId);
        if (item == nullptr) {
            continue;
        }
        current.insert(face.cardId);
        // 语音卡只有"真的在响"才算 active：暂停/放完还挂着 active，呼吸点与 110ms
        // 重绘会一直跑，卡头也会一直说"正在播"。
        const bool itemActive = face.voice ? (face.active && face.playing) : face.active;
        item->setPlaybackState(itemActive, itemActive && pictureVisible,
                               face.video ? face.positionMs : 0,
                               face.video ? face.durationMs : -1, face.playing);
        if (face.voice) {
            // 没在播时也把**续播点**喂进去：切走的那条进度条停在原处，不归零。
            item->setVoicePlayback(itemActive, face.positionMs, face.durationMs);
        }
    }
    // 上一拍还是媒体卡、这一拍不在表里（换了来源/数据目录）：把那一张清零。
    for (const QString &id : std::as_const(m_faceIds)) {
        if (current.contains(id)) {
            continue;
        }
        if (BoardCardItem *item = m_scene.cardItem(id)) {
            item->setPlaybackState(false, false);
        }
    }
    m_faceIds = std::move(current);
}

void BoardMediaRuntime::applyKeyboard()
{
    // "当前选中/正在播的卡"：在播时 Space 归画面；否则选中视频/语音卡时 Space 也能起播。
    m_view.setSpacePlaysVideo(m_boardPlayback.keyboardSpaceOwned());
    m_view.setEscapeStopsPlayback(m_boardPlayback.keyboardEscapeOwned());
}

} // namespace jiwei
