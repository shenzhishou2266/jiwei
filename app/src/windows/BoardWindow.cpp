#include "windows/BoardWindow.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsItem>
#include <QGraphicsProxyWidget>
#include <QHBoxLayout>
#include <QHash>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
#include <QWidgetAction>

#include <functional>
#include <algorithm>

#include "data/DataChange.h"
#include "data/Settings.h"
#include "controls/ConfirmDialog.h"
#include "controls/AttachmentRowChassis.h"
#include "controls/CustomComboBox.h"
#include "controls/HoverEffects.h"
#include "controls/LayoutSettle.h"
#include "controls/MenuPanel.h"
#include "controls/PanelHandle.h"
#include "controls/TextInputDialog.h"
#include "durationtext.h"
#include "probes/ProbeReport.h"
#include "probes/ProcessMemory.h"
#include "theme/Theme.h"
#include "windows/BoardCardItem.h"
#include "windows/BoardCardStyle.h"
#include "windows/video_thumbs.h" // 验收：生产路径的进程内 Qt 解码数（qtDecodes）
#include "windows/BoardDocumentSync.h"
#include "windows/BoardFrameItem.h"
#include "windows/BoardGeometry.h"
#include "windows/BoardLinkItem.h"
#include "windows/BoardScene.h"
#include "windows/BoardSourceRail.h"
#include "windows/BoardTemplates.h"
#include "windows/BoardTypography.h"
#include "windows/BoardView.h"
#include "windows/BoardWriteBack.h"
#include "probes/BoardProbes.h"
#include "probes/BoardProbeFixtures.h"
#include "windows/GoalRepositoryWriteSink.h"
#include "windows/BoardEdit.h"
#include "windows/BoardMediaRuntime.h"
#include "windows/MediaCaches.h"
#include "windows/VideoPlayerWindow.h"
#include "windows/ImageViewerWindow.h"
#include "windows/AttachmentFileFacts.h"
#include "windows/AttachmentStore.h"

namespace jiwei
{

namespace
{

/// 媒体运行时只关心“这条媒体是谁、在哪、在不在”；正文/角色/位置变了不必重建事实。
bool boardMediaFactsChanged(const BoardCard &before, const BoardCard &after)
{
    return before.kind != after.kind || before.sourceKind != after.sourceKind
        || before.sourcePath != after.sourcePath || before.sourceState != after.sourceState
        || before.sourceEntryId != after.sourceEntryId
        || before.sourceGoalId != after.sourceGoalId;
}

/// 来源的轻量指纹：时间线 + 来源栏目标切片 + 板上钉住的子目标。
/// 只用来回答“这一块板的来源有没有变”，不追求密码学强度。
quint64 boardSourceSignature(const QVector<TimelineEntrySnapshot> &entries,
                             const QVector<GoalRow> &railGoals,
                             const QVector<GoalRow> &pinnedGoals, const QString &goalId)
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value;
        hash *= 1099511628211ULL;
    };
    const auto mixText = [&mix](const QString &text) {
        mix(quint64(text.size()));
        mix(quint64(qHash(text)));
    };
    const auto mixGoal = [&mix, &mixText](const GoalRow &goal) {
        mixText(goal.id);
        mixText(goal.title);
        mixText(goal.displayTitle);
        mix(quint64(goal.status));
        mix(quint64(goal.goalType));
        mix(quint64(goal.depth));
        mix(quint64(goal.elapsedSeconds));
        mix(quint64(goal.elapsedWithChildren));
        mix(goal.showParentRef ? 1 : 0);
        mixText(goal.parentId);
        mixText(goal.parentTitle);
        mix(goal.hasChildren ? 1 : 0);
        mix(goal.isRecurring ? 1 : 0);
        mix(quint64(goal.recurringCount));
        mix(quint64(goal.createdAtEpoch));
    };
    mixText(goalId);
    mix(quint64(entries.size()));
    for (const TimelineEntrySnapshot &entry : entries) {
        mixText(entry.id);
        mix(quint64(entry.index));
        mix(quint64(entry.timestamp));
        mix(quint64(entry.type));
        mixText(entry.content);
        mix(quint64(entry.attachments.size()));
        for (const TimelineAttachment &attachment : entry.attachments) {
            mix(quint64(attachment.kind));
            mixText(attachment.path);
        }
    }
    mix(quint64(railGoals.size()));
    for (const GoalRow &goal : railGoals) {
        mixGoal(goal);
    }
    mix(quint64(pinnedGoals.size()));
    for (const GoalRow &goal : pinnedGoals) {
        mixGoal(goal);
    }
    return hash;
}

QPushButton *makeChip(const QString &text, bool primary = false, QWidget *parent = nullptr)
{
    auto *button = new QPushButton(text, parent);
    button->setCursor(Qt::PointingHandCursor);
    const QColor background = primary ? Theme::color(ThemeColor::AccentColor)
                                      : Theme::color(ThemeColor::SecondaryBackground);
    const QColor foreground = primary ? QColor(Qt::white)
                                      : Theme::color(ThemeColor::TextSecondary);
    const QColor hover = primary ? Theme::color(ThemeColor::AccentColorHover)
                                 : Theme::color(ThemeColor::HoverColor);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:%1; color:%2; border:none; border-radius:7px;"
                       " padding:5px 10px; }"
                       "QPushButton:hover { background:%3; }"
                       "QPushButton:disabled { color:%4; }")
            .arg(background.name(), foreground.name(), hover.name(),
                 board_type::mutedInk().name()));
    board_type::apply(button, board_type::kControl, QFont::Medium);
    return button;
}

QLabel *makeHintLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setWordWrap(true);
    label->setStyleSheet(QStringLiteral("color:%1;").arg(board_type::mutedInk().name()));
    board_type::apply(label, board_type::kLabel);
    return label;
}

/// 头部“撤销 / 重做 / 适应”这类工具：不铺底色，悬停才浮出一块浅灰。
/// 与旁边真正的主/次操作按钮分开，头部不会一排全是同色胶囊。
QPushButton *makeGhostButton(const QString &text, QWidget *parent = nullptr)
{
    auto *button = new QPushButton(text, parent);
    button->setCursor(Qt::PointingHandCursor);
    // 头部的“撤销 / 重做 / 适应”是高频点击位：高度至少 28，别只留下文字本身那点命中区。
    button->setMinimumHeight(28);
    button->setMinimumWidth(44);
    button->setStyleSheet(
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:6px; padding:5px 8px; }"
                       "QPushButton:hover:!disabled { background:%2; color:%3; }"
                       "QPushButton:disabled { color:%4; background:transparent; }")
            .arg(Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::HoverColor).name(),
                 board_type::mutedInk().name(),
                 board_type::mutedInk().name()));
    board_type::apply(button, board_type::kControl);
    return button;
}

/// 取一条线此刻实际的颜色；`BoardLinkItem` 里是同一套回退顺序。
QColor linkInkFor(const BoardLink &link)
{
    if (!link.color.isEmpty()) {
        const QColor custom(link.color);
        if (custom.isValid()) {
            return custom;
        }
    }
    return boardLinkKindColor(link.kind);
}

} // namespace

BoardWindow::BoardWindow(const AppContext &context, const QString &goalId,
                         const QString &goalTitle, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_goalId(goalId)
    , m_goalTitle(goalTitle)
    , m_boundPath(context.dataPath)
    , m_store(context.dataPath)
    , m_edit()
    , m_document(m_edit.document())
    , m_history(m_edit.history())
    , m_mediaCacheLease(context.mediaCaches != nullptr ? context.mediaCaches->acquire()
                                                       : nullptr)
{
    setObjectName(QStringLiteral("boardWindow"));
    setWindowTitle(goalTitle.isEmpty() ? QStringLiteral("分析板")
                                       : QStringLiteral("分析板 · %1").arg(goalTitle));
    // 与时间线窗同一条上屏路径：不提前强制原生窗口（`WA_NativeWindow` 会让 HWND
    // 在 palette 设置之前就建出来，首帧用系统白色背景擦一次，探针能看到 f0 白闪）。
    setWindowFlags(Qt::Window);
    setAttribute(Qt::WA_DeleteOnClose, true);
    Theme::registerThemeWindow(this);
    setWindowRoundedCorners(this, true);
    QPalette windowPalette = palette();
    windowPalette.setColor(QPalette::Window, Theme::color(ThemeColor::Background));
    setPalette(windowPalette);
    setAutoFillBackground(true);
    // C 布局两侧栏共 520px：窗口要比时间线窗大得多，画布才放得下四个区域。
    resize(1400, 840);
    setMinimumSize(1080, 640);

    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, &BoardWindow::saveNow);

    // 目标数据变化合并 120ms 再读一次：一次写盘可能带起多次文件事件。
    m_sourceRefreshTimer = new QTimer(this);
    m_sourceRefreshTimer->setSingleShot(true);
    m_sourceRefreshTimer->setInterval(120);
    connect(m_sourceRefreshTimer, &QTimer::timeout, this, [this]() {
        // 后台期间不取数（ADR-0057 的同一条规矩）：窗口不可见 / 最小化 / 不是当前
        // 活动窗时只记一笔，等 showEvent / WindowActivate 再补一次。
        // 否则每次 goals.json 变化都会在后台整份 snapshot + 重建左右两栏，放久了
        // 回到板窗时积着一串重建，看起来就是“在后台放一会儿再打开就无响应”。
        if (!isVisible() || isMinimized() || !isActiveWindow()) {
            m_sourceRefreshPending = true;
            return;
        }
        refreshFromSources();
    });

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(buildHeader());

    auto *body = new QHBoxLayout;
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);
    body->addWidget(buildRail());

    m_scene = new BoardScene(m_mediaCacheLease.get(), context.dataPath, this);
    m_view = new BoardView(m_scene, this);
    m_view->setObjectName(QStringLiteral("boardView"));
    body->addWidget(m_view, 1);
    body->addWidget(buildInspector());
    root->addLayout(body, 1);

    // 面板收起后的小圆钮：父控件是画布、不占布局宽度；贴在画布左上/右上。
    m_railReopen = makeCanvasReopenButton(QStringLiteral("›"), QStringLiteral("展开素材栏"),
                                          m_view);
    m_railReopen->hide();
    connect(m_railReopen, &QPushButton::clicked, this, [this]() {
        // 按钮会在展开后隐藏自己：等这一下 mouse release 走完再动布局，别在
        // 自己的 clicked 里把持有隐式鼠标抓取的控件藏起来（之后画布会收不到鼠标）。
        QTimer::singleShot(0, this, [this]() { setRailExpanded(true); });
    });
    m_inspectorReopen = makeCanvasReopenButton(QStringLiteral("‹"), QStringLiteral("展开卡片栏"),
                                               m_view);
    m_inspectorReopen->hide();
    connect(m_inspectorReopen, &QPushButton::clicked, this, [this]() {
        QTimer::singleShot(0, this, [this]() { setInspectorExpanded(true); });
    });
    connect(m_view, &BoardView::viewportChanged, this,
            &BoardWindow::positionPanelReopenButtons);

    // 板内媒体运行时：播放模型订阅、浮层、卡面与几何都在它里面（候选 05）。
    m_mediaRuntime = new BoardMediaRuntime(*m_view, *m_scene, m_context.playback,
                                           m_mediaCacheLease.get(), this);
    // H5 控制条右端那颗"全屏"（四角图标）与菜单里的「在独立窗口打开」是同一件事——
    // 独立视频窗接管同一个播放模型。
    m_mediaRuntime->setFullscreenHandler(
        [this](const QString &cardId) { openSourceCard(cardId); });

    connect(m_scene, &BoardScene::cardMoveStarted, this, [this](const QString &id) {
        if (!m_editingCardId.isEmpty() && m_editingCardId == id) {
            // 编辑中拖同一张卡：不要 pushUndo（它会 commitActiveEditor 把编辑器收掉）。
            // 编辑开始时已经压了撤销起点，这次位移并进同一条编辑步骤。
            m_editDragActive = true;
            m_gestureActive = true;
            return;
        }
        beginGestureUndo();
        m_gestureActive = true;
    });
    connect(m_scene, &BoardScene::cardsMoved, this,
            [this](const QStringList &ids, const QPointF &delta) {
                if (delta.isNull()) {
                    return;
                }
                for (const QString &id : ids) {
                    if (BoardCard *card = cardById(id)) {
                        card->rect.translate(delta);
                    }
                }
                scheduleSave();
            });
    connect(m_scene, &BoardScene::cardResizeStarted, this, [this](const QString &) {
        beginGestureUndo();
        m_gestureActive = true;
    });
    connect(m_scene, &BoardScene::cardResized, this,
            [this](const QString &id, const QRectF &rect) {
                BoardCard *card = cardById(id);
                if (card == nullptr) {
                    return;
                }
                card->rect = rect;
                card->fixedSize = true;
                // 展开态拉短会自动收起；把这次状态一起写回，重开/撤销不会又展开。
                if (BoardCardItem *item = m_scene->cardItem(id)) {
                    card->expanded = item->card().expanded;
                }
                scheduleSave();
            });
    connect(m_scene, &BoardScene::cardEditStarted, this, [this](const QString &id) {
        m_editingCardId = id;
        if (m_view != nullptr) {
            m_view->setEditingCardId(id);
        }
        beginGestureUndo();
        m_gestureActive = true;
        setSaveStatus(QStringLiteral("编辑中"));
    });
    connect(m_scene, &BoardScene::cardEditFinished, this, [this](const QString &id) {
        const bool duringSync = m_syncing;
        m_editDragActive = false;
        if (m_editingCardId == id) {
            m_editingCardId.clear();
        }
        if (m_view != nullptr) {
            m_view->setEditingCardId(m_editingCardId);
        }
        setSaveStatus(QStringLiteral("已保存"));
        // 取消/保存后卡片高度都可能回到内容高度：场景在 editFinished 里已重算邻域。
        // commitActiveEditor 正在提交时先别落栈：它会在 sync 之后统一 finishGesture。
        if (!duringSync) {
            finishGesture();
        }
    });
    connect(m_scene, &BoardScene::cardTextEdited, this,
            [this](const QString &id, const QString &) {
                syncDocumentFromItems();
                applyBoardFilter(QSet<QString>{id}, false);
                refreshInspector();
                scheduleSave();
            });
    connect(m_scene, &BoardScene::cardExpandToggleRequested, this,
            &BoardWindow::toggleCardExpanded);

    connect(m_view, &BoardView::emptyDoubleClicked, this, &BoardWindow::createNoteAt);
    connect(m_view, &BoardView::deleteSelectedRequested, this, &BoardWindow::deleteSelected);
    connect(m_view, &BoardView::undoRequested, this, &BoardWindow::undo);
    connect(m_view, &BoardView::redoRequested, this, &BoardWindow::redo);
    connect(m_view, &BoardView::fitRequested, this, &BoardWindow::fitBoard);
    connect(m_view, &BoardView::editingDismissRequested, this, &BoardWindow::commitActiveEditor);
    connect(m_view, &BoardView::editingCancelRequested, this, [this]() {
        if (BoardCardItem *item = m_scene->cardItem(m_editingCardId)) {
            item->cancelEditingNow();
        }
    });
    connect(m_view, &BoardView::sourceDropped, this,
            [this](const QByteArray &data, const QPointF &scenePos) {
                BoardSourceRef ref;
                if (boardSourceFromDragData(data, &ref)) {
                    addSourceAt(ref, scenePos);
                }
            });

    connect(m_scene, &BoardScene::cardOpenRequested, this, &BoardWindow::openSourceCard);
    connect(m_scene, &BoardScene::cardContextMenuRequested, this, &BoardWindow::showCardMenu);
    connect(m_scene, &BoardScene::frameMoveStarted, this, [this](const QString &) {
        beginGestureUndo();
        m_gestureActive = true;
    });
    connect(m_scene, &BoardScene::frameMoved, this,
            [this](const QString &frameId, const QPointF &pos) {
                if (BoardFrame *frame = m_document.frame(frameId)) {
                    frame->rect.moveTo(pos);
                }
                scheduleSave();
            });
    connect(m_scene, &BoardScene::frameResizeStarted, this, [this](const QString &) {
        beginGestureUndo();
        m_gestureActive = true;
    });
    connect(m_scene, &BoardScene::frameResized, this,
            [this](const QString &frameId, const QRectF &rect) {
                if (BoardFrame *frame = m_document.frame(frameId)) {
                    frame->rect = rect;
                }
                // 区域大小只影响右栏那块区域面板的尺寸读数；不重扫卡片列表（ADR-0120）。
                if (m_inspector != nullptr) {
                    m_inspector->updateSelectedFrameRect(rect);
                }
                scheduleSave();
            });
    connect(m_scene, &BoardScene::gestureFinished, this, [this]() {
        if (m_editDragActive) {
            m_editDragActive = false;
            // 编辑还没收尾：位移留在当前编辑步骤里，等保存/取消/点别处时一起 flush。
            if (!m_editingCardId.isEmpty()) {
                return;
            }
        }
        finishGesture();
    });
    connect(m_scene, &BoardScene::frameContextMenuRequested, this, &BoardWindow::showFrameMenu);
    connect(m_scene, &BoardScene::frameRenameRequested, this,
            [this](const QString &frameId) { renameFrame(frameId); });
    connect(m_scene, &BoardScene::linkDeleteRequested, this, &BoardWindow::showLinkMenu);
    connect(m_scene, &BoardScene::linkShapeEditStarted, this, [this](const QString &) {
        beginGestureUndo();
        m_gestureActive = true;
    });
    connect(m_scene, &BoardScene::linkShapeEditFinished, this,
            [this](const QString &linkId, const QPointF &bend) {
                const BoardLink *link = m_document.link(linkId);
                if (link != nullptr) {
                    BoardLink edited = *link;
                    edited.shape = BoardLinkShape::Manual;
                    edited.bend = bend;
                    m_edit.updateLink(edited);
                    syncActiveLinkPreset(edited);
                }
                finishGesture();
            });
    connect(m_scene, &QGraphicsScene::selectionChanged, this,
            [this]() {
                // 一次选中变化只扫一遍 selectedItems：编辑态、右栏、媒体运行时共用这份结果。
                const BoardInspectorSelection selection = inspectorSelection();
                if (!m_editingCardId.isEmpty()
                    && !selection.selectedCardIds.contains(m_editingCardId)) {
                    if (BoardCardItem *item = m_scene->cardItem(m_editingCardId)) {
                        item->commitEditingNow();
                    } else {
                        m_editingCardId.clear();
                    }
                }
                refreshInspector(selection);
                if (m_mediaRuntime != nullptr) {
                    const bool singleCard = selection.cardCount == 1 && selection.linkCount == 0
                        && selection.frameCount == 0;
                    m_mediaRuntime->selectionChanged(singleCard ? selection.card.id : QString());
                }
            });
    connect(m_view, &BoardView::linkTargetClicked, this, &BoardWindow::finishLink);
    connect(m_view, &BoardView::linkCancelled, this, &BoardWindow::cancelLink);

    // 目标数据变了：重读该目标的时间线/目标树，引用卡就地更新（ADR-0099）。
    // 用带路径的信号（dataChanged() 的带路径版本）——只关心 goals.json，sessions/settings
    // 的变化不该让板读一遍整棵目标树。
    if (m_context.watcher != nullptr) {
        connect(m_context.watcher, &Watcher::dataChangedPaths, this,
                [this](const QVector<QString> &paths) {
                    if (anyPathChanged(paths, {m_context.goalsPath})) {
                        if (!isVisible() || isMinimized() || !isActiveWindow()) {
                            m_sourceRefreshPending = true;
                            return;
                        }
                        scheduleSourceRefresh();
                    }
                });
    }

    Theme::onThemeChanged(this, [this]() {
        if (m_view != nullptr) {
            m_view->viewport()->update();
        }
        update();
    });

    // 板编辑的出口：补丁只交给一个落点，场景增量/收尾/保存的顺序在那里说一遍。
    BoardEditPort editPort;
    editPort.apply = [this](const BoardDocumentPatch &patch) { applyBoardPatch(patch); };
    m_edit.setPort(std::move(editPort));

    loadDocument();
    updateHistoryButtons();
    // 初次上屏：文档已经载入（或读失败为空板），派生事实整份走一遍。
    BoardRefresh initialRefresh;
    initialRefresh.full = true;
    initialRefresh.indexDirty = true;
    initialRefresh.railDirty = true;
    initialRefresh.mediaDirty = true;
    refreshDerivedFacts(initialRefresh);
    qApp->installEventFilter(this);
    // 换数据目录前先问本窗：旧板能不能安全留在旧目录。返回 false 时整次切换不发生
    // （AppContext 不会推进路径），所以这里必须真的把旧板存进去，而不只是“检查一下”。
    m_dataPathGuardToken =
        m_context.addDataPathGuard([this]() { return prepareLeavingDataPath(); });
}

BoardWindow::~BoardWindow()
{
    // 换目录守卫必须先注销：之后再有人切目录，不能问到一个正在拆的窗口。
    m_context.removeDataPathGuard(m_dataPathGuardToken);
    m_dataPathGuardToken = 0;
    if (QCoreApplication::instance() != nullptr) {
        QCoreApplication::instance()->removeEventFilter(this);
    }
    // 兜底：不是经 `closeEvent` 关掉的（应用收尾直接析构）也要先停自己起的播放、
    // 清 source；关别的窗不停（决定票 07 第 4 条）。
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->shutdown();
    }
    // 板上双击视频卡开的那扇播放窗是**独立顶层窗**（owner 只用于居中），不归本窗所有：
    // 关板不删它、也不停它；它自己关窗时才停播（`VideoPlayerWindow::closeEvent`）。
    if (m_loaded) {
        // 关窗时编辑器里可能还有没点「保存」的草稿：提交比丢掉安全。
        // 目标已删除则绝不能写回（否则会把删掉的板文件重新建出来）。
        // 正常关窗已经在 `closeEvent` 里存过：这里不再存第二遍。
        if (!m_discardOnClose && !m_closeSettled) {
            commitActiveEditor();
            saveNow();
        }
    }
    // 浮层先于场景/视图销毁：摘掉视频出口，不让模型留一个指着已销毁 item 的指针。
    delete m_mediaRuntime;
    m_mediaRuntime = nullptr;
    // 先删场景里的卡（它们会在析构里取消在飞的视频抽帧），再轮到媒体租约成员释放。
    // 走 clearContents 而不是裸 clear：选中卡在 clear 途中会再发 selectionChanged，
    // 场景的“焦点抬卡”回调不能去碰已经删掉的卡指针（关窗卡死/崩溃的来源）。
    if (m_scene != nullptr) {
        m_scene->clearContents();
    }
}

QWidget *BoardWindow::buildHeader()
{
    auto *header = new QFrame(this);
    header->setObjectName(QStringLiteral("boardHeader"));
    header->setFixedHeight(56);
    header->setStyleSheet(
        QStringLiteral("QFrame#boardHeader { background:%1; border-bottom:1px solid %2; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));

    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(18, 0, 16, 0);
    layout->setSpacing(8);

    auto *titleBlock = new QWidget(header);
    auto *titleLayout = new QVBoxLayout(titleBlock);
    titleLayout->setContentsMargins(0, 0, 0, 0);
    titleLayout->setSpacing(1);
    auto *title = new QLabel(m_goalTitle.isEmpty()
                                 ? QStringLiteral("分析板")
                                 : QStringLiteral("分析板 · %1").arg(m_goalTitle),
                             titleBlock);
    title->setStyleSheet(QStringLiteral("color:%1;")
                             .arg(Theme::color(ThemeColor::TextPrimary).name()));
    board_type::apply(title, board_type::kWindowTitle, QFont::DemiBold);
    titleLayout->addWidget(title);
    auto *subtitle = new QLabel(QStringLiteral("目标 · 自动保存"), titleBlock);
    subtitle->setStyleSheet(QStringLiteral("color:%1;")
                                .arg(board_type::mutedInk().name()));
    board_type::apply(subtitle, board_type::kLabel);
    titleLayout->addWidget(subtitle);
    layout->addWidget(titleBlock);

    m_linkHint = new QLabel(header);
    m_linkHint->setVisible(false);
    m_linkHint->setStyleSheet(QStringLiteral("color:%1;")
                                  .arg(Theme::color(ThemeColor::AccentColor).name()));
    board_type::apply(m_linkHint, board_type::kLabel, QFont::DemiBold);
    layout->addWidget(m_linkHint);
    layout->addStretch(1);

    m_searchEdit = new QLineEdit(header);
    m_searchEdit->setPlaceholderText(QStringLiteral("搜板上的卡"));
    m_searchEdit->setClearButtonEnabled(true);
    m_searchEdit->setFixedWidth(176);
    m_searchEdit->setStyleSheet(
        QStringLiteral("QLineEdit { background:%1; color:%2; border:1px solid %3;"
                       " border-radius:7px; padding:5px 9px; }")
            .arg(Theme::color(ThemeColor::SecondaryBackground).name(),
                 Theme::color(ThemeColor::TextPrimary).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    board_type::apply(m_searchEdit, board_type::kControl);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        const QString trimmed = text.trimmed();
        // 清空是一次动作（清空钮 / 定位时清筛选），不必再等 200ms；同时把旧词
        // 记为已应用，避免挂起的表稍后再全扫一遍。
        if (trimmed.isEmpty()) {
            m_boardSearchDebounce.cancelPending(QString());
            applyBoardFilter(QSet<QString>(), true);
            refreshInspector();
            return;
        }
        m_boardSearchDebounce.setText(trimmed);
    });
    layout->addWidget(m_searchEdit);

    m_typeFilterButton = makeChip(QStringLiteral("类型 ▾"), false, header);
    m_typeFilterButton->setFixedWidth(80);
    m_typeFilterButton->setToolTip(QStringLiteral("按卡片类型筛选（可多选）"));
    m_typeFilterButton->setStyleSheet(
        m_typeFilterButton->styleSheet()
        + QStringLiteral("QPushButton[filterActive=\"true\"] { background:%1; color:%2; }")
              .arg(Theme::color(ThemeColor::AccentColor).name(), QColor(Qt::white).name()));
    connect(m_typeFilterButton, &QPushButton::clicked, this, &BoardWindow::showTypeFilterMenu);
    layout->addWidget(m_typeFilterButton);

    m_saveDot = new QLabel(header);
    m_saveDot->setFixedSize(6, 6);
    m_saveDot->setStyleSheet(QStringLiteral("background:%1; border-radius:3px;")
                                 .arg(board_type::mutedInk().name()));
    layout->addWidget(m_saveDot);

    m_saveStatus = new QLabel(QStringLiteral("新板"), header);
    m_saveStatus->setMinimumWidth(56);
    m_saveStatus->setStyleSheet(QStringLiteral("color:%1;")
                                    .arg(board_type::mutedInk().name()));
    board_type::apply(m_saveStatus, board_type::kLabel);
    layout->addWidget(m_saveStatus);

    m_undoBtn = makeGhostButton(QStringLiteral("撤销"), header);
    m_redoBtn = makeGhostButton(QStringLiteral("重做"), header);
    m_undoBtn->setToolTip(QStringLiteral("撤销（Ctrl+Z）"));
    m_redoBtn->setToolTip(QStringLiteral("重做（Ctrl+Y / Ctrl+Shift+Z）"));
    auto *fit = makeGhostButton(QStringLiteral("适应"), header);
    m_clearBtn = makeGhostButton(QStringLiteral("清空"), header);
    m_clearBtn->setToolTip(QStringLiteral("清空整块板（可撤销）"));
    m_templateButton = makeGhostButton(QStringLiteral("模板"), header);
    m_templateButton->setToolTip(QStringLiteral("整板替换为模板（可撤销）"));
    m_templateButton->setEnabled(false);
    auto *headerDivider = new QFrame(header);
    headerDivider->setFixedSize(1, 20);
    headerDivider->setStyleSheet(
        QStringLiteral("background:%1; border:none;")
            .arg(Theme::color(ThemeColor::BorderColor).name()));
    auto *addFrame = makeChip(QStringLiteral("＋ 区域"), false, header);
    auto *add = makeChip(QStringLiteral("＋ 便签"), true, header);
    layout->addWidget(m_undoBtn);
    layout->addWidget(m_redoBtn);
    layout->addWidget(fit);
    layout->addWidget(m_clearBtn);
    layout->addWidget(m_templateButton);
    layout->addWidget(headerDivider);
    layout->addWidget(addFrame);
    layout->addWidget(add);

    connect(m_undoBtn, &QPushButton::clicked, this, &BoardWindow::undo);
    connect(m_redoBtn, &QPushButton::clicked, this, &BoardWindow::redo);
    connect(fit, &QPushButton::clicked, this, &BoardWindow::fitBoard);
    connect(m_clearBtn, &QPushButton::clicked, this, &BoardWindow::clearBoard);
    connect(m_templateButton, &QPushButton::clicked, this, &BoardWindow::showTemplateMenu);
    connect(addFrame, &QPushButton::clicked, this,
            [this]() { createFrameAt(viewCenterScene()); });
    connect(add, &QPushButton::clicked, this, [this]() {
        if (m_view == nullptr) {
            return;
        }
        createNoteAt(m_view->mapToScene(m_view->viewport()->rect().center()));
    });
    return header;
}

QWidget *BoardWindow::buildRail()
{
    auto *rail = new QFrame(this);
    rail->setObjectName(QStringLiteral("boardRail"));
    rail->setFixedWidth(240);
    rail->setStyleSheet(
        QStringLiteral("QFrame#boardRail { background:%1; border-right:1px solid %2; }")
            .arg(Theme::color(ThemeColor::CardBackground).name(),
                 Theme::color(ThemeColor::BorderColor).name()));
    auto *layout = new QVBoxLayout(rail);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(0);

    m_rail = new BoardSourceRail(rail);
    connect(m_rail, &BoardSourceRail::sourceActivated, this,
            [this](const BoardSourceRef &ref) { addSourceAt(ref, viewCenterScene()); });
    connect(m_rail, &BoardSourceRail::collapseRequested, this, [this]() {
        // 收起柄自己就在被藏起来的那块面板里：等 mouse release 结束再隐藏，
        // 避免在自己的 clicked 里收掉鼠标抓取者。
        QTimer::singleShot(0, this, [this]() { setRailExpanded(false); });
    });
    layout->addWidget(m_rail, 1);
    m_railPanel = rail;
    return rail;
}

QWidget *BoardWindow::buildInspector()
{
    m_inspector = new BoardInspector(this);
    loadLinkPresets();
    connect(m_inspector, &BoardInspector::cardRoleChangeRequested, this,
            &BoardWindow::setCardRole);
    connect(m_inspector, &BoardInspector::cardTextChangeRequested, this,
            &BoardWindow::setCardText);
    connect(m_inspector, &BoardInspector::cardTextSizeChangeRequested, this,
            &BoardWindow::setCardTextSize);
    connect(m_inspector, &BoardInspector::cardTextColorChangeRequested, this,
            &BoardWindow::setCardTextColor);
    connect(m_inspector, &BoardInspector::cardTextColorPickRequested, this,
            &BoardWindow::pickCardTextColor);
    connect(m_inspector, &BoardInspector::cardTextBoldChangeRequested, this,
            &BoardWindow::setCardTextBold);
    connect(m_inspector, &BoardInspector::cardTextItalicChangeRequested, this,
            &BoardWindow::setCardTextItalic);
    connect(m_inspector, &BoardInspector::cardTextAlignChangeRequested, this,
            &BoardWindow::setCardTextAlign);
    connect(m_inspector, &BoardInspector::linkRequested, this, &BoardWindow::beginLink);
    connect(m_inspector, &BoardInspector::linkPresetApplyRequested, this,
            &BoardWindow::applyLinkPreset);
    connect(m_inspector, &BoardInspector::linkPresetAddRequested, this,
            &BoardWindow::addLinkPreset);
    connect(m_inspector, &BoardInspector::linkPresetContextMenuRequested, this,
            &BoardWindow::showLinkPresetMenu);
    connect(m_inspector, &BoardInspector::linkTextChangeRequested, this,
            &BoardWindow::setLinkText);
    connect(m_inspector, &BoardInspector::linkTextVisibilityChangeRequested, this,
            &BoardWindow::setLinkTextVisible);
    connect(m_inspector, &BoardInspector::linkShapeChangeRequested, this,
            &BoardWindow::setLinkShape);
    connect(m_inspector, &BoardInspector::linkDirectionChangeRequested, this,
            &BoardWindow::setLinkDirection);
    connect(m_inspector, &BoardInspector::linkColorChangeRequested, this,
            &BoardWindow::setLinkColor);
    connect(m_inspector, &BoardInspector::linkColorPickRequested, this,
            &BoardWindow::pickLinkColor);
    connect(m_inspector, &BoardInspector::linkWidthChangeRequested, this,
            &BoardWindow::setLinkWidth);
    connect(m_inspector, &BoardInspector::linkWidthPreviewRequested, this,
            &BoardWindow::previewLinkWidth);
    connect(m_inspector, &BoardInspector::linkWidthEditFinished, this,
            [this](const QString &) { finishLinkWidthPreview(); });
    connect(m_inspector, &BoardInspector::writeBackRequested, this,
            [this](const QString &cardId, BoardWriteBackKind kind) { writeBackCard(cardId, kind); });
    connect(m_inspector, &BoardInspector::openWriteBackRequested, this,
            &BoardWindow::openWriteBack);
    connect(m_inspector, &BoardInspector::openSourceRequested, this,
            &BoardWindow::openSourceCard);
    connect(m_inspector, &BoardInspector::deleteRequested, this, &BoardWindow::deleteSelected);
    connect(m_inspector, &BoardInspector::frameTitleChangeRequested, this,
            [this](const QString &frameId, const QString &title) { setFrameTitle(frameId, title); });
    connect(m_inspector, &BoardInspector::frameColorChangeRequested, this,
            &BoardWindow::setFrameColor);
    connect(m_inspector, &BoardInspector::frameColorPickRequested, this,
            &BoardWindow::pickFrameColor);
    connect(m_inspector, &BoardInspector::frameResizeRequested, this,
            &BoardWindow::resizeFrameDialog);
    connect(m_inspector, &BoardInspector::cardActivated, this,
            &BoardWindow::selectCardAndCenter);
    connect(m_inspector, &BoardInspector::collapseRequested, this, [this]() {
        QTimer::singleShot(0, this, [this]() { setInspectorExpanded(false); });
    });
    return m_inspector;
}

void BoardWindow::setRailExpanded(bool expanded)
{
    if (m_railExpanded == expanded) {
        return;
    }
    QPoint anchorPoint;
    const QPointF anchorScene = boardAnchorScene(&anchorPoint);
    if (m_view != nullptr) {
        m_view->cancelInteraction();
    }
    m_railExpanded = expanded;
    if (m_railPanel != nullptr) {
        m_railPanel->setVisible(expanded);
    }
    if (m_railReopen != nullptr) {
        m_railReopen->setVisible(!expanded);
    }
    if (layout() != nullptr) {
        layout()->activate();
    }
    restoreBoardAnchor(anchorScene, anchorPoint);
    positionPanelReopenButtons();
}

void BoardWindow::setInspectorExpanded(bool expanded)
{
    if (m_inspectorExpanded == expanded) {
        return;
    }
    QPoint anchorPoint;
    const QPointF anchorScene = boardAnchorScene(&anchorPoint);
    if (m_view != nullptr) {
        m_view->cancelInteraction();
    }
    m_inspectorExpanded = expanded;
    if (m_inspector != nullptr) {
        m_inspector->setVisible(expanded);
    }
    if (m_inspectorReopen != nullptr) {
        m_inspectorReopen->setVisible(!expanded);
    }
    if (layout() != nullptr) {
        layout()->activate();
    }
    restoreBoardAnchor(anchorScene, anchorPoint);
    positionPanelReopenButtons();
    if (expanded) {
        // 收起期间选中项/卡表都可能变过：再显示时按当前一份 feed 重挂一次。
        refreshInspector();
    }
}

void BoardWindow::positionPanelReopenButtons()
{
    if (m_view == nullptr) {
        return;
    }
    constexpr int kMargin = 10;
    if (m_railReopen != nullptr && m_railReopen->isVisible()) {
        m_railReopen->move(kMargin, kMargin);
        m_railReopen->raise();
    }
    if (m_inspectorReopen != nullptr && m_inspectorReopen->isVisible()) {
        m_inspectorReopen->move(m_view->width() - m_inspectorReopen->width() - kMargin, kMargin);
        m_inspectorReopen->raise();
    }
}

QPointF BoardWindow::boardAnchorScene(QPoint *windowPoint) const
{
    if (m_view == nullptr || m_view->viewport() == nullptr) {
        if (windowPoint != nullptr) {
            *windowPoint = QPoint();
        }
        return QPointF();
    }
    const QPoint global = mapToGlobal(rect().center());
    if (windowPoint != nullptr) {
        *windowPoint = global;
    }
    return m_view->mapToScene(m_view->viewport()->mapFromGlobal(global));
}

void BoardWindow::restoreBoardAnchor(const QPointF &scenePoint, const QPoint &windowPoint)
{
    if (m_view == nullptr || m_view->viewport() == nullptr) {
        return;
    }
    const QPoint now = m_view->viewport()->mapToGlobal(m_view->mapFromScene(scenePoint));
    const QPoint delta = now - windowPoint;
    if (delta.isNull()) {
        return;
    }
    // 滚动条加 = 内容向左/上；这里把内容推回原来的屏幕位置。
    QScrollBar *horizontal = m_view->horizontalScrollBar();
    QScrollBar *vertical = m_view->verticalScrollBar();
    horizontal->setValue(horizontal->value() + delta.x());
    vertical->setValue(vertical->value() + delta.y());
}


void BoardWindow::loadDocument()
{
    m_loadError.clear();
    const BoardLoadResult result = m_store.load(m_goalId);
    if (!result.ok) {
        m_loadError = result.error;
        return;
    }
    m_document = result.document;
    m_sourceSignature = 0; // 新板/新目录：下一次来源刷新必须整份走一遍
    rebuildCardIndex();
    m_history.clear();
    m_scene->setDocument(m_document);
    if (!result.found) {
        m_needsTemplate = true;
        setSaveStatus(QStringLiteral("新板"));
        updateHistoryButtons();
        refreshFromSources();
        return;
    }
    m_loaded = true;
    setSaveStatus(QStringLiteral("已保存"));
    updateHistoryButtons();
    if (m_templateButton != nullptr) {
        m_templateButton->setEnabled(true);
    }
    refreshFromSources();
}

void BoardWindow::scheduleSourceRefresh()
{
    if (m_sourceRefreshTimer != nullptr) {
        m_sourceRefreshTimer->start();
    }
}

void BoardWindow::refreshFromSources()
{
    if (m_rail == nullptr || m_scene == nullptr || m_context.goals == nullptr) {
        return;
    }
    m_sourceRefreshPending = false;
    if (!m_boundPath.matches(m_context.dataPath)) {
        // 数据目录换了：先把旧板存回旧目录，再按新目录重载（旧路径的板不复制）。
        rebindDataPath();
        return;
    }
    m_scene->setDataPath(m_context.dataPath);

    GoalRepository::Snapshot snapshot = m_context.goals->snapshot();
    if (!snapshot.isValid()) {
        // 读失败不是删除：保留每张卡的快照，只把状态标成“暂时读不到”。
        if (!m_gestureActive) {
            // 来源刷新不是用户的板编辑；别把它折进一个挂起的手势补丁。
            flushHistory();
        }
        m_sourceNotice = QStringLiteral("来源暂时读不到；卡片保留最后一次看到的内容。");
        m_rail->setNotice(m_sourceNotice);
        QSet<QString> changedCards;
        bool mediaChanged = false;
        for (BoardCard &card : m_document.cards) {
            if (card.kind == BoardCardKind::Note) {
                continue;
            }
            boardMarkSourceState(card, BoardSourceState::Unavailable);
            if (BoardCardItem *item = m_scene->cardItem(card.id)) {
                item->setCard(card);
                changedCards.insert(card.id);
                mediaChanged = mediaChanged
                    || boardMediaRoleOf(card) != BoardMediaRole::None;
            }
        }
        if (!changedCards.isEmpty()) {
            m_scene->cardsGeometryChanged(changedCards);
        }
        BoardRefresh refresh;
        refresh.changedCards = changedCards;
        refresh.mediaDirty = mediaChanged;
        refreshDerivedFacts(refresh);
        return;
    }

    // 来源栏只要“板目标 + 直接子目标”；板上钉住的子目标卡再按 id 单独取。
    // 两者都不把整棵树装成 GoalRow（扁平结果的 parentId 刻意留空，按 DFS depth 取）。
    const QVector<TimelineEntrySnapshot> entries = snapshot.timeline(m_goalId);
    const QVector<GoalRow> railGoals = snapshot.goalWithDirectChildren(m_goalId);
    QSet<QString> pinnedGoalIds;
    for (const BoardCard &card : m_document.cards) {
        if (card.kind == BoardCardKind::Goal && !card.sourceGoalId.isEmpty()) {
            pinnedGoalIds.insert(card.sourceGoalId);
        }
    }
    const QVector<GoalRow> pinnedGoals = snapshot.goalRowsFor(pinnedGoalIds);
    const quint64 signature =
        boardSourceSignature(entries, railGoals, pinnedGoals, m_goalId);

    // 成功读到内容：先把上一次的失败提示收掉。
    m_sourceNotice.clear();
    m_rail->setNotice(QString());
    if (signature == m_sourceSignature) {
        // goals.json 变了，但这一块板的来源没变：不重扫卡、不重置来源栏/滚动。
        // 附件文件本身的变化不挂在这条事件上；等下一次来源变化或重开板再量。
        return;
    }
    m_sourceSignature = signature;

    if (!m_gestureActive) {
        // 来源刷新不是用户的板编辑；别把它折进一个挂起的手势补丁。
        flushHistory();
    }
    // 这一轮的文件事实只量一次：来源卡、时长文案与媒体运行时共用（ADR-0052 / 架构审查 07）。
    // 作用域退出即清，下一轮重新量——文件刚被删 / 刚被重新定位，下一轮就该看见。
    attachment_file_facts::RoundFacts::Scope fileFactsRound{m_fileFactsRound};
    m_entries = entries;
    m_goalRows = railGoals;
    m_pinnedGoalRows.clear();
    m_pinnedGoalRows.reserve(pinnedGoals.size());
    for (const GoalRow &row : pinnedGoals) {
        m_pinnedGoalRows.insert(row.id, row);
    }

    QHash<QString, int> entryIndex;
    entryIndex.reserve(m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        if (!m_entries.at(i).id.isEmpty()) {
            entryIndex.insert(m_entries.at(i).id, i);
        }
    }

    QSet<QString> changedCards;
    bool mediaChanged = false;
    for (BoardCard &card : m_document.cards) {
        bool cardChanged = false;
        switch (card.kind) {
        case BoardCardKind::Note:
            continue;
        case BoardCardKind::Entry: {
            const auto found = entryIndex.constFind(card.sourceEntryId);
            if (found != entryIndex.constEnd()) {
                cardChanged = boardApplyEntry(card, m_entries.at(found.value()));
            } else if (card.sourceState != BoardSourceState::Deleted) {
                boardMarkSourceState(card, BoardSourceState::Deleted);
                cardChanged = true;
            }
            break;
        }
        case BoardCardKind::Attachment: {
            const bool hasPath = !card.sourcePath.isEmpty();
            const QString fullPath =
                hasPath ? attachment_store::attachmentFullPath(m_context.dataPath, card.sourcePath)
                        : QString();
            const attachment_file_facts::Facts facts =
                hasPath ? m_fileFactsRound.get(fullPath) : attachment_file_facts::missing();
            const bool exists = hasPath && facts.exists;
            const QString duration =
                hasPath ? attachmentDurationText(card.sourceKind, fullPath, facts) : QString();
            cardChanged = boardApplyAttachment(card, exists, duration);
            break;
        }
        case BoardCardKind::Goal: {
            const auto found = m_pinnedGoalRows.constFind(card.sourceGoalId);
            if (found != m_pinnedGoalRows.constEnd()) {
                const GoalRow &row = found.value();
                cardChanged = boardApplyGoal(card, row,
                                             formatDurationShort(row.elapsedWithChildren));
            } else if (card.sourceState != BoardSourceState::Deleted) {
                boardMarkSourceState(card, BoardSourceState::Deleted);
                cardChanged = true;
            }
            break;
        }
        }
        if (!cardChanged) {
            continue;
        }
        // **就地更新**：不重建场景、不 setPos、不碰正在编辑的编辑器。
        if (BoardCardItem *item = m_scene->cardItem(card.id)) {
            item->setCard(card);
            changedCards.insert(card.id);
            mediaChanged = mediaChanged || boardMediaRoleOf(card) != BoardMediaRole::None;
        }
    }
    if (!changedCards.isEmpty()) {
        m_scene->cardsGeometryChanged(changedCards);
    }
    // 来源删掉 / 附件文件丢了：正在播的那一条停掉（票 06）。撤销把源拿回来只是重画卡片，
    // 这里不做任何恢复——模型停在 `NoMedia`，用户要听再点。
    // `setSources` 必须在收尾之前：来源栏的“已在板上”按这一份来源算。
    m_rail->setSources(m_entries, m_goalRows, m_goalId);
    BoardRefresh refresh;
    refresh.changedCards = changedCards;
    refresh.mediaDirty = mediaChanged;
    refreshDerivedFacts(refresh);
    // **这一拍不落盘**：`saveNow()` 会 `syncDocumentFromItems()`，那会提交并拆掉
    // 用户正在编辑的便签。引用状态本来就会在下次打开时按 goals.json 重新算出来；
    // 关窗/下一次正常保存时自然写回，所以活引用不能顺手触发一次保存。
}

bool BoardWindow::prepareLeavingDataPath()
{
    // 没有载入成功的板 / 已明确放弃：没有旧板要存，验证直接通过。
    if (!m_loaded || m_discardOnClose) {
        return m_boundPath.prepareLeaving(m_loaded, m_discardOnClose, {});
    }
    // 编辑器里还没点“保存”的草稿也要算进这次保存，否则切走就丢了。
    commitActiveEditor();
    if (!m_boundPath.prepareLeaving(true, false, [this]() { return saveNow(); })) {
        MessageBoxWindow::information(
            this, QStringLiteral("切换数据目录前保存失败"),
            QStringLiteral("旧板没有保存成功，仍停在原数据目录；请先处理保存问题再切换。\n\n%1")
                .arg(m_lastSaveError.isEmpty() ? QStringLiteral("未知错误")
                                               : m_lastSaveError),
            QStringLiteral("确定"), 360);
        return false;
    }
    return true;
}

void BoardWindow::rebindDataPath()
{
    const QString newPath = m_context.dataPath;
    if (newPath.isEmpty() || m_boundPath.matches(newPath)) {
        return;
    }
    // 正常路径：AppContext 的换目录事务已经通过守卫存过旧板（`prepareLeavingDataPath`），
    // 这里不再保存第二次。只有绕过守卫的旧入口（探针 / 直接改 context）才走兜底保存。
    if (m_loaded && !m_boundPath.oldBoardSaved()) {
        commitActiveEditor();
        if (!saveNow()) {
            MessageBoxWindow::information(
                this, QStringLiteral("切换数据目录前保存失败"),
                QStringLiteral("旧板没有保存成功，仍停在原数据目录；请先处理保存问题再切换。\n\n%1")
                    .arg(m_lastSaveError.isEmpty() ? QStringLiteral("未知错误")
                                                   : m_lastSaveError),
                QStringLiteral("确定"), 360);
            return;
        }
    }
    if (m_saveTimer != nullptr) {
        m_saveTimer->stop();
    }
    m_boundPath.commit(newPath);
    m_store.setDataPath(newPath);
    m_scene->setDataPath(newPath);
    m_loaded = false;
    m_loadError.clear();
    m_needsTemplate = false;
    BoardDocument empty;
    empty.goalId = m_goalId;
    m_document = empty;
    m_scene->setDocument(m_document);
    // 切数据目录：停播与清 source 已由 `AppContext::applyDataPath()` 做掉；这里让运行时
    // 按空板重算一次（浮层从旧卡上摘下来并隐藏）。
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->documentChanged(m_document, newPath, &m_fileFactsRound);
    }
    m_history.clear();
    updateHistoryButtons();

    // 端口在构造时已经装好（只捕获 this），换数据目录不重接线。
    loadDocument();
    if (!m_loadError.isEmpty()) {
        MessageBoxWindow::information(
            this, QStringLiteral("分析板读不出来"),
            QStringLiteral("新数据目录里的板文件没有加载：\n\n%1").arg(m_loadError),
            QStringLiteral("确定"), 320);
        QTimer::singleShot(0, this, &QWidget::close);
        return;
    }
    if (m_needsTemplate) {
        QTimer::singleShot(0, this, &BoardWindow::chooseTemplateIfNeeded);
    }
    m_fitDone = false;
    QTimer::singleShot(0, this, &BoardWindow::showInitialView);
    showBoardHint(QStringLiteral("数据目录已切换，板已按新路径重载"));
}

void BoardWindow::updateRailOnBoard()
{
    if (m_rail == nullptr) {
        return;
    }
    QSet<QString> keys;
    for (const BoardCard &card : m_document.cards) {
        const QString key = boardCardSourceKey(card);
        if (!key.isEmpty()) {
            keys.insert(key);
        }
    }
    m_rail->setOnBoardKeys(keys);
}

QString BoardWindow::attachmentDurationText(int kind, const QString &fullPath,
                                            const attachment_file_facts::Facts &facts) const
{
    if (m_mediaCacheLease == nullptr || fullPath.isEmpty() || !facts.exists) {
        return QString();
    }
    if (kind != AttachmentKind::kVideo && kind != AttachmentKind::kVoice) {
        return QString();
    }
    const qint64 milliseconds = m_mediaCacheLease->facts.durationMs(fullPath);
    return milliseconds >= 0 ? formatMediaTime(milliseconds) : QString();
}

void BoardWindow::toggleBoardMedia(const QString &cardId)
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->toggleCard(cardId);
    }
}

void BoardWindow::seekBoardMedia(const QString &cardId, qint64 positionMs)
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->seekVoice(cardId, positionMs);
    }
}

void BoardWindow::toggleCurrentPlayback()
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->toggleCurrent();
    }
}

void BoardWindow::stopBoardVideo()
{
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->stop();
    }
}

const TimelineEntrySnapshot *BoardWindow::entryById(const QString &entryId) const
{
    if (entryId.isEmpty()) {
        return nullptr;
    }
    for (const TimelineEntrySnapshot &entry : m_entries) {
        if (entry.id == entryId) {
            return &entry;
        }
    }
    return nullptr;
}

const GoalRow *BoardWindow::goalRowById(const QString &goalId) const
{
    if (goalId.isEmpty()) {
        return nullptr;
    }
    for (const GoalRow &row : m_goalRows) {
        if (row.id == goalId) {
            return &row;
        }
    }
    // 板上的子目标卡可能钉得比“直接子目标”更深：按 id 单独取的那一份。
    const auto pinned = m_pinnedGoalRows.constFind(goalId);
    if (pinned != m_pinnedGoalRows.constEnd()) {
        return &pinned.value();
    }
    return nullptr;
}

QPointF BoardWindow::viewCenterScene() const
{
    if (m_view == nullptr) {
        return QPointF();
    }
    return m_view->mapToScene(m_view->viewport()->rect().center());
}


void BoardWindow::addSourceAt(const BoardSourceRef &ref, const QPointF &scenePos)
{
    if (!m_loaded) {
        return;
    }
    if (const BoardCard *existing = boardCardForSource(m_document, ref)) {
        if (BoardCardItem *item = m_scene->cardItem(existing->id)) {
            m_view->centerOn(item->scenePos() + item->boundingRect().center());
            m_scene->clearSelection();
            item->setSelected(true);
        }
        return;
    }

    const qreal width = 240.0;
    const qreal height = 92.0;
    const QRectF rect(boardSnapToGrid(QPointF(scenePos.x() - width / 2.0,
                                              scenePos.y() - height / 2.0)),
                      QSizeF(width, height));

    BoardCard card;
    switch (ref.kind) {
    case BoardCardKind::Entry: {
        const TimelineEntrySnapshot *entry = entryById(ref.entryId);
        if (entry == nullptr) {
            refreshFromSources();
            entry = entryById(ref.entryId);
        }
        if (entry == nullptr) {
            return;
        }
        card = boardEntryCard(m_goalId, *entry, rect);
        break;
    }
    case BoardCardKind::Attachment: {
        const bool hasPath = !ref.path.isEmpty();
        const QString fullPath =
            hasPath ? attachment_store::attachmentFullPath(m_context.dataPath, ref.path)
                    : QString();
        const attachment_file_facts::Facts facts =
            hasPath ? m_fileFactsRound.get(fullPath) : attachment_file_facts::missing();
        const bool exists = hasPath && facts.exists;
        card = boardAttachmentCard(
            m_goalId, ref, exists,
            hasPath ? attachmentDurationText(ref.sourceKind, fullPath, facts) : QString(), rect);
        break;
    }
    case BoardCardKind::Goal: {
        const GoalRow *row = goalRowById(ref.goalId);
        if (row == nullptr) {
            refreshFromSources();
            row = goalRowById(ref.goalId);
        }
        if (row == nullptr) {
            return;
        }
        card = boardGoalCard(m_goalId, *row, formatDurationShort(row->elapsedWithChildren), rect);
        break;
    }
    case BoardCardKind::Note:
        return;
    }

    pushUndo();
    m_edit.addCard(card);
    if (BoardCardItem *item = m_scene->cardItem(card.id)) {
        m_scene->clearSelection();
        item->setSelected(true);
    }
    scheduleSave();
}

void BoardWindow::openSourceCard(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr) {
        return;
    }
    if (card->kind == BoardCardKind::Entry) {
        emit timelineRequested(card->sourceGoalId.isEmpty() ? m_goalId : card->sourceGoalId);
        return;
    }
    if (card->kind == BoardCardKind::Attachment
        && card->sourceKind == AttachmentKind::kImage) {
        // 双击图片卡 / 右键「查看原图」：独立图片查看窗自己按原图质量解码（窗口先上屏，
        // 解码在工作线程），与时间线附件区打开的是同一扇窗。
        const QString path =
            attachment_store::attachmentFullPath(m_context.dataPath, card->sourcePath);
        if (path.isEmpty() || !ImageViewerWindow::canOpenPath(path)) {
            showBoardHint(QStringLiteral("原图文件找不到了，无法查看"));
            return;
        }
        auto *viewer = new ImageViewerWindow(path, m_context.dataPath, card->sourcePath, this);
        viewer->setAttribute(Qt::WA_DeleteOnClose);
        viewer->show();
        viewer->raise();
        return;
    }
    if (card->kind == BoardCardKind::Attachment
        && card->sourceKind != AttachmentKind::kVideo
        && card->sourceKind != AttachmentKind::kVoice) {
        // 其余格式（文档 / 压缩包 / 挑进来的音频等）：与时间线里那一行一致，交给系统默认程序。
        const QString path =
            attachment_store::attachmentFullPath(m_context.dataPath, card->sourcePath);
        if (path.isEmpty() || !attachment_file_facts::measure(path).exists) {
            showBoardHint(QStringLiteral("文件找不到了，无法打开"));
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
            showBoardHint(QStringLiteral("没有打开它的程序"));
        }
        return;
    }
    if (card->kind == BoardCardKind::Attachment
        && card->sourceKind == AttachmentKind::kVideo) {
        // 双击视频卡仍然"打开来源"：独立视频窗接管同一个播放模型（04），板内浮层随之让位。
        const QString path = boardMediaAbsolutePath(*card, m_context.dataPath);
        if (!path.isEmpty()) {
            auto *player = new VideoPlayerWindow(path, this, m_context.playback);
            player->setAttribute(Qt::WA_DeleteOnClose);
            player->show();
            player->raise();
            // 独立窗接管了画面出口（owner 也换成了它），板内那层要当场让位：
            // attachVideoHost 本身不发 changed，不补这一拍会留一张停住的帧在卡上。
            if (m_mediaRuntime != nullptr) {
                m_mediaRuntime->refresh();
            }
        }
        return;
    }
    if (card->kind == BoardCardKind::Attachment
        && card->sourceKind == AttachmentKind::kVoice) {
        // 首版不做板内播放：交给目标页打开/抬起该目标的时间线窗。
        emit timelineRequested(m_goalId);
    }
}

void BoardWindow::revealAttachmentCard(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Attachment) {
        return;
    }
    const QString path = attachment_store::attachmentFullPath(m_context.dataPath, card->sourcePath);
    attachment_row_chassis::revealInFolder(this, path, false);
}

void BoardWindow::copyAttachmentCardPath(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Attachment) {
        return;
    }
    const QString path = attachment_store::attachmentFullPath(m_context.dataPath, card->sourcePath);
    if (!path.isEmpty()) {
        attachment_row_chassis::copyPathToClipboard(path);
    }
}

void BoardWindow::relocateAttachmentCard(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Attachment) {
        return;
    }
    const QString current = attachment_store::attachmentFullPath(m_context.dataPath, card->sourcePath);
    const QString newPath = QFileDialog::getOpenFileName(
        this, QStringLiteral("重新定位附件：%1").arg(boardAttachmentFileName(card->sourcePath)),
        QDir::toNativeSeparators(QFileInfo(current).absolutePath()),
        QStringLiteral("所有文件 (*.*)"));
    if (newPath.isEmpty()) {
        return;
    }
    // 这是板上的**引用路径**：只改这张卡，不替用户去改时间线条目（板卡不绑某一条记录）。
    BoardCard edited = *card;
    edited.sourcePath = QDir::cleanPath(newPath);
    const attachment_file_facts::Facts facts =
        attachment_file_facts::measure(edited.sourcePath);
    const QString duration =
        attachmentDurationText(edited.sourceKind, edited.sourcePath, facts);
    boardApplyAttachment(edited, facts.exists, duration);
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::keepCardAsNote(const QString &cardId)
{
    if (cardById(cardId) == nullptr) {
        return;
    }
    pushUndo();
    const BoardCard *existing = cardById(cardId);
    if (existing == nullptr || existing->kind == BoardCardKind::Note) {
        return;
    }
    m_edit.updateCard(boardCardKeptAsNote(*existing));
    scheduleSave();
}

void BoardWindow::deleteCardById(const QString &cardId)
{
    if (cardById(cardId) == nullptr) {
        return;
    }
    pushUndo();
    m_edit.deleteCards(QSet<QString>{cardId});
    scheduleSave();
}

void BoardWindow::showCardMenu(const QString &cardId, const QPoint &globalPos)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr) {
        return;
    }
    MenuPanel menu(this, board_type::kControl, true);
    // 附件卡：菜单首项与时间线附件行一致——先能打开文件，再是目录/路径，丢了的才多“重新定位”。
    // 时间线那行还有“从条目移除”；板卡不绑具体某一条时间线记录（同一路径可能出现在多条记录里），
    // 所以板上对应的破坏性动作仍是末尾的“删除卡片”。
    QAction *open = nullptr;
    QAction *reveal = nullptr;
    QAction *copyPath = nullptr;
    QAction *relocate = nullptr;
    const bool attachmentCard = card->kind == BoardCardKind::Attachment;
    const bool imageCard = attachmentCard && card->sourceKind == AttachmentKind::kImage;
    if (attachmentCard) {
        const bool mediaCard = imageCard || card->sourceKind == AttachmentKind::kVideo
            || card->sourceKind == AttachmentKind::kVoice;
        open = menu.addAction(imageCard ? QStringLiteral("查看原图")
                                       : mediaCard ? QStringLiteral("打开来源")
                                                   : QStringLiteral("打开"));
        reveal = menu.addAction(QStringLiteral("打开所在目录"));
        copyPath = menu.addAction(QStringLiteral("复制路径"));
        if (card->sourceState == BoardSourceState::MissingFile) {
            relocate = menu.addAction(QStringLiteral("重新定位"));
        }
        menu.addSeparator();
    }

    QHash<QAction *, BoardCardRole> roleActions;
    if (card->kind == BoardCardKind::Note) {
        auto *roleMenu = new MenuPanel(&menu, board_type::kControl);
        roleMenu->setTitle(QStringLiteral("类型"));
        for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                         BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                         BoardCardRole::Action}) {
            QString label = boardCardRoleLabel(role);
            if (card->role == role) {
                // MenuPanel 不占指示器列（菜单没有勾选列），当前类型用前缀标出来。
                label = QStringLiteral("✓ %1").arg(label);
            }
            roleActions.insert(roleMenu->addAction(label), role);
        }
        menu.addMenu(roleMenu);
    }
    QHash<QAction *, bool> linkActions;
    auto *linkMenu = new MenuPanel(&menu, board_type::kControl);
    linkMenu->setTitle(QStringLiteral("连线"));
    // 创建时只选方向；文本（支持 / 反驳 / 相关 / 导致或自定义）在选中线后改。
    linkActions.insert(linkMenu->addAction(QStringLiteral("单向连线")), false);
    linkActions.insert(linkMenu->addAction(QStringLiteral("双向连线")), true);
    menu.addMenu(linkMenu);
    if (card->kind == BoardCardKind::Note) {
        menu.addSeparator();
    }

    QAction *writeDecision = nullptr;
    QAction *writeSubGoal = nullptr;
    QAction *writeProcess = nullptr;
    QAction *openWritten = nullptr;
    if (card->kind == BoardCardKind::Note) {
        if (card->role == BoardCardRole::Conclusion) {
            writeDecision = menu.addAction(QStringLiteral("存为决策"));
        } else if (card->role == BoardCardRole::Action) {
            writeSubGoal = menu.addAction(QStringLiteral("建为子目标"));
        }
        if (card->role == BoardCardRole::Note || card->role == BoardCardRole::Hypothesis
            || card->role == BoardCardRole::Conclusion) {
            writeProcess = menu.addAction(QStringLiteral("插入到过程分析"));
        }
        if (card->writeBack.kind != BoardWriteBackKind::None) {
            openWritten = menu.addAction(QStringLiteral("打开已写入"));
        }
    }

    // 附件卡的“打开”已经在最上面（与时间线附件行的顺序一致）；这里只剩记录卡。
    if (card->kind == BoardCardKind::Entry) {
        open = menu.addAction(QStringLiteral("打开来源"));
    }
    QAction *keep = nullptr;
    if (card->kind != BoardCardKind::Note && card->sourceState != BoardSourceState::Live) {
        keep = menu.addAction(QStringLiteral("保留为便签"));
    }
    QAction *autoHeight = nullptr;
    if (card->fixedSize) {
        autoHeight = menu.addAction(QStringLiteral("恢复随内容调整高度"));
    }
    QAction *toggleText = nullptr;
    if (!card->text.trimmed().isEmpty() || !card->snapshot.text.trimmed().isEmpty()) {
        toggleText = menu.addAction(card->expanded ? QStringLiteral("收起正文")
                                                   : QStringLiteral("展开全文"));
    }
    menu.addSeparator();
    QAction *remove = menu.addAction(QStringLiteral("删除卡片"));

    QAction *chosen = menu.exec(globalPos);
    if (chosen == nullptr) {
        return;
    }
    if (roleActions.contains(chosen)) {
        setCardRole(cardId, roleActions.value(chosen));
    } else if (linkActions.contains(chosen)) {
        beginLink(cardId, linkActions.value(chosen));
    } else if (chosen == writeDecision) {
        writeBackCard(cardId, BoardWriteBackKind::Decision);
    } else if (chosen == writeSubGoal) {
        writeBackCard(cardId, BoardWriteBackKind::SubGoal);
    } else if (chosen == writeProcess) {
        writeBackCard(cardId, BoardWriteBackKind::ProcessAnalysis);
    } else if (chosen == openWritten) {
        openWriteBack(cardId);
    } else if (chosen == open) {
        openSourceCard(cardId);
    } else if (chosen == reveal) {
        revealAttachmentCard(cardId);
    } else if (chosen == copyPath) {
        copyAttachmentCardPath(cardId);
    } else if (chosen == relocate) {
        relocateAttachmentCard(cardId);
    } else if (chosen == keep) {
        keepCardAsNote(cardId);
    } else if (chosen == autoHeight) {
        restoreCardAutoHeight(cardId);
    } else if (chosen == toggleText) {
        toggleCardExpanded(cardId);
    } else if (chosen == remove) {
        deleteCardById(cardId);
    }
}

void BoardWindow::toggleCardExpanded(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr) {
        return;
    }
    BoardCard edited = *card;
    edited.expanded = !edited.expanded;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::restoreCardAutoHeight(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || !card->fixedSize) {
        return;
    }
    BoardCard edited = *card;
    edited.fixedSize = false;
    pushUndo();
    m_edit.updateCard(edited);
    if (BoardCardItem *item = m_scene->cardItem(cardId)) {
        const BoardCard *current = cardById(cardId);
        if (current != nullptr) {
            BoardCard sized = *current;
        // 自动高度是场景量出来的：立刻写回模型，下一次适应/保存用的是真的高度。
        sized.rect.setHeight(item->boundingRect().height());
    m_edit.updateCard(sized);
        }
    }
    scheduleSave();
}

void BoardWindow::applyWriteBackToHistory(const QString &cardId, const BoardWriteBack &writeBack)
{
    // 写回是目标数据，板的撤销**不覆盖**它：历史补丁里的同一张卡同步带上凭据，
    // 这样用户撤销一次移动/改字不会把「已写入」徽标抹掉（ADR-0099）。
    m_history.updateWriteBack(cardId, writeBack);
}

void BoardWindow::writeBackCard(const QString &cardId, BoardWriteBackKind kind, bool askConfirm)
{
    commitActiveEditor();
    syncDocumentFromItems();
    flushHistory();
    const BoardCard *card = cardById(cardId);
    if (card == nullptr) {
        return;
    }

    // 准入先问一句（不 Ready 就不要弹确认框）；真正的写回会再验一次同一条规则。
    const BoardWriteBackResult::Status ready = boardWriteBackReady(*card, kind);
    if (ready == BoardWriteBackResult::Status::EmptyText) {
        MessageBoxWindow::information(this, QStringLiteral("先写一句"),
                                     QStringLiteral("这张卡还没有文字，写回会是一条空记录。"));
        return;
    }
    if (ready != BoardWriteBackResult::Status::Ready) {
        return;
    }

    if (askConfirm) {
        QString preview = card->text.trimmed().simplified();
        if (preview.size() > 48) {
            preview = preview.left(47) + QStringLiteral("…");
        }
        QString message =
            boardWriteBackQuestion(kind, m_goalTitle) + QStringLiteral("\n\n%1").arg(preview);
        if (kind != BoardWriteBackKind::SubGoal) {
            message += QStringLiteral("\n\n只追加，不改旧记录；板上的撤销不覆盖这次写回。");
        }
        if (!ConfirmDialog::ask(this, boardWriteBackTitle(kind), message, QStringLiteral("写回"),
                                320)) {
            return;
        }
    }

    GoalRepositoryWriteSink sink(m_context.goals);
    const BoardWriteBackResult result = boardWriteBack(*card, kind, m_goalId, sink);
    switch (result.status) {
    case BoardWriteBackResult::Status::Written:
        break;
    case BoardWriteBackResult::Status::SessionUnavailable:
        MessageBoxWindow::information(
            this, QStringLiteral("写回失败"),
            QStringLiteral("没能打开目标数据的写会话，目标没有变化。"));
        return;
    case BoardWriteBackResult::Status::Rejected:
        MessageBoxWindow::information(
            this, boardWriteBackTitle(kind),
            result.error.isEmpty() ? QStringLiteral("写回失败，目标没有变化。")
                                   : QStringLiteral("写回失败：%1").arg(result.error));
        return;
    case BoardWriteBackResult::Status::Ready:
    case BoardWriteBackResult::Status::NotCallable:
    case BoardWriteBackResult::Status::EmptyText:
        return;
    }

    applyWriteBackToHistory(cardId, result.writeBack);
    const BoardCard *current = cardById(cardId);
    if (current != nullptr) {
        BoardCard edited = *current;
        edited.text = result.writeBack.text; // 卡面与凭据按同一份 trim 后的正文算
        edited.writeBack = result.writeBack;
        // 写回不是可撤销的板编辑（ADR-0099）：改元素但不动撤销栈。
        m_edit.updateCardWithoutHistory(edited);
    }
    scheduleSave();
    showBoardHint(QStringLiteral("已写入 · %1").arg(result.writeBack.label));
}


void BoardWindow::openWriteBack(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->writeBack.kind == BoardWriteBackKind::None) {
        return;
    }
    switch (card->writeBack.kind) {
    case BoardWriteBackKind::Decision:
        emit timelineRequested(m_goalId);
        break;
    case BoardWriteBackKind::SubGoal:
        emit goalDetailRequested(card->writeBack.targetId.isEmpty() ? m_goalId
                                                                    : card->writeBack.targetId);
        break;
    case BoardWriteBackKind::ProcessAnalysis:
        emit goalDetailRequested(m_goalId);
        break;
    case BoardWriteBackKind::None:
        break;
    }
}

void BoardWindow::refreshInspector()
{
    if (m_inspector == nullptr || !m_inspectorExpanded) {
        return;
    }
    refreshInspector(inspectorSelection());
}

void BoardWindow::refreshInspector(const BoardInspectorSelection &selection)
{
    if (m_inspector == nullptr) {
        return;
    }
    // 收起时不重挂行（选中/搜索仍可能变）；展开那一刻 setInspectorExpanded 会补一次。
    if (!m_inspectorExpanded) {
        return;
    }
    m_inspector->setSelection(selection);
    // 分组/计数已经在 applyBoardFilter() 里由同一份 feed 算好；这里只把结果交给右栏。
    m_inspector->syncContent(m_inspectorFeed,
                             m_scene != nullptr ? int(m_scene->linkItems().size()) : 0);
}

BoardInspectorSelection BoardWindow::inspectorSelection() const
{
    BoardInspectorSelection selection;
    if (m_scene == nullptr) {
        return selection;
    }
    QVector<BoardCardItem *> cards;
    QVector<BoardLinkItem *> links;
    QVector<BoardFrameItem *> frames;
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
            cards.append(card);
            selection.selectedCardIds.append(card->id());
        } else if (auto *link = qgraphicsitem_cast<BoardLinkItem *>(item)) {
            links.append(link);
        } else if (auto *frame = qgraphicsitem_cast<BoardFrameItem *>(item)) {
            frames.append(frame);
        }
    }
    selection.cardCount = cards.size();
    selection.linkCount = links.size();
    selection.frameCount = frames.size();

    if (frames.size() == 1 && cards.isEmpty() && links.isEmpty()) {
        selection.kind = BoardInspectorSelection::Kind::Frame;
        selection.frame = frames.constFirst()->frame();
        return selection;
    }
    if (links.size() == 1 && cards.isEmpty() && frames.isEmpty()) {
        selection.kind = BoardInspectorSelection::Kind::Link;
        selection.link = links.constFirst()->link();
        if (const BoardCard *from = cardById(selection.link.from)) {
            selection.linkFrom = *from;
        }
        if (const BoardCard *to = cardById(selection.link.to)) {
            selection.linkTo = *to;
        }
        return selection;
    }
    if (cards.size() == 1 && frames.isEmpty()) {
        selection.kind = BoardInspectorSelection::Kind::Card;
        selection.card = cards.constFirst()->card();
        return selection;
    }
    if (!cards.isEmpty() || !links.isEmpty() || !frames.isEmpty()) {
        selection.kind = BoardInspectorSelection::Kind::Mixed;
    }
    return selection;
}

void BoardWindow::selectCardAndCenter(const QString &cardId)
{
    BoardCardItem *item = m_scene->cardItem(cardId);
    if (item == nullptr) {
        return;
    }
    if (!item->isVisible()) {
        if (m_searchEdit != nullptr) {
            m_searchEdit->clear();
        }
        // 右栏列表可能来自搜索或类型筛选：先清掉这两层，再定位。
        setRoleFilter(0, false);
        applyBoardFilter(QSet<QString>(), true);
        refreshInspector();
    }
    m_scene->clearSelection();
    item->setSelected(true);
    m_view->centerOn(item->scenePos() + item->boundingRect().center());
    m_view->setFocus(Qt::OtherFocusReason);
}

void BoardWindow::armButtonMenuToggleGuard(QPushButton *button)
{
    if (button == nullptr) {
        return;
    }
    // QMenu::exec() 因“点按钮收起菜单”返回后，按钮的 release 往往还会再发一次
    // clicked，菜单于是立刻又弹出来。布一个很短的口子，让紧随其后的那一次只负责关闭；
    // 下一只独立点击（或过了这个窗口）照常打开。
    m_menuToggleGuardButton = button;
    m_menuToggleGuardUntilMs = QDateTime::currentMSecsSinceEpoch() + 400;
}

bool BoardWindow::consumeButtonMenuToggleGuard(QPushButton *button)
{
    if (button == nullptr || m_menuToggleGuardButton != button) {
        return false;
    }
    const bool fresh = QDateTime::currentMSecsSinceEpoch() <= m_menuToggleGuardUntilMs;
    m_menuToggleGuardButton = nullptr;
    m_menuToggleGuardUntilMs = 0;
    return fresh;
}

void BoardWindow::showTypeFilterMenu()
{
    if (m_typeFilterButton == nullptr) {
        return;
    }
    // 同一只按钮的第二下（QMenu 刚因它收起）只负责关闭，不再重开。
    if (consumeButtonMenuToggleGuard(m_typeFilterButton)) {
        return;
    }

    // 菜单用一个 QWidgetAction 装一排可勾选的行：点行不会关菜单，可以连续多选。
    MenuPanel menu(this, board_type::kControl);
    auto *panel = new QWidget(&menu);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    BoardRoleMask working = m_roleFilter;
    struct Row
    {
        QPushButton *button = nullptr;
        BoardCardRole role = BoardCardRole::Note;
        bool all = false;
    };
    QVector<Row> rows;

    const QColor ink = Theme::color(ThemeColor::TextPrimary);
    const QColor hover = Theme::color(ThemeColor::HoverColor);
    const QString rowStyle =
        QStringLiteral("QPushButton { background:transparent; color:%1; border:none;"
                       " border-radius:5px; padding:0 12px; text-align:left; }"
                       "QPushButton:hover { background:%2; }")
            .arg(ink.name(), hover.name());

    QPixmap checkPix(14, 14);
    checkPix.fill(Qt::transparent);
    {
        QPainter painter(&checkPix);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Theme::color(ThemeColor::AccentColor), 2.0, Qt::SolidLine,
                            Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(QPointF(2.5, 7.5), QPointF(6.0, 11.0));
        painter.drawLine(QPointF(6.0, 11.0), QPointF(11.5, 3.5));
    }
    QPixmap blankPix(14, 14);
    blankPix.fill(Qt::transparent);
    const QIcon mark(checkPix);
    const QIcon blank(blankPix);

    auto refresh = [&rows, &working, &mark, &blank]() {
        for (Row &row : rows) {
            const bool checked = row.all ? working == 0
                                         : (working & boardRoleBit(row.role)) != 0;
            row.button->setIcon(checked ? mark : blank);
            row.button->setText(row.all ? QStringLiteral("全部类型")
                                        : boardCardRoleLabel(row.role));
        }
    };

    auto addRow = [&](const QString &text, BoardCardRole role, bool all) {
        auto *button = new QPushButton(text, panel);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedHeight(32);
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        button->setIconSize(QSize(14, 14));
        button->setStyleSheet(rowStyle);
        board_type::apply(button, board_type::kControl, QFont::Medium);
        layout->addWidget(button);
        rows.append(Row{button, role, all});
        connect(button, &QPushButton::clicked, this,
                [this, &working, &refresh, role, all]() {
                    if (all) {
                        working = 0;
                    } else {
                        working ^= boardRoleBit(role);
                        // 五类都勾上 = 没有筛选（连引用卡一起显示）；不必留一个
                        // “全部便签”的第五种状态。
                        if (working == kAllBoardRolesMask) {
                            working = 0;
                        }
                    }
                    refresh();
                    setRoleFilter(working);
                });
    };

    addRow(QStringLiteral("全部类型"), BoardCardRole::Note, true);
    auto *separatorWrap = new QWidget(panel);
    auto *separatorLayout = new QHBoxLayout(separatorWrap);
    separatorLayout->setContentsMargins(10, 4, 10, 4);
    auto *separator = new QFrame(separatorWrap);
    separator->setFixedHeight(1);
    separator->setStyleSheet(QStringLiteral("background:%1; border:none;")
                                 .arg(Theme::color(ThemeColor::BorderColor).name()));
    separatorLayout->addWidget(separator);
    layout->addWidget(separatorWrap);

    for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                     BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                     BoardCardRole::Action}) {
        addRow(boardCardRoleLabel(role), role, false);
    }
    refresh();

    auto *action = new QWidgetAction(&menu);
    action->setDefaultWidget(panel);
    menu.addAction(action);

    const int popupWidth = qMax(m_typeFilterButton->width(), 168);
    menu.setMinimumWidth(popupWidth);
    const QPoint below =
        m_typeFilterButton->mapToGlobal(QPoint(0, m_typeFilterButton->height() + 4));
    menu.exec(QPoint(below.x() + m_typeFilterButton->width() - popupWidth, below.y()));
    armButtonMenuToggleGuard(m_typeFilterButton);
}

void BoardWindow::setRoleFilter(BoardRoleMask mask, bool apply)
{
    if (m_roleFilter == mask) {
        return;
    }
    m_roleFilter = mask;
    updateTypeFilterButton();
    if (apply) {
        // 保留旧「只看结论/行动」的方便：只选一两类时把它们在右栏展开，
        // 不让人只看到一两个收起的组标题。选得多时留给用户自己点。
        if (m_inspector != nullptr) {
            int selected = 0;
            for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                             BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                             BoardCardRole::Action}) {
                if ((mask & boardRoleBit(role)) != 0) {
                    ++selected;
                }
            }
            if (selected > 0 && selected <= 2) {
                for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                                 BoardCardRole::Hypothesis,
                                                 BoardCardRole::Conclusion,
                                                 BoardCardRole::Action}) {
                    if ((mask & boardRoleBit(role)) != 0) {
                        m_inspector->expandGroup(role);
                    }
                }
            }
        }
        applyBoardFilter(QSet<QString>(), true);
        refreshInspector();
    }
}

void BoardWindow::updateTypeFilterButton()
{
    if (m_typeFilterButton == nullptr) {
        return;
    }
    const bool active = m_roleFilter != 0;
    // 按钮文字固定，「选了哪些」只放在菜单勾选态与 tooltip 里：
    // 文字跟着选择变会让头部按钮左右跳。
    m_typeFilterButton->setToolTip(
        active ? QStringLiteral("当前类型：%1（可多选）").arg(boardRoleFilterLabel(m_roleFilter))
               : QStringLiteral("按卡片类型筛选（可多选）"));
    if (m_typeFilterButton->property("filterActive").toBool() != active) {
        m_typeFilterButton->setProperty("filterActive", active);
        m_typeFilterButton->style()->unpolish(m_typeFilterButton);
        m_typeFilterButton->style()->polish(m_typeFilterButton);
    }
}

void BoardWindow::applyBoardFilter(const QSet<QString> &changedCardIds, bool full)
{
    if (m_scene == nullptr) {
        return;
    }
    const BoardInspectorFilter filter{m_searchEdit != nullptr
                                          ? m_searchEdit->text().trimmed()
                                          : QString(),
                                      m_roleFilter};
    const bool filterChanged = filter != m_inspectorFeed.filter();
    const bool rebuild = full || filterChanged || !m_inspectorFeed.initialized();

    // **唯一一次**算筛选与五组内容；没变就是空转，不变的内容一个卡也不扫。
    m_inspectorFeed.update(m_document.cards, filter,
                           rebuild ? QSet<QString>() : changedCardIds, rebuild);

    if (rebuild) {
        for (BoardCardItem *item : m_scene->cardItems()) {
            const bool show = m_inspectorFeed.cardVisible(item->id());
            if (!show && item->isSelected()) {
                item->setSelected(false);
            }
            item->setVisible(show);
        }
        m_scene->refreshLinkVisibility();
    } else if (!changedCardIds.isEmpty()) {
        for (const QString &id : changedCardIds) {
            BoardCardItem *item = m_scene->cardItem(id);
            if (item == nullptr) {
                continue;
            }
            const bool show = m_inspectorFeed.cardVisible(id);
            if (!show && item->isSelected()) {
                item->setSelected(false);
            }
            item->setVisible(show);
        }
        m_scene->refreshLinkVisibility(changedCardIds);
    }
    for (BoardLinkItem *item : m_scene->linkItems()) {
        if (!item->isVisible() && item->isSelected()) {
            item->setSelected(false);
        }
    }
}

void BoardWindow::setCardRole(const QString &cardId, BoardCardRole role)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note || card->role == role) {
        return;
    }
    BoardCard edited = *card;
    edited.role = role;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setCardText(const QString &cardId, const QString &text)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note || card->text == text) {
        return;
    }
    BoardCard edited = *card;
    edited.text = text;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setCardTextSize(const QString &cardId, int pixelSize)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note) {
        return;
    }
    BoardCard edited = *card;
    // 与模型同一条范围；0 = 跟随主题正文档（标准档），旧文件缺字段也是 0。
    edited.textSize = pixelSize <= 0
        ? 0
        : qBound(kBoardCardMinTextSize, pixelSize, kBoardCardMaxTextSize);
    if (edited.textSize == card->textSize) {
        return;
    }
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setCardTextColor(const QString &cardId, const QColor &color)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note) {
        return;
    }
    BoardCard edited = *card;
    // 无效色 = 「默认」：清空字段，回到主题正文色（暗色主题自动跟着变）。
    edited.textColor = color.isValid() ? color.name(QColor::HexRgb) : QString();
    if (edited.textColor == card->textColor) {
        return;
    }
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::pickCardTextColor(const QString &cardId)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr) {
        return;
    }
    const QColor chosen = QColorDialog::getColor(board_card_style::textInk(*card), this,
                                                 QStringLiteral("文字颜色"));
    if (chosen.isValid()) {
        setCardTextColor(cardId, chosen);
    }
}

void BoardWindow::setCardTextBold(const QString &cardId, bool bold)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note || card->textBold == bold) {
        return;
    }
    BoardCard edited = *card;
    edited.textBold = bold;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setCardTextItalic(const QString &cardId, bool italic)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note
        || card->textItalic == italic) {
        return;
    }
    BoardCard edited = *card;
    edited.textItalic = italic;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setCardTextAlign(const QString &cardId, BoardTextAlign align)
{
    const BoardCard *card = cardById(cardId);
    if (card == nullptr || card->kind != BoardCardKind::Note
        || card->textAlign == align) {
        return;
    }
    BoardCard edited = *card;
    edited.textAlign = align;
    pushUndo();
    m_edit.updateCard(edited);
    scheduleSave();
}

void BoardWindow::setLinkShape(const QString &linkId, BoardLinkShape shape)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr || link->shape == shape) {
        return;
    }
    BoardLink edited = *link;
    QPointF bend;
    if (shape == BoardLinkShape::Manual && link->shape == BoardLinkShape::Curve) {
        // 从自动曲线切到手动：先接住现在的弧度，别让线先跳成一条直线。
        if (BoardLinkItem *item = m_scene != nullptr ? m_scene->linkItem(linkId) : nullptr) {
            bend = item->defaultManualBend();
        } else {
            const BoardCard *from = cardById(link->from);
            const BoardCard *to = cardById(link->to);
            if (from != nullptr && to != nullptr) {
                const QPointF start = boardEdgeAnchor(from->rect, to->rect);
                const QPointF end = boardEdgeAnchor(to->rect, from->rect);
                bend = boardLinkDefaultBend(start, end);
            }
        }
    }
    edited.shape = shape;
    edited.bend = bend;
    pushUndo();
    m_edit.updateLink(edited);
    syncActiveLinkPreset(edited);
    scheduleSave();
}

void BoardWindow::setLinkText(const QString &linkId, const QString &text)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr) {
        return;
    }
    BoardLink edited = *link;
    const QString trimmed = text.trimmed();
    edited.text = trimmed;
    // 输入框里写回四个默认词时仍按类型走：默认文案不存成“自定义”，
    // 这样以后改颜色/方向不会把文本来源弄混。
    for (const BoardLinkKind kind : {BoardLinkKind::Supports, BoardLinkKind::Refutes,
                                     BoardLinkKind::Related, BoardLinkKind::Causes}) {
        if (!trimmed.isEmpty() && trimmed == boardLinkKindLabel(kind)) {
            edited.kind = kind;
            edited.text.clear();
            break;
        }
    }
    if (!edited.presetId.isEmpty()) {
        const BoardLinkPreset *preset = nullptr;
        for (const BoardLinkPreset &candidate : m_linkPresets) {
            if (candidate.id == edited.presetId) {
                preset = &candidate;
                break;
            }
        }
        if (preset == nullptr || boardLinkText(edited) != preset->text) {
            edited.presetId.clear();
        }
    }
    if (edited == *link) {
        return;
    }
    pushUndo();
    m_edit.updateLink(edited);
    scheduleSave();
}

void BoardWindow::setLinkTextVisible(const QString &linkId, bool visible)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr || link->showText == visible) {
        return;
    }
    BoardLink edited = *link;
    edited.showText = visible;
    pushUndo();
    m_edit.updateLink(edited);
    scheduleSave();
}

void BoardWindow::loadLinkPresets()
{
    m_linkPresetPath = QFileInfo(Settings::filePath())
                           .dir()
                           .filePath(QStringLiteral("board-link-presets.json"));
    const BoardLinkPresetLoadResult loaded = loadBoardLinkPresets(m_linkPresetPath);
    m_linkPresets = loaded.ok ? loaded.presets : defaultBoardLinkPresets();
    if (!loaded.ok) {
        showBoardHint(QStringLiteral("连线预设读取失败，已使用默认预设"));
    }
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::saveLinkPresets()
{
    QString error;
    if (!saveBoardLinkPresets(m_linkPresetPath, m_linkPresets, &error)) {
        showBoardHint(QStringLiteral("连线预设保存失败：%1").arg(error));
    }
}

void BoardWindow::applyLinkPreset(const QString &linkId, const QString &presetId)
{
    BoardLink *link = m_document.link(linkId);
    const BoardLinkPreset *preset = nullptr;
    for (const BoardLinkPreset &candidate : m_linkPresets) {
        if (candidate.id == presetId) {
            preset = &candidate;
            break;
        }
    }
    if (link == nullptr || preset == nullptr) {
        return;
    }

    BoardLink edited = *link;
    if (!preset->showText) {
        edited.text = preset->text;
        edited.showText = false;
    } else if (preset->text == boardLinkKindLabel(preset->kind)) {
        // 文本就是该类型的默认词时不存自定义文本；这样“支持”的颜色/线型仍由 kind 兜底。
        edited.text.clear();
        edited.showText = true;
    } else {
        edited.text = preset->text;
        edited.showText = true;
    }
    edited.kind = preset->kind;
    edited.presetId = preset->id;
    edited.color = preset->color;
    edited.width = qBound(kBoardLinkMinWidth, preset->width, kBoardLinkMaxWidth);
    const bool becomingManual = preset->shape == BoardLinkShape::Manual
        && link->shape != BoardLinkShape::Manual;
    edited.shape = preset->shape;
    if (becomingManual) {
        // 从自动曲线切手动时接住当前弧度，线不会先跳成一条直线。
        if (BoardLinkItem *item = m_scene != nullptr ? m_scene->linkItem(linkId) : nullptr) {
            edited.bend = item->defaultManualBend();
        } else {
            const BoardCard *from = cardById(link->from);
            const BoardCard *to = cardById(link->to);
            if (from != nullptr && to != nullptr) {
                const QPointF start = boardEdgeAnchor(from->rect, to->rect);
                const QPointF end = boardEdgeAnchor(to->rect, from->rect);
                edited.bend = boardLinkDefaultBend(start, end);
            }
        }
    } else if (preset->shape != BoardLinkShape::Manual) {
        edited.bend = QPointF();
    }
    if (edited == *link) {
        return;
    }
    pushUndo();
    m_edit.updateLink(edited);
    scheduleSave();
}

void BoardWindow::syncActiveLinkPreset(const BoardLink &link)
{
    if (link.presetId.isEmpty()) {
        return;
    }
    int index = -1;
    for (int i = 0; i < m_linkPresets.size(); ++i) {
        if (m_linkPresets.at(i).id == link.presetId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return;
    }
    BoardLinkPreset &preset = m_linkPresets[index];
    const QString color = link.color.isEmpty() ? boardLinkKindColorHex(link.kind)
                                               : link.color;
    if (preset.kind == link.kind
        && preset.color.compare(color, Qt::CaseInsensitive) == 0
        && qAbs(preset.width - link.width) < 0.001
        && preset.shape == link.shape) {
        return;
    }
    preset.kind = link.kind;
    preset.color = color;
    preset.width = link.width;
    preset.shape = link.shape;
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::resetLinkPreset(const QString &presetId)
{
    int index = -1;
    for (int i = 0; i < m_linkPresets.size(); ++i) {
        if (m_linkPresets.at(i).id == presetId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return;
    }
    BoardLinkPreset &preset = m_linkPresets[index];
    preset.color = preset.defaultColor.isEmpty() ? preset.color : preset.defaultColor;
    preset.width = preset.defaultWidth;
    preset.shape = preset.defaultShape;
    preset.kind = preset.defaultKind;
    preset.showText = preset.defaultShowText;

    // 如果当前线正在用这个标签，立即回到初始默认设置；文字和显示开关不动。
    const BoardInspectorSelection selection = inspectorSelection();
    BoardLink *link = selection.kind == BoardInspectorSelection::Kind::Link
        ? m_document.link(selection.link.id)
        : nullptr;
    if (link != nullptr && link->presetId == presetId) {
        BoardLink edited = *link;
        edited.color = preset.color;
        edited.width = preset.width;
        edited.kind = preset.kind;
        edited.showText = preset.showText;
        if (!preset.showText) {
            edited.text = preset.text;
        }
        const bool becomingManual = preset.shape == BoardLinkShape::Manual
            && link->shape != BoardLinkShape::Manual;
        edited.shape = preset.shape;
        if (becomingManual) {
            if (BoardLinkItem *item = m_scene != nullptr ? m_scene->linkItem(link->id)
                                                         : nullptr) {
                edited.bend = item->defaultManualBend();
            } else {
                edited.bend = QPointF();
            }
        } else if (preset.shape != BoardLinkShape::Manual) {
            edited.bend = QPointF();
        }
        if (edited != *link) {
            pushUndo();
            m_edit.updateLink(edited);
            scheduleSave();
        }
    }
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::addLinkPreset()
{
    QString text;
    if (!TextInputDialog::ask(this, QStringLiteral("添加线条标签"),
                              QStringLiteral("用当前线条的颜色 / 线型 / 粗细作为这个标签的初始属性。"),
                              &text, QStringLiteral("添加"))) {
        return;
    }
    text = text.trimmed();
    if (text.isEmpty()) {
        return;
    }

    BoardLinkPreset preset;
    preset.id = newBoardId(QStringLiteral("link-preset"));
    preset.text = text;
    preset.kind = BoardLinkKind::Supports;
    preset.color = boardLinkKindColorHex(preset.kind);
    preset.width = kBoardLinkDefaultWidth;
    preset.shape = BoardLinkShape::Curve;

    const BoardInspectorSelection selection = inspectorSelection();
    if (selection.kind == BoardInspectorSelection::Kind::Link) {
        if (const BoardLink *link = m_document.link(selection.link.id)) {
            preset.kind = link->kind;
            preset.color = link->color.isEmpty() ? boardLinkKindColorHex(link->kind)
                                                 : link->color;
            preset.width = link->width;
            preset.shape = link->shape;
        }
    }
    preset.builtIn = false;
    preset.defaultColor = preset.color;
    preset.defaultWidth = preset.width;
    preset.defaultShape = preset.shape;
    preset.defaultKind = preset.kind;
    preset.defaultShowText = preset.showText;

    m_linkPresets.append(preset);
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::renameLinkPreset(const QString &presetId)
{
    int index = -1;
    for (int i = 0; i < m_linkPresets.size(); ++i) {
        if (m_linkPresets.at(i).id == presetId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return;
    }
    QString text = m_linkPresets.at(index).text;
    if (!TextInputDialog::ask(this, QStringLiteral("重命名线条标签"),
                              QStringLiteral("标签文本"), &text,
                              QStringLiteral("保存"))) {
        return;
    }
    text = text.trimmed();
    if (text.isEmpty() || text == m_linkPresets.at(index).text) {
        return;
    }
    m_linkPresets[index].text = text;
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::updateLinkPresetFromCurrent(const QString &presetId)
{
    int index = -1;
    for (int i = 0; i < m_linkPresets.size(); ++i) {
        if (m_linkPresets.at(i).id == presetId) {
            index = i;
            break;
        }
    }
    const BoardInspectorSelection selection = inspectorSelection();
    const BoardLink *link = selection.kind == BoardInspectorSelection::Kind::Link
        ? m_document.link(selection.link.id)
        : nullptr;
    if (index < 0 || link == nullptr) {
        return;
    }
    BoardLinkPreset &preset = m_linkPresets[index];
    preset.kind = link->kind;
    preset.color = link->color.isEmpty() ? boardLinkKindColorHex(link->kind) : link->color;
    preset.width = link->width;
    preset.shape = link->shape;
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::showLinkPresetMenu(const QString &presetId, const QPoint &globalPos)
{
    int index = -1;
    for (int i = 0; i < m_linkPresets.size(); ++i) {
        if (m_linkPresets.at(i).id == presetId) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return;
    }
    const BoardLinkPreset preset = m_linkPresets.at(index);
    MenuPanel menu(this, board_type::kControl);
    QAction *rename = menu.addAction(QStringLiteral("重命名标签…"));
    QAction *capture = menu.addAction(QStringLiteral("用当前线条更新属性"));
    QAction *reset = menu.addAction(QStringLiteral("恢复默认设置"));
    QAction *remove = nullptr;
    if (!preset.builtIn) {
        remove = menu.addAction(QStringLiteral("删除标签"));
    }
    const QAction *chosen = menu.exec(globalPos);
    if (chosen == rename) {
        renameLinkPreset(presetId);
        return;
    }
    if (chosen == capture) {
        updateLinkPresetFromCurrent(presetId);
        return;
    }
    if (chosen == reset) {
        resetLinkPreset(presetId);
        return;
    }
    if (chosen == remove) {
        if (!ConfirmDialog::askDestructive(
                this, QStringLiteral("删除线条标签"),
                QStringLiteral("删除「%1」标签？画在板上的线不会被改动。").arg(preset.text),
                QStringLiteral("删除"))) {
            return;
        }
        m_linkPresets.removeAt(index);
    } else {
        return;
    }
    saveLinkPresets();
    if (m_inspector != nullptr) {
        m_inspector->setLinkPresets(m_linkPresets);
    }
}

void BoardWindow::setLinkColor(const QString &linkId, const QColor &color)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr || !color.isValid()) {
        return;
    }
    BoardLink edited = *link;
    edited.color = color.name(QColor::HexRgb);
    if (edited == *link) {
        return;
    }
    pushUndo();
    m_edit.updateLink(edited);
    syncActiveLinkPreset(edited);
    scheduleSave();
}

void BoardWindow::pickLinkColor(const QString &linkId)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr) {
        return;
    }
    const QColor chosen = QColorDialog::getColor(linkInkFor(*link), this,
                                                 QStringLiteral("线条颜色"));
    if (chosen.isValid()) {
        setLinkColor(linkId, chosen);
    }
}

void BoardWindow::setLinkWidth(const QString &linkId, qreal width)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr) {
        return;
    }
    BoardLink edited = *link;
    edited.width = qBound(kBoardLinkMinWidth, width, kBoardLinkMaxWidth);
    if (edited == *link) {
        return;
    }
    pushUndo();
    m_edit.updateLink(edited);
    syncActiveLinkPreset(edited);
    scheduleSave();
}

void BoardWindow::previewLinkWidth(const QString &linkId, qreal width)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr) {
        return;
    }
    BoardLink edited = *link;
    edited.width = qBound(kBoardLinkMinWidth, width, kBoardLinkMaxWidth);
    if (edited == *link) {
        return;
    }
    if (!m_linkWidthPreviewActive) {
        // 拖动开始才压撤销起点；逐格只改文档，松手/空闲才合成一条历史。
        beginGestureUndo();
        m_gestureActive = true;
        m_linkWidthPreviewActive = true;
        m_linkWidthPreviewLinkId = linkId;
    }
    m_edit.updateLinkWithoutHistory(edited);
    ++m_linkWidthPreviewSerial;
    const int serial = m_linkWidthPreviewSerial;
    QTimer::singleShot(350, this, [this, serial]() {
        if (serial == m_linkWidthPreviewSerial) {
            finishLinkWidthPreview();
        }
    });
}

void BoardWindow::finishLinkWidthPreview()
{
    if (!m_linkWidthPreviewActive) {
        return;
    }
    m_linkWidthPreviewActive = false;
    ++m_linkWidthPreviewSerial;
    finishGesture();
    if (!m_linkWidthPreviewLinkId.isEmpty()) {
        if (const BoardLink *link = m_document.link(m_linkWidthPreviewLinkId)) {
            syncActiveLinkPreset(*link);
        }
        m_linkWidthPreviewLinkId.clear();
    }
    scheduleSave();
}

void BoardWindow::setLinkDirection(const QString &linkId, bool bidirectional)
{
    const BoardLink *link = m_document.link(linkId);
    if (link == nullptr) {
        return;
    }
    BoardLink edited = *link;
    edited.bidirectional = bidirectional;
    if (edited == *link) {
        return;
    }
    pushUndo();
    m_edit.updateLink(edited);
    scheduleSave();
}

void BoardWindow::beginLink(const QString &fromId, bool bidirectional)
{
    if (fromId.isEmpty() || m_view == nullptr) {
        return;
    }
    if (m_view->linkModeActive()) {
        cancelLink();
    }
    m_linkFromId = fromId;
    m_linkBidirectional = bidirectional;
    if (BoardCardItem *item = m_scene->cardItem(fromId)) {
        item->setLinkSource(true);
    }
    m_linkHint->setText(
        bidirectional
            ? QStringLiteral("点击一张卡片完成双向连线（两端箭头）· Esc 取消")
            : QStringLiteral("点击一张卡片完成单向连线（起点 → 点击的卡）· Esc 取消"));
    m_linkHint->show();
    m_view->beginLink(fromId);
}

void BoardWindow::finishLink(const QString &toId)
{
    const QString fromId = m_linkFromId;
    if (fromId.isEmpty() || toId.isEmpty()) {
        return;
    }
    const bool bidirectional = m_linkBidirectional;
    cancelLink();
    if (fromId == toId) {
        showBoardHint(QStringLiteral("不能连自己"));
        return;
    }
    // 连线模式开着的时候来源卡可能已经被撤销/删掉：这时 addLink 不会产生补丁，
    // 不能照旧报“已建立”，否则用户会以为线上多了一条实际不存在的连线。
    if (cardById(fromId) == nullptr) {
        showBoardHint(QStringLiteral("连线起点已经不在了"));
        return;
    }
    if (cardById(toId) == nullptr) {
        showBoardHint(QStringLiteral("连线终点已经不在了"));
        return;
    }
    if (boardHasLinkBetween(m_document, fromId, toId)) {
        showBoardHint(QStringLiteral("这两张卡之间已经有连线了"));
        return;
    }
    pushUndo();
    BoardLinkPreset regular;
    regular.id = QStringLiteral("preset-normal");
    regular.kind = BoardLinkKind::Supports;
    regular.color = QStringLiteral("#9ca3af");
    regular.width = kBoardLinkDefaultWidth;
    regular.shape = BoardLinkShape::Curve;
    regular.showText = false;
    for (const BoardLinkPreset &preset : m_linkPresets) {
        if (preset.id == QStringLiteral("preset-normal")) {
            regular = preset;
            break;
        }
    }
    const BoardEditResult result =
        m_edit.addLink(fromId, toId, regular.kind, bidirectional, regular.showText,
                       regular.showText ? QString() : regular.text, regular.color,
                       regular.width, regular.shape, regular.id);
    if (!result.changed() || result.patch.links.isEmpty()) {
        showBoardHint(QStringLiteral("连线没有建立（端点已经不在了）"));
        return;
    }
    // 建完直接选中这条线：右栏立刻出现文本 / 颜色 / 粗细，少一次点击。
    const QString linkId = result.patch.links.constLast().after.id;
    if (BoardLinkItem *item = m_scene->linkItem(linkId)) {
        m_scene->clearSelection();
        item->setSelected(true);
    }
    scheduleSave();
    showBoardHint(bidirectional ? QStringLiteral("已建立双向连线")
                                : QStringLiteral("已建立单向连线"));
}

void BoardWindow::cancelLink()
{
    if (BoardCardItem *item = m_scene->cardItem(m_linkFromId)) {
        item->setLinkSource(false);
    }
    m_linkFromId.clear();
    if (m_view != nullptr) {
        m_view->endLink();
    }
    if (m_linkHint != nullptr) {
        m_linkHint->hide();
    }
}

void BoardWindow::showBoardHint(const QString &text)
{
    if (m_linkHint == nullptr) {
        return;
    }
    m_linkHint->setText(text);
    m_linkHint->show();
    QTimer::singleShot(2200, this, [this, text]() {
        if (m_linkHint != nullptr && m_linkFromId.isEmpty() && m_linkHint->text() == text) {
            m_linkHint->hide();
        }
    });
}

void BoardWindow::deleteLinkById(const QString &linkId)
{
    if (m_scene->linkItem(linkId) == nullptr) {
        return;
    }
    pushUndo();
    m_edit.deleteLinks(QSet<QString>{linkId});
    scheduleSave();
    showBoardHint(QStringLiteral("已删除连线"));
}

void BoardWindow::showLinkMenu(const QString &linkId, const QPoint &globalPos)
{
    BoardLinkItem *item = m_scene->linkItem(linkId);
    if (item == nullptr) {
        return;
    }
    // 右键也把线选中：右栏的文本 / 方向 / 颜色 / 粗细面板随之出现。
    m_scene->clearSelection();
    item->setSelected(true);
    setInspectorExpanded(true);
    refreshInspector();

    MenuPanel menu(this, board_type::kControl);
    const BoardLink &link = item->link();
    const QString lineText = boardLinkVisibleText(link);
    QAction *edit = menu.addAction(lineText.isEmpty()
                                       ? QStringLiteral("编辑连线")
                                       : QStringLiteral("编辑「%1」连线").arg(lineText));
    QAction *remove = menu.addAction(QStringLiteral("删除连线"));
    const QAction *chosen = menu.exec(globalPos);
    if (chosen == edit) {
        m_inspector->focusLinkText();
    } else if (chosen == remove) {
        deleteLinkById(linkId);
    }
}

void BoardWindow::createFrameAt(const QPointF &scenePos)
{
    if (!m_loaded) {
        return;
    }
    pushUndo();
    BoardFrame frame;
    frame.id = newBoardId(QStringLiteral("frame"));
    frame.title = QStringLiteral("新区域");
    frame.rect = QRectF(boardSnapToGrid(QPointF(scenePos.x() - 160.0, scenePos.y() - 210.0)),
                        QSizeF(320.0, 420.0));
    const BoardFrameTone tones[] = {BoardFrameTone::Blue, BoardFrameTone::Orange,
                                    BoardFrameTone::Purple, BoardFrameTone::Green};
    frame.tone = tones[m_document.frames.size() % 4];
    m_edit.addFrame(frame);
    if (BoardFrameItem *item = m_scene->frameItem(frame.id)) {
        m_scene->clearSelection();
        item->setSelected(true);
    }
    scheduleSave();
    // 新区域先把名字问清楚：不然画布上的“新区域”很快会有好几个，右键又容易被卡盖住。
    // 取消就保留“新区域”，不会把刚加的区域撤掉。
    renameFrame(frame.id, false);
}

void BoardWindow::renameFrame(const QString &frameId, bool pushHistory)
{
    BoardFrame *frame = m_document.frame(frameId);
    if (frame == nullptr) {
        return;
    }
    QString title = frame->title;
    if (!TextInputDialog::ask(this, QStringLiteral("重命名区域"),
                              QStringLiteral("区域标题"), &title,
                              QStringLiteral("重命名"))) {
        return;
    }
    setFrameTitle(frameId, title, pushHistory);
}

void BoardWindow::setFrameTitle(const QString &frameId, const QString &title, bool pushHistory)
{
    BoardFrame *frame = m_document.frame(frameId);
    const QString trimmed = title.trimmed();
    if (frame == nullptr || trimmed.isEmpty() || frame->title == trimmed) {
        return;
    }
    if (pushHistory) {
        pushUndo();
    }
    const bool keepSelection = [this, frameId]() {
        BoardFrameItem *item = m_scene->frameItem(frameId);
        return item != nullptr && item->isSelected();
    }();
    BoardFrame edited = *frame;
    edited.title = trimmed;
    if (pushHistory) {
        m_edit.updateFrame(edited);
    } else {
        // 新建区域时顺手改名：并进“新增区域”那一步撤销，不再多一条。
        m_edit.updateFrameWithoutHistory(edited);
    }
    // 改标题不该把区域的选中态丢掉（右栏的标题框还在等下一次输入）；
    // 但如果用户已经点了别处，就不要把焦点抢回来。
    if (keepSelection) {
        if (BoardFrameItem *item = m_scene->frameItem(frameId)) {
            m_scene->clearSelection();
            item->setSelected(true);
        }
    }
    scheduleSave();
}

void BoardWindow::setFrameColor(const QString &frameId, const QColor &color)
{
    BoardFrame *frame = m_document.frame(frameId);
    if (frame == nullptr || !color.isValid()) {
        return;
    }

    // 与四个默认 tone 完全相同的颜色仍存成 tone：模板/旧板文件继续用同一套语义，
    // 只有真正“自定义”的颜色才写 Color 字段。
    BoardFrameTone nextTone = frame->tone;
    bool matchesTone = false;
    for (const BoardFrameTone tone : {BoardFrameTone::Blue, BoardFrameTone::Orange,
                                      BoardFrameTone::Purple, BoardFrameTone::Green}) {
        if (boardFrameToneColor(tone).rgb() == color.rgb()) {
            nextTone = tone;
            matchesTone = true;
            break;
        }
    }
    const QString nextColor = matchesTone ? QString() : color.name(QColor::HexRgb);
    if (frame->tone == nextTone && frame->color == nextColor) {
        return;
    }

    pushUndo();
    BoardFrame edited = *frame;
    edited.tone = nextTone;
    edited.color = nextColor;
    m_edit.updateFrame(edited);
    scheduleSave();
}

void BoardWindow::pickFrameColor(const QString &frameId)
{
    const BoardFrame *frame = m_document.frame(frameId);
    if (frame == nullptr) {
        return;
    }
    const QColor chosen = QColorDialog::getColor(boardFrameColor(*frame), this,
                                                 QStringLiteral("区域颜色"));
    if (chosen.isValid()) {
        setFrameColor(frameId, chosen);
    }
}


void BoardWindow::resizeFrameDialog(const QString &frameId)
{
    const BoardFrame *frame = m_document.frame(frameId);
    if (frame == nullptr) {
        return;
    }
    QString value = QStringLiteral("%1 x %2")
                        .arg(qRound(frame->rect.width()))
                        .arg(qRound(frame->rect.height()));
    if (!TextInputDialog::ask(this, QStringLiteral("设置区域大小"),
                              QStringLiteral("宽 × 高（像素，例如 320 x 420）"), &value,
                              QStringLiteral("应用"))) {
        return;
    }
    QString text = value;
    text.replace(QChar(0x00D7), QLatin1Char('x'));
    text.replace(QLatin1Char('X'), QLatin1Char('x'));
    const QStringList parts = text.split(QLatin1Char('x'), Qt::SkipEmptyParts);
    bool widthOk = false;
    bool heightOk = false;
    const double width = parts.size() == 2 ? parts.at(0).trimmed().toDouble(&widthOk) : 0.0;
    const double height = parts.size() == 2 ? parts.at(1).trimmed().toDouble(&heightOk) : 0.0;
    if (!widthOk || !heightOk || width <= 0.0 || height <= 0.0) {
        MessageBoxWindow::information(this, QStringLiteral("区域大小"),
                                     QStringLiteral("请按「宽 x 高」填写两个正数，例如 320 x 420。"));
        return;
    }
    setFrameSize(frameId, QSizeF(width, height));
}

void BoardWindow::setFrameSize(const QString &frameId, const QSizeF &size, bool pushHistory)
{
    const BoardFrame *frame = m_document.frame(frameId);
    if (frame == nullptr) {
        return;
    }
    const QRectF resized(
        frame->rect.topLeft(),
        QSizeF(qMax(kBoardFrameMinWidth, size.width()), qMax(kBoardFrameMinHeight, size.height())));
    if (resized.size() == frame->rect.size()) {
        return;
    }
    if (pushHistory) {
        pushUndo();
    }
    const bool keepSelection = [this, frameId]() {
        BoardFrameItem *item = m_scene->frameItem(frameId);
        return item != nullptr && item->isSelected();
    }();
    BoardFrame edited = *frame;
    edited.rect = resized;
    if (pushHistory) {
        m_edit.updateFrame(edited);
    } else {
        m_edit.updateFrameWithoutHistory(edited);
    }
    if (keepSelection) {
        if (BoardFrameItem *item = m_scene->frameItem(frameId)) {
            m_scene->clearSelection();
            item->setSelected(true);
        }
    }
    scheduleSave();
}

void BoardWindow::deleteFrame(const QString &frameId)
{
    if (m_document.frame(frameId) == nullptr) {
        return;
    }
    pushUndo();
    // 删区域不删卡：只把归属清掉，卡的位置原样保留。
    m_edit.deleteFrames(QSet<QString>{frameId});
    scheduleSave();
}

void BoardWindow::showFrameMenu(const QString &frameId, const QPoint &globalPos)
{
    if (m_document.frame(frameId) == nullptr) {
        return;
    }
    MenuPanel menu(this, board_type::kControl);
    QAction *rename = menu.addAction(QStringLiteral("重命名区域"));
    QAction *color = menu.addAction(QStringLiteral("区域颜色…"));
    QAction *resize = menu.addAction(QStringLiteral("设置区域大小…"));
    menu.addSeparator();
    QAction *remove = menu.addAction(QStringLiteral("删除区域（卡片保留）"));
    QAction *chosen = menu.exec(globalPos);
    if (chosen == rename) {
        renameFrame(frameId);
    } else if (chosen == color) {
        pickFrameColor(frameId);
    } else if (chosen == resize) {
        resizeFrameDialog(frameId);
    } else if (chosen == remove) {
        deleteFrame(frameId);
    }
}

void BoardWindow::debugSkipPlaybackForMediaProbe()
{
    probes::forBoard(*this).debugSkipPlaybackForMediaProbe();
}


void BoardWindow::debugRunBoardMediaProbe(const QString &reportPath, const QString &pngPath,
                                          qint64 openMs, quint64 baselinePrivateBytes,
                                          quint64 baselineWsBytes)
{
    probes::forBoard(*this).debugRunBoardMediaProbe(reportPath, pngPath, openMs,
                                                    baselinePrivateBytes, baselineWsBytes);
}


void BoardWindow::debugRunAnalysisProbe(const QString &reportPath, const QString &pngPath)
{
    probes::forBoard(*this).debugRunAnalysisProbe(reportPath, pngPath);
}

void BoardWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    Theme::registerThemeWindow(this);
    if (!m_loadError.isEmpty()) {
        MessageBoxWindow::information(
            this, QStringLiteral("分析板读不出来"),
            QStringLiteral("板文件没有加载，已停止编辑，避免覆盖原文件。\n\n%1")
                .arg(m_loadError),
            QStringLiteral("确定"), 320);
        QTimer::singleShot(0, this, &QWidget::close);
        return;
    }
    // 后台期间 goals.json 变过：现在上屏了补一次（隐藏/最小化时不在后台取数）。
    if (m_sourceRefreshPending) {
        m_sourceRefreshPending = false;
        refreshFromSources();
    }
    // 后台期间媒体 UI 刷新被跳过：上屏时补一拍，停下/切走的那条也能当场收起来。
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->refresh();
    }
    if (!m_centered) {
        m_centered = true;
        if (QWidget *owner = parentWidget()) {
            if (owner->isVisible()) {
                move(owner->window()->frameGeometry().center() - QPoint(width() / 2, height() / 2));
            }
        }
    }
    if (!m_fitDone) {
        m_fitDone = true;
        QTimer::singleShot(0, this, &BoardWindow::showInitialView);
    }
    if (m_needsTemplate) {
        QTimer::singleShot(0, this, &BoardWindow::chooseTemplateIfNeeded);
    }
}

void BoardWindow::discardWithoutSaving()
{
    m_discardOnClose = true;
    if (m_saveTimer != nullptr) {
        m_saveTimer->stop();
    }
    close();
}

void BoardWindow::closeEvent(QCloseEvent *event)
{
    // **先让还开着的子对话框正常结束，再让本窗进入析构。**
    //
    // 模板选择（`chooseTemplateIfNeeded`）与读板失败提示都是 `exec()` 打开的**栈上**
    // QDialog、`parent` 是本窗。本窗带 `WA_DeleteOnClose`：父窗析构会把还在的孩子当
    // 普通子对象 `delete` —— 对栈对象就是释放栈地址（ASan: bad-free；release 堆：
    // 0xC0000374）。程序性关窗（应用收尾、删目标、探针）可能发生在对话框还开着时；
    // 这里先用 `reject()` 结束它的嵌套循环。`reject()` 不删对话框，`exec()` 返回后
    // 仍由调用方的栈帧正常析构。放在停播/存盘之前：对话框开着时不要先做一次可能
    // 重入的落盘。
    const QList<QDialog *> dialogs =
        findChildren<QDialog *>(QString(), Qt::FindDirectChildrenOnly);
    for (QDialog *dialog : dialogs) {
        if (dialog != nullptr && dialog->isVisible()) {
            dialog->reject();
        }
    }
    // 关 **owner** 窗：停播 → 清 source → 摘掉画面出口（票 06 / 决定票 07 第 4 条）。
    // 关非 owner 窗时 `stopIfOwner` 是空操作，另一扇窗的播放不受影响。
    // 先停再存盘：存盘期间不能还留着一个正在出声的后端。
    if (m_mediaRuntime != nullptr) {
        m_mediaRuntime->shutdown();
    }
    if (!m_discardOnClose) {
        commitActiveEditor();
        if (!saveNow()) {
            if (!qApp->property("jiweiShuttingDown").toBool()) {
                // 关窗这一拍失败：Esc / 「返回重试」都留在板上；只有明确点红色的
                // 「仍然关闭」才放弃这次修改。应用退出时不弹，直接收尾。
                const bool closeAnyway = ConfirmDialog::askDestructive(
                    this, QStringLiteral("保存失败"),
                    QStringLiteral("板上的最新修改没有写入：\n\n%1\n\n关闭会丢失这次修改。")
                        .arg(m_lastSaveError.isEmpty() ? QStringLiteral("未知错误")
                                                       : m_lastSaveError),
                    QStringLiteral("仍然关闭"), 280, QStringLiteral("返回重试"));
                if (!closeAnyway) {
                    event->ignore();
                    return;
                }
            }
        }
    }
    // 关窗路径已经存过（或已明确放弃）；析构不再重复一次 `saveNow()`。
    m_closeSettled = true;
    QWidget::closeEvent(event);
}

bool BoardWindow::eventFilter(QObject *watched, QEvent *event)
{
    // 保存失败时点状态标签直接重试：不新增按钮，也不让头部再多一个控件。
    if (watched == m_saveStatus && event->type() == QEvent::MouseButtonPress
        && m_saveStatus != nullptr && m_saveStatus->property("saveFailed").toBool()) {
        saveNow();
        return true;
    }
    if (event->type() != QEvent::MouseButtonPress || m_editingCardId.isEmpty()) {
        return QWidget::eventFilter(watched, event);
    }
    auto *widget = qobject_cast<QWidget *>(watched);
    if (widget == nullptr || widget->window() != this) {
        return QWidget::eventFilter(watched, event);
    }
    // 画布里的点击由 BoardView 处理（它能分清“点在编辑卡上”还是别处）：
    // 这里只管表头、左来源栏、右结论栏这些画布外面的控件。
    if (widget == m_view || widget == m_view->viewport() || m_view->isAncestorOf(widget)) {
        return QWidget::eventFilter(watched, event);
    }
    // 点编辑器自己（文本框 / 保存 / 取消）当然不算“点别处”。
    if (BoardCardItem *item = m_scene->cardItem(m_editingCardId)) {
        for (QGraphicsItem *child : item->childItems()) {
            if (auto *proxy = qgraphicsitem_cast<QGraphicsProxyWidget *>(child)) {
                QWidget *panel = proxy->widget();
                if (panel != nullptr && (widget == panel || panel->isAncestorOf(widget))) {
                    return QWidget::eventFilter(watched, event);
                }
            }
        }
    }
    // 等这一下点击走完再提交：被点的控件可能就在右栏里，边点边重建会把这次点击吞掉。
    // 弹出框（类型下拉）开着时先不提交，等它关掉——重建右栏会拆掉正在弹出的控件。
    if (!m_commitOnClickScheduled) {
        m_commitOnClickScheduled = true;
        QTimer::singleShot(0, this, [this]() {
            m_commitOnClickScheduled = false;
            if (QApplication::activePopupWidget() != nullptr
                || QApplication::activeModalWidget() != nullptr) {
                return;
            }
            commitActiveEditor();
        });
    }
    return QWidget::eventFilter(watched, event);
}

bool BoardWindow::event(QEvent *event)
{
    const bool activated = event->type() == QEvent::WindowActivate;
    const bool handled = QWidget::event(event);
    if (activated && m_view != nullptr) {
        // 视频缩略图只在前台请求：切回板窗后重绘一次，让卡片重新走到取帧那一支。
        m_view->viewport()->update();
        // 最小化/后台期间跳过的媒体 tick：回到前台补一拍（位置 tick 不会补停播状态）。
        if (m_mediaRuntime != nullptr) {
            m_mediaRuntime->refresh();
        }
    }
    if (activated && m_sourceRefreshPending) {
        // 后台期间攒下的来源变化：回到前台再算一次。120ms 去抖，别挡住激活这一拍。
        m_sourceRefreshPending = false;
        if (m_sourceRefreshTimer != nullptr) {
            m_sourceRefreshTimer->start(0);
        }
    }
    if (!activated || m_editingCardId.isEmpty()) {
        return handled;
    }
    // 从别的窗口切回来时，焦点默认可能落在搜索框上；编辑中的那张卡要把焦点拿回去。
    const QString id = m_editingCardId;
    QTimer::singleShot(0, this, [this, id]() {
        if (m_editingCardId == id) {
            if (BoardCardItem *item = m_scene->cardItem(id)) {
                item->focusEditor();
            }
        }
    });
    return handled;
}

bool BoardWindow::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    // 暗色主题下新窗口第一帧的白闪（与时间线窗同一处修复）。
    if (type == QByteArrayLiteral("windows_generic_MSG")
        && eraseWindowBackgroundWithTheme(message, result)) {
        return true;
    }
    return QWidget::nativeEvent(type, message, result);
}

void BoardWindow::chooseTemplateIfNeeded()
{
    // **0ms 定时器可能在窗口已经被程序性关掉之后才轮到**（构造慢时探针的定时关板
    // 会先跑）。这时不要再在已隐藏/已排 deleteLater 的窗上开模态对话框：父窗销毁
    // 会把栈上的 QDialog 当孩子 delete，释放的是栈地址 —— release 堆在 0xC0000374
    // 上报错（票 14 的 ASan 首次坏操作就在这条路径上）。
    if (!m_needsTemplate || !isVisible()) {
        return;
    }
    m_needsTemplate = false;

    const QString message = QStringLiteral(
        "模板只是初始摆放，之后可以随便改。\n\n"
        "以后想换模板，可用头部的「模板」；替换会先确认且可撤销。\n\n"
        "「从复盘到下一步」= 发生了什么 / 为什么 / 所以呢 / 接下来。");
    ConfirmDialog dialog(QStringLiteral("从哪开始？"), message,
                         QStringLiteral("从复盘到下一步"), this, 280,
                         QStringLiteral("空白板"));
    const bool accepted = dialog.exec() == QDialog::Accepted;
    // 对话框开着的这段时间里窗口可能已被程序性关掉（重开探针、删目标、应用收尾）：
    // `closeEvent` 会先 `reject()` 让这里返回。此时窗口已 hidden、正在等待 deleteLater，
    // 不要再把模板建进场景/写盘（也不要把 `m_needsTemplate` 当成用户的选择）。
    if (!isVisible()) {
        return;
    }
    applyTemplate(accepted);
}

void BoardWindow::showTemplateMenu()
{
    if (!m_loaded || m_templateButton == nullptr) {
        return;
    }
    if (consumeButtonMenuToggleGuard(m_templateButton)) {
        return;
    }
    MenuPanel menu(this, board_type::kControl);
    QAction *retro = menu.addAction(QStringLiteral("从复盘到下一步"));
    QAction *blank = menu.addAction(QStringLiteral("空白板"));
    const QPoint at = m_templateButton->mapToGlobal(
        QPoint(0, m_templateButton->height()));
    QAction *chosen = menu.exec(at);
    if (chosen == nullptr) {
        // 点按钮/点空白收起：吞掉可能紧随其后的那一次 release-click。
        armButtonMenuToggleGuard(m_templateButton);
    }
    if (chosen == retro) {
        applyTemplateAsEdit(true);
    } else if (chosen == blank) {
        applyTemplateAsEdit(false);
    }
}

void BoardWindow::applyTemplateAsEdit(bool retro)
{
    if (!m_loaded) {
        return;
    }
    const QString name = retro ? QStringLiteral("从复盘到下一步") : QStringLiteral("空白板");
    if (!m_document.isEmpty()) {
        if (!ConfirmDialog::askDestructive(
                this, QStringLiteral("替换为模板"),
                QStringLiteral("会用「%1」替换当前板上的所有区域、卡片和连线。\n\n"
                               "这次替换可以撤销。")
                    .arg(name),
                QStringLiteral("替换"), 220)) {
            return;
        }
    }
    commitActiveEditor();
    pushUndo();
    const BoardDocument next = retro ? makeRetroTemplate(m_goalId) : makeBlankBoard(m_goalId);
    const BoardEditResult result = m_edit.replaceDocument(next);
    if (!result.changed()) {
        finishGesture();
        return;
    }
    applyBoardPatch(result.patch);
    finishGesture();
    // 模板先用“适应”落位；下一次 saveNow 会把这次视角记成 Saved。
    showInitialView();
    scheduleSave();
}

void BoardWindow::applyTemplate(bool retro)
{
    commitActiveEditor();
    m_document = retro ? makeRetroTemplate(m_goalId) : makeBlankBoard(m_goalId);
    m_history.clear();
    m_loaded = true;
    rebuildScene();
    updateHistoryButtons();
    if (m_templateButton != nullptr) {
        m_templateButton->setEnabled(true);
    }
    // 先把模板放进视口，再保存：saveNow 会把这次“适应后的视角”记成 Saved。
    showInitialView();
    saveNow();
}

void BoardWindow::rebuildScene()
{
    m_scene->setDocument(m_document);
    afterSceneChanged(QSet<QString>(), true);
}

void BoardWindow::afterSceneChanged(const QSet<QString> &changedCardIds, bool full)
{
    BoardRefresh refresh;
    refresh.changedCards = changedCardIds;
    refresh.full = full;
    refresh.indexDirty = full;
    refresh.railDirty = full;
    refresh.mediaDirty = full;
    afterSceneChanged(refresh);
}

void BoardWindow::afterSceneChanged(const BoardRefresh &refresh)
{
    // 增量/重建都会让某些旧卡消失：别再让表头/右栏以为还有一张卡在编辑。
    if (!m_editingCardId.isEmpty() && m_scene->cardItem(m_editingCardId) == nullptr) {
        m_editingCardId.clear();
        if (m_view != nullptr) {
            m_view->setEditingCardId(QString());
        }
        // 卡片连同编辑器一起被撤销/删除时 `editFinished` 不会再发；挂起的手势
        // 留着会让之后的 `scheduleSave()` 全部跳过落栈（撤销/重做看起来就“没了”）。
        if (m_gestureActive) {
            m_gestureActive = false;
            m_history.discardPending();
            updateHistoryButtons();
        }
    }
    refreshDerivedFacts(refresh);
}

void BoardWindow::refreshDerivedFacts(const BoardRefresh &refresh)
{
    if (m_scene == nullptr) {
        return;
    }
    if (refresh.indexDirty) {
        rebuildCardIndex();
    }
    // 顺序是这**一处**的事：来源栏数据先由调用方交进来（`setSources`），
    // 之后才轮到「已在板上」标记、筛选、右栏、停播判定与播放卡面。
    if (refresh.railDirty) {
        updateRailOnBoard();
    }
    applyBoardFilter(refresh.changedCards, refresh.full);
    refreshInspector();
    // 媒体事实、停播判定、卡面与浮层几何都归运行时；便签/纯文本编辑不重建媒体事实。
    if (m_mediaRuntime != nullptr && refresh.mediaDirty) {
        // 把这一轮的事实表也交过去：媒体运行时的"文件在不在"与来源卡同一份。
        m_mediaRuntime->documentChanged(m_document, m_context.dataPath, &m_fileFactsRound);
    }
}

void BoardWindow::applyBoardEdit(const BoardEditResult &edit)
{
    if (!edit.changed()) {
        return;
    }
    applyBoardPatch(edit.patch);
}

BoardWindow::BoardRefresh BoardWindow::refreshForPatch(const BoardDocumentPatch &patch) const
{
    BoardRefresh refresh;
    for (const BoardCardChange &change : patch.cards) {
        if (!change.presentBefore || !change.presentAfter
            || change.beforeIndex != change.afterIndex) {
            // 插入 / 删除 / 挪位：下标会挪，右栏与来源栏要整份对齐。
            refresh.full = true;
            refresh.indexDirty = true;
            refresh.railDirty = true;
            if (change.presentBefore) {
                refresh.changedCards.insert(change.before.id);
                if (boardMediaRoleOf(change.before) != BoardMediaRole::None) {
                    refresh.mediaDirty = true;
                }
            }
            if (change.presentAfter) {
                refresh.changedCards.insert(change.after.id);
                if (boardMediaRoleOf(change.after) != BoardMediaRole::None) {
                    refresh.mediaDirty = true;
                }
            }
            continue;
        }
        refresh.changedCards.insert(change.after.id);
        // 只有引用身份变了才需要重算来源栏的「已在板上」；改字/挪位置不算。
        if (boardCardSourceKey(change.before) != boardCardSourceKey(change.after)) {
            refresh.railDirty = true;
        }
        // 便签不参与媒体事实；媒体卡的“身份/路径/在不在”变了才重建。
        if (boardMediaFactsChanged(change.before, change.after)) {
            refresh.mediaDirty = true;
        }
    }
    return refresh;
}

void BoardWindow::applyBoardPatch(const BoardDocumentPatch &patch)
{
    if (patch.isEmpty()) {
        return;
    }
    // 同一份翻译只算一次：场景与窗口派生事实都从它取。
    const BoardSceneUpdate sceneUpdate = boardSceneUpdate(patch);
    if (m_scene != nullptr) {
        m_scene->applyDocumentPatch(m_document, patch, sceneUpdate);
    }
    afterSceneChanged(refreshForPatch(patch));
    // 结构编辑、撤销/重做与探针都从这里出去：排保存也只在这一个出口。
    scheduleSave();
    // 定向补丁在 BoardEdit::deliver 里已经入栈；这里把按钮状态跟上。
    updateHistoryButtons();
}

void BoardWindow::rebuildCardIndex()
{
    m_cardIndex.clear();
    m_cardIndex.reserve(m_document.cards.size());
    for (int i = 0; i < m_document.cards.size(); ++i) {
        m_cardIndex.insert(m_document.cards.at(i).id, i);
    }
}

BoardCard *BoardWindow::cardById(const QString &id)
{
    const auto found = m_cardIndex.constFind(id);
    if (found != m_cardIndex.constEnd() && found.value() >= 0
        && found.value() < m_document.cards.size()
        && m_document.cards.at(found.value()).id == id) {
        return &m_document.cards[found.value()];
    }
    return m_document.card(id); // 索引还没建好的那一拍：退回线性查找
}

const BoardCard *BoardWindow::cardById(const QString &id) const
{
    const auto found = m_cardIndex.constFind(id);
    if (found != m_cardIndex.constEnd() && found.value() >= 0
        && found.value() < m_document.cards.size()
        && m_document.cards.at(found.value()).id == id) {
        return &m_document.cards.at(found.value());
    }
    return m_document.card(id);
}

void BoardWindow::commitActiveEditor()
{
    if (m_syncing) {
        return;
    }
    const bool hadEditor = !m_editingCardId.isEmpty();
    m_syncing = true;
    for (BoardCardItem *item : m_scene->cardItems()) {
        item->commitEditingNow();
    }
    m_syncing = false;
    syncDocumentFromItems();
    if (hadEditor) {
        // editFinished 在 m_syncing 期间被压住了；等文档真的对齐后再落这一条编辑补丁。
        finishGesture();
    }
}

void BoardWindow::syncDocumentFromItems()
{
    if (m_syncing) {
        return;
    }
    m_syncing = true;
    QVector<const BoardCard *> cards;
    cards.reserve(m_scene->cardItems().size());
    for (BoardCardItem *item : m_scene->cardItems()) {
        // 正在编辑的卡：编辑器里的字是草稿，自动保存/重建**不**把它悄悄提交
        // （时间线编辑卡也是显式「保存 / 取消」）。需要提交的动作先调 `commitActiveEditor()`。
        cards.append(&item->card());
    }
    boardSyncCards(m_document, cards);
    m_syncing = false;
    rebuildCardIndex();
}

void BoardWindow::pushUndo()
{
    if (!m_loaded) {
        return;
    }
    // 滑杆预览还挂着：先把这一次线宽变化收成一条历史，后续编辑从它后面开始。
    if (m_linkWidthPreviewActive) {
        finishLinkWidthPreview();
    }
    // 结构化编辑的定向补丁由 BoardEdit 自己落历史；这里只把上一拍的手势结算掉，
    // 不再 `begin()` 一份 before（那会在第一次改动时让 QVector 整体 detach）。
    commitActiveEditor();
    syncDocumentFromItems();
    flushHistory();
    updateHistoryButtons();
}

void BoardWindow::beginGestureUndo()
{
    if (!m_loaded) {
        return;
    }
    // 自由手势（拖动 / 改大小 / 编辑正文）无法预先知道差量：仍记一份 before，
    // 松手时由 finishGesture() → flushHistory() → finish() 算补丁。
    pushUndo();
    m_history.begin(m_document);
}

void BoardWindow::flushHistory()
{
    if (m_history.finish(m_document)) {
        updateHistoryButtons();
    }
}

void BoardWindow::finishGesture()
{
    m_gestureActive = false;
    flushHistory();
    updateHistoryButtons();
}

void BoardWindow::undo()
{
    // 先把编辑器里的草稿提交成补丁（它会自己 finishGesture），再 flush 挂起的变更；
    // 顺序反过来会在草稿还没进文档时算差量，这一次编辑就永远进不了撤销栈。
    commitActiveEditor();
    flushHistory();
    syncDocumentFromItems();
    // 撤销可能发生在按住拖动/缩放的中途：先把卡片与场景的手势状态收掉，
    // 再把补丁落场景；否则下一次鼠标移动会拿旧起点把卡“跳回”撤销前的轨迹。
    if (m_scene != nullptr) {
        m_scene->cancelActiveGesture();
    }
    if (m_view != nullptr) {
        m_view->cancelInteraction();
    }
    m_gestureActive = false;
    m_editDragActive = false;
    BoardDocumentPatch patch;
    if (!m_history.undo(m_document, &patch)) {
        showBoardHint(QStringLiteral("没有可撤销的步骤"));
        return;
    }
    applyBoardPatch(patch);
    updateHistoryButtons();
    showBoardHint(QStringLiteral("已撤销"));
}

void BoardWindow::redo()
{
    // 同上：先提交再 flush。重做栈本来就会在“有新编辑”时清空，这是标准语义。
    commitActiveEditor();
    flushHistory();
    syncDocumentFromItems();
    // 与 undo() 同一条：重做落在手势中途也要先收掉卡片/场景的临时手势状态。
    if (m_scene != nullptr) {
        m_scene->cancelActiveGesture();
    }
    if (m_view != nullptr) {
        m_view->cancelInteraction();
    }
    m_gestureActive = false;
    m_editDragActive = false;
    BoardDocumentPatch patch;
    if (!m_history.redo(m_document, &patch)) {
        showBoardHint(QStringLiteral("没有可重做的步骤"));
        return;
    }
    applyBoardPatch(patch);
    updateHistoryButtons();
    showBoardHint(QStringLiteral("已重做"));
}

void BoardWindow::updateHistoryButtons()
{
    if (m_undoBtn != nullptr) {
        const bool canUndo = m_history.canUndo();
        m_undoBtn->setEnabled(canUndo);
        m_undoBtn->setToolTip(canUndo ? QStringLiteral("撤销（Ctrl+Z）")
                                      : QStringLiteral("还没有可撤销的操作"));
    }
    if (m_redoBtn != nullptr) {
        const bool canRedo = m_history.canRedo();
        m_redoBtn->setEnabled(canRedo);
        m_redoBtn->setToolTip(
            canRedo ? QStringLiteral("重做（Ctrl+Y / Ctrl+Shift+Z）")
                    : QStringLiteral("没有可重做的步骤；先撤销一次再重做"));
    }
    if (m_clearBtn != nullptr) {
        const bool canClear = m_loaded && !m_document.isEmpty();
        m_clearBtn->setEnabled(canClear);
        m_clearBtn->setToolTip(canClear ? QStringLiteral("清空整块板（可撤销）")
                                        : QStringLiteral("板上还没有内容"));
    }
}

void BoardWindow::scheduleSave()
{
    if (m_discardOnClose) {
        return;
    }
    if (!m_gestureActive) {
        flushHistory();
    }
    if (m_loaded && m_saveTimer != nullptr) {
        m_saveTimer->start();
    }
}

bool BoardWindow::saveNow()
{
    if (!m_loaded || m_discardOnClose) {
        return true;
    }
    if (m_saveTimer != nullptr) {
        m_saveTimer->stop();
    }
    syncDocumentFromItems();
    if (m_view != nullptr && m_view->viewport() != nullptr) {
        m_document.viewportCenter = m_view->mapToScene(m_view->viewport()->rect().center());
        m_document.zoom = m_view->transform().m11();
        m_document.viewportSaved = true;
    }
    QString error;
    if (m_store.save(m_document, &error)) {
        m_lastSaveError.clear();
        // 编辑器里的字还没点保存时，自动保存写的是上一次的卡面；别显示成“已保存”。
        setSaveStatus(m_editingCardId.isEmpty() ? QStringLiteral("已保存")
                                                : QStringLiteral("编辑中"));
        if (m_saveStatus != nullptr) {
            m_saveStatus->setToolTip(QString());
        }
        return true;
    }
    m_lastSaveError = error;
    setSaveStatus(QStringLiteral("保存失败"), true);
    if (m_saveStatus != nullptr) {
        m_saveStatus->setToolTip(
            QStringLiteral("%1\n\n点击重试").arg(error.isEmpty() ? QStringLiteral("未知错误")
                                                                 : error));
    }
    return false;
}

void BoardWindow::setSaveStatus(const QString &text, bool error)
{
    if (m_saveStatus == nullptr) {
        return;
    }
    const bool wasError = m_saveStatus->property("saveFailed").toBool();
    if (m_saveStatus->text() == text && wasError == error) {
        return; // 同一状态被自动保存/关窗反复报：不重设样式，也不重刷状态点。
    }
    m_saveStatus->setText(text);
    // 状态真的变了才重设样式：同一条“已保存”被反复报时不再碰样式表/字体。
    m_saveStatus->setStyleSheet(
        QStringLiteral("color:%1;")
            .arg(error ? Theme::color(ThemeColor::StatusRed).name()
                       : board_type::mutedInk().name()));
    board_type::apply(m_saveStatus, board_type::kLabel);
    m_saveStatus->setCursor(error ? Qt::PointingHandCursor : Qt::ArrowCursor);
    m_saveStatus->setProperty("saveFailed", error);
    if (m_saveDot != nullptr) {
        const QColor dot = error ? Theme::color(ThemeColor::StatusRed)
                                 : (text == QStringLiteral("已保存")
                                        ? Theme::color(ThemeColor::StatusGreen)
                                        : Theme::color(ThemeColor::StatusOrange));
        m_saveDot->setStyleSheet(QStringLiteral("background:%1; border-radius:3px;")
                                     .arg(dot.name()));
    }
}

void BoardWindow::createNoteAt(const QPointF &scenePos)
{
    if (!m_loaded) {
        return;
    }
    pushUndo();
    BoardCard card;
    card.id = newBoardId(QStringLiteral("card"));
    card.kind = BoardCardKind::Note;
    card.role = BoardCardRole::Note;
    // 与 addSourceAt / createFrameAt 同一条：新建便签的左上角吸格，不落在半格上。
    card.rect = QRectF(boardSnapToGrid(QPointF(scenePos.x() - 110.0, scenePos.y() - 30.0)),
                       QSizeF(220.0, 80.0));
    m_edit.addCard(card);
    if (BoardCardItem *item = m_scene->cardItem(card.id)) {
        m_scene->clearSelection();
        item->setSelected(true);
        QTimer::singleShot(0, item, [item]() { item->beginEditing(); });
    }
    scheduleSave();
}

void BoardWindow::deleteSelected()
{
    QSet<QString> cardIds;
    QSet<QString> linkIds;
    QSet<QString> frameIds;
    for (QGraphicsItem *item : m_scene->selectedItems()) {
        if (auto *card = qgraphicsitem_cast<BoardCardItem *>(item)) {
            cardIds.insert(card->id());
        } else if (auto *link = qgraphicsitem_cast<BoardLinkItem *>(item)) {
            linkIds.insert(link->id());
        } else if (auto *frame = qgraphicsitem_cast<BoardFrameItem *>(item)) {
            frameIds.insert(frame->frame().id);
        }
    }
    if (cardIds.isEmpty() && linkIds.isEmpty() && frameIds.isEmpty()) {
        return;
    }
    pushUndo();
    m_edit.deleteSelection(cardIds, linkIds, frameIds);
    scheduleSave();
}

void BoardWindow::clearBoard()
{
    if (!m_loaded) {
        return;
    }
    if (m_document.isEmpty()) {
        showBoardHint(QStringLiteral("板上还没有内容"));
        return;
    }
    if (!ConfirmDialog::askDestructive(
            this, QStringLiteral("清空分析板"),
            QStringLiteral("确定要清空这块板吗？全部卡片、连线和区域都会移除。\n"
                           "清空后仍可撤销一次。"),
            QStringLiteral("清空"), 220)) {
        return;
    }
    // 对话框开着的这段时间里窗口可能已被程序性关掉（重开探针、删目标、应用收尾）：
    // 与模板选择同一条守卫，不要在已隐藏 / 待销毁的窗上继续改文档。
    if (!isVisible()) {
        return;
    }
    commitActiveEditor();
    cancelLink();
    if (m_scene != nullptr) {
        m_scene->clearSelection();
    }
    pushUndo();
    m_edit.clearBoard();
    scheduleSave();
    updateHistoryButtons();
    showBoardHint(QStringLiteral("已清空，可撤销；想重新套模板点顶部「模板」"));
}

void BoardWindow::fitBoard()
{
    if (m_view == nullptr || m_scene == nullptr) {
        return;
    }
    // “适应”跟眼睛看到的一致：区域 + 当前筛选后仍可见的卡；被搜索/类型筛选
    // 隐藏的卡不参与。可平移范围仍是整块板（BoardScene::contentBounds），
    // 所以取消筛选时隐藏的卡不会因为 sceneRect 缩水而变得不可达。
    const QRectF visible = m_scene->visibleContentBounds();
    if (visible.isEmpty()) {
        if (!boardContentBounds(m_document.frames, m_document.cards).isEmpty()) {
            showBoardHint(QStringLiteral("当前筛选没有可见卡片"));
            return;
        }
        m_view->fitToContent(QRectF());
        return;
    }
    m_view->fitToContent(visible);
}

void BoardWindow::showInitialView()
{
    if (m_view == nullptr || m_scene == nullptr) {
        return;
    }
    // 已有板：回上次离开时的位置和缩放（旧文件没有 Saved 标记，走下面的适应）。
    if (m_document.viewportSaved) {
        m_view->restoreView(m_document.viewportCenter, m_document.zoom);
        return;
    }
    // 第一次打开（模板/空板）：按当前可见内容适应；万一所有卡都被藏起来，
    // 仍按整块板给出一个能看的位置，不留在一个随机视角上。
    QRectF bounds = m_scene->visibleContentBounds();
    if (bounds.isEmpty()) {
        bounds = boardContentBounds(m_document.frames, m_document.cards);
    }
    m_view->fitToContent(bounds, kBoardOpenMinZoom);
}

void BoardWindow::debugCreateNote(const QString &text, const QPointF &scenePos)
{
    probes::forBoard(*this).debugCreateNote(text, scenePos);
}

void BoardWindow::debugEditFirstNote()
{
    probes::forBoard(*this).debugEditFirstNote();
}

void BoardWindow::debugCommitFirstNote(const QString &text)
{
    probes::forBoard(*this).debugCommitFirstNote(text);
}

void BoardWindow::debugAddFirstSources()
{
    probes::forBoard(*this).debugAddFirstSources();
}

void BoardWindow::debugSelectSourceTab(int tab)
{
    probes::forBoard(*this).debugSelectSourceTab(tab);
}

int BoardWindow::debugSourceRowCount() const
{
    return probes::forBoard(*const_cast<BoardWindow *>(this)).debugSourceRowCount();
}

void BoardWindow::debugBuildPhase4()
{
    probes::forBoard(*this).debugBuildPhase4();
}

void BoardWindow::debugSelectFirstFrame()
{
    probes::forBoard(*this).debugSelectFirstFrame();
}

void BoardWindow::debugExpandInspectorGroup(int role)
{
    probes::forBoard(*this).debugExpandInspectorGroup(role);
}

void BoardWindow::debugSetSearch(const QString &text)
{
    probes::forBoard(*this).debugSetSearch(text);
}

void BoardWindow::debugSetFocusOnly(bool enabled)
{
    probes::forBoard(*this).debugSetFocusOnly(enabled);
}

void BoardWindow::debugWriteBackFirstOutcomes()
{
    probes::forBoard(*this).debugWriteBackFirstOutcomes();
}

void BoardWindow::debugSwitchDataPath(const QString &path)
{
    probes::forBoard(*this).debugSwitchDataPath(path);
}

QString BoardWindow::debugVideoOverlayFields() const
{
    return probes::forBoard(*const_cast<BoardWindow *>(this)).debugVideoOverlayFields();
}

QString BoardWindow::debugBoardMediaState() const
{
    return probes::forBoard(*const_cast<BoardWindow *>(this)).debugBoardMediaState();
}

void BoardWindow::debugDeletePlayingCard()
{
    probes::forBoard(*this).debugDeletePlayingCard();
}

void BoardWindow::debugUndo()
{
    probes::forBoard(*this).debugUndo();
}

void BoardWindow::debugStopPlaybackIfOwner()
{
    probes::forBoard(*this).debugStopPlaybackIfOwner();
}

void BoardWindow::debugPlayFirstVideo()
{
    probes::forBoard(*this).debugPlayFirstVideo();
}

void BoardWindow::debugPlayFirstVoice()
{
    probes::forBoard(*this).debugPlayFirstVoice();
}

void BoardWindow::debugRunBoardVoiceProbe(const QString &reportPath, const QString &pngPath)
{
    probes::forBoard(*this).debugRunBoardVoiceProbe(reportPath, pngPath);
}

void BoardWindow::debugRunBoardVideoClickProbe(const QString &reportPath, int clicks)
{
    probes::forBoard(*this).debugRunBoardVideoClickProbe(reportPath, clicks);
}

void BoardWindow::debugRunBoardVideoPerfProbe(const QString &reportPath)
{
    probes::forBoard(*this).debugRunBoardVideoPerfProbe(reportPath);
}

void BoardWindow::debugSwitchFirstTwoVideos(const QString &reportPath)
{
    probes::forBoard(*this).debugSwitchFirstTwoVideos(reportPath);
}

void BoardWindow::debugHoverFirstVideoProgress(qint64 positionMs)
{
    probes::forBoard(*this).debugHoverFirstVideoProgress(positionMs);
}

void BoardWindow::debugZoomTo100()
{
    probes::forBoard(*this).debugZoomTo100();
}

} // namespace jiwei