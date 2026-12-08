// 分析板窗口（Phase 2/3/4）：C 布局壳 + QGraphicsView 画布 + 便签 +
// 时间线/附件/子目标来源栏 + 活引用卡（含墓碑与媒体缩略图）+
// 区域拖动 / 连线（文本/颜色/粗细/单向双向）/ 角色 / 搜索与右栏结论行动 / 写回与数据目录重载。
// Phase 6 的探针与性能预算另算。
//
// 一个目标一块板；同一目标只开一个窗（GoalsPage 的注册表，沿用时间线窗的形状）。
// 板文件在 <dataPath>/boards/<goalId>.json，由 BoardStore 原子写。
#pragma once

#include <QString>
#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <memory>

#include "appcontext.h"
#include "controls/SearchDebounce.h"
#include "data/BoardModel.h"
#include "data/BoardLinkPreset.h"
#include "data/BoardStore.h"
#include "windows/AttachmentFileFacts.h" // 一轮事实表：刷新那一拍只量一次（ADR-0052 / 07）
#include "windows/BoardDataPath.h"
#include "windows/BoardHistory.h"
#include "windows/BoardEdit.h"
#include "windows/BoardInspector.h"
#include "windows/BoardSource.h"
#include "windows/BoardSceneUpdate.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTimer;
class QVBoxLayout;
class QColor;
class QAbstractButton;

namespace jiwei
{

class BoardCardItem;
class BoardMediaRuntime;
class BoardScene;
class BoardSourceRail;
class BoardView;
struct BoardEditResult;
struct MediaCaches;

namespace probes
{
class BoardProbes; // 探针面（候选 05）：26 个 --debug-* 流程住在 probes/BoardProbes。
}

class BoardWindow : public QWidget
{
    Q_OBJECT

public:
    BoardWindow(const AppContext &context, const QString &goalId, const QString &goalTitle,
                QWidget *parent = nullptr);
    ~BoardWindow() override;

    QString goalId() const { return m_goalId; }
    /// 目标被删除：关窗但**不写盘**。板窗带 `WA_DeleteOnClose`，真正析构在
    /// `deleteLater` 之后；若这里走普通 close，析构会把刚删掉的板文件写回来。
    void discardWithoutSaving();

    /// 探针用：在固定世界坐标加一张带文字的便签（不打开编辑器），核对新版式。
    void debugCreateNote(const QString &text, const QPointF &scenePos);
    void debugEditFirstNote();
    void debugCommitFirstNote(const QString &text);
    int debugCardCount() const { return m_document.cards.size(); }
    /// 探针用：把第一条时间线记录、第一个附件、第一个子目标加到固定位置（走与来源栏
    /// 双击/拖放同一条 `addSourceAt`，不另写一份建卡逻辑）。
    void debugAddFirstSources();
    void debugSelectSourceTab(int tab);
    int debugSourceRowCount() const;
    /// 探针用：铺一组带角色的便签与四种连线（截图核对连线/右栏/低缩放标签）。
    void debugBuildPhase4();
    /// 探针用：选中第一个区域（截图核对右栏的区域属性 / 颜色行）。
    void debugSelectFirstFrame();
    /// 探针用：展开右栏某个类型分组（0=便签…4=行动），核对分组行与展开态。
    void debugExpandInspectorGroup(int role);
    void debugSetSearch(const QString &text);
    void debugSetFocusOnly(bool enabled);
    /// 探针用：直接把第一张结论写回为决策、第一张行动写回为子目标（不弹确认框）。
    void debugWriteBackFirstOutcomes();
    /// 探针用：走与设置页同一条 `AppContext::applyDataPath`，核对板窗按新目录重载。
    void debugSwitchDataPath(const QString &path);
    /// Phase 6 探针：铺 500 卡 / 1000 线的压力板，量平移/缩放、可见缩略图、
    /// 写出几何报告；`pngPath` 非空时再落一张截图。
    void debugRunAnalysisProbe(const QString &reportPath, const QString &pngPath = QString());
    /// 票 05 的最小探针字段：`hostVisible` / `hostRect` / `controlRect`（完整
    /// `--debug-board-media` 是 07，不在这里抢）。
    QString debugVideoOverlayFields() const;
    /// 票 07 的 A 场景：20 张视频卡 → 25% → 100% → 逐卡可见 → 播放 → 停播 → 关板，
    /// 按相位报内存/抽帧计数/解码名额等待/宿主几何。`openMs` = 板窗构造 + 上屏到此刻。
    /// 板自己收尾（关窗 → `destroyed` 里写报告并退出）。
    void debugRunBoardMediaProbe(const QString &reportPath, const QString &pngPath = QString(),
                                 qint64 openMs = -1, quint64 baselinePrivateBytes = 0,
                                 quint64 baselineWsBytes = 0);
    /// 票 13 的纯缩略图账：让 `--debug-board-media` **不播放**，只走
    /// 开板 → 25% → 100% → 逐卡 → 关板。这样 `eachCard - baseline` 是纯缩略图峰值、
    /// `afterClose - baseline` 是"没播放过的进程"关板后增量（08 修订的两个数）。
    void debugSkipPlaybackForMediaProbe();
    /// 票 07 的 C/D/E 场景读同一份"现在在放什么"：模型状态 + source 是否清掉 + 宿主几何。
    QString debugBoardMediaState() const;
    /// 票 07 的 E 场景：删掉当前正在播的那张卡（走与右键删除同一条 `deleteCardById`）。
    void debugDeletePlayingCard();
    /// 票 07 的 E 场景：撤销上一次删除（走与 Ctrl+Z 同一条 `undo()`）。
    void debugUndo();
    /// 票 07 的 C 场景：走与 `closeEvent` 同一条 owner 判定停播（探针在关窗卡住前读状态）。
    void debugStopPlaybackIfOwner();
    /// 探针：播放板上第一张视频卡（与点播放三角走同一条路）。
    void debugPlayFirstVideo();
    /// 探针：播放板上第一张语音卡（与点内联播放条走同一条路）。
    void debugPlayFirstVoice();
    /// 探针：播放第一张语音卡 → 等 1.5 秒 → 报模型状态、卡面播放条与截图。
    void debugRunBoardVoiceProbe(const QString &reportPath, const QString &pngPath = QString());
    /// 探针：起播第一张视频卡后，在画面中心连点 `clicks` 次，逐次报播放/暂停状态。
    void debugRunBoardVideoClickProbe(const QString &reportPath, int clicks);
    void debugRunBoardVideoPerfProbe(const QString &reportPath);
    /// 探针：播第一张视频卡 → 等它出帧 → 切到第二张 → 回到第一张截图。
    /// 用来核对“切走的那张卡停在最后一帧”，不是回落到抽帧缩略图。
    void debugSwitchFirstTwoVideos(const QString &reportPath = QString());
    void debugHoverFirstVideoProgress(qint64 positionMs);
    /// 探针：把板缩到 100%（截图核对卡内 H5 控制条）。
    void debugZoomTo100();

signals:
    /// 引用卡“打开来源”：语音/时间线条目由目标页打开或抬起该目标的时间线窗。
    void timelineRequested(const QString &goalId);
    /// 写回后的子目标/过程分析“打开”：由目标页打开目标详情。
    void goalDetailRequested(const QString &goalId);

protected:
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;

private:
    /// 探针面：一条声明换整册搬家（与时间线窗同一条接缝，ADR-0038 / 候选 05）。
    friend class probes::BoardProbes;

    QWidget *buildHeader();
    QWidget *buildRail();
    QWidget *buildInspector();
    void loadDocument();
    void chooseTemplateIfNeeded();
    void applyTemplate(bool retro);
    /// 清空后/任何时候从菜单整板替换为模板；有内容先确认，可撤销。
    void applyTemplateAsEdit(bool retro);
    void showTemplateMenu();
    void rebuildScene();
    /// 整板重建之后的共同收尾（索引/来源栏/过滤/右栏）。`changedCardIds` / `full`
    /// 说明这一拍文档里真正变了哪些卡；右栏只重算这些。
    void afterSceneChanged(const QSet<QString> &changedCardIds = {}, bool full = false);
    /// 一次「文档 / 来源变了」的收尾：派生事实按**固定顺序**刷新一次。
    /// 三个入口（构造、补丁 / 重建、来源刷新）只负责算「这一拍变了什么」。
    struct BoardRefresh
    {
        QSet<QString> changedCards;
        bool full = false;
        /// 有卡增删/挪位（补丁 / 整板重建）；来源刷新只改字段，不必重建下标。
        bool indexDirty = false;
        /// 板的引用身份可能变了：需要重算来源栏的「已在板上」集合。
        bool railDirty = false;
        /// 这一拍有媒体卡变化：需要重算媒体事实（便签/文本编辑不重算）。
        bool mediaDirty = false;
    };
    void refreshDerivedFacts(const BoardRefresh &refresh);
    void afterSceneChanged(const BoardRefresh &refresh);
    /// 补丁 → 这一拍各派生事实要刷新的范围；只算一次。
    BoardRefresh refreshForPatch(const BoardDocumentPatch &patch) const;
    /// 结构性编辑：`BoardEdit` 改完文档后，把它算出的补丁交给同一个落点。
    void applyBoardEdit(const BoardEditResult &edit);
    /// 补丁的**唯一落点**：场景增量 + 收尾刷新 + 排保存。
    /// 普通编辑（经端口）、撤销/重做与探针都走这里。
    void applyBoardPatch(const BoardDocumentPatch &patch);
    /// watcher 的 dataChanged 合并成一次读（多文件变化/连续写盘只取最后一拍）。
    void scheduleSourceRefresh();
    /// 重读该目标的时间线 + 目标树，并**就地**刷新引用卡（不重建场景、不改位置）。
    void refreshFromSources();
    /// 板上的引用身份 → 来源栏的“已在板上”标记。
    void updateRailOnBoard();
    /// 把一个来源放到画布上；同一来源已在板上时只定位已有卡。
    void addSourceAt(const BoardSourceRef &ref, const QPointF &scenePos);
    void openSourceCard(const QString &cardId);
    /// 附件卡右键：打开所在目录 / 复制绝对路径 / 把丢失的附件指到新位置（板内引用）。
    void revealAttachmentCard(const QString &cardId);
    void copyAttachmentCardPath(const QString &cardId);
    void relocateAttachmentCard(const QString &cardId);
    void keepCardAsNote(const QString &cardId);
    void deleteCardById(const QString &cardId);
    void showCardMenu(const QString &cardId, const QPoint &globalPos);

    // ---- Phase 4：角色 / 连线 / 区域 / 搜索与类型筛选 ----
    void setCardRole(const QString &cardId, BoardCardRole role);
    void setCardText(const QString &cardId, const QString &text);
    /// 正文样式（ADR-0159）：字号 / 颜色（无效色 = 回主题默认）/ 加粗 / 斜体 / 对齐。
    void setCardTextSize(const QString &cardId, int pixelSize);
    void setCardTextColor(const QString &cardId, const QColor &color);
    void pickCardTextColor(const QString &cardId);
    void setCardTextBold(const QString &cardId, bool bold);
    void setCardTextItalic(const QString &cardId, bool italic);
    void setCardTextAlign(const QString &cardId, BoardTextAlign align);
    /// 选中连线的走形：曲线 / 直线 / 手动（手动会先取当前曲线的中点作为初始弯折）。
    void setLinkShape(const QString &linkId, BoardLinkShape shape);
    /// 连线属性：文本（空 = 类型默认）、颜色（空 = 类型默认）、粗细、单向/双向。
    void setLinkText(const QString &linkId, const QString &text);
    /// 是否在线上显示文本（文字内容保留，只切显示）。
    void setLinkTextVisible(const QString &linkId, bool visible);
    void setLinkColor(const QString &linkId, const QColor &color);
    void pickLinkColor(const QString &linkId);
    void setLinkWidth(const QString &linkId, qreal width);
    /// 滑杆拖动中的实时预览：不逐格落撤销，松手（或空闲）合成一条。
    void previewLinkWidth(const QString &linkId, qreal width);
    void finishLinkWidthPreview();
    void setLinkDirection(const QString &linkId, bool bidirectional);
    void loadLinkPresets();
    void saveLinkPresets();
    void applyLinkPreset(const QString &linkId, const QString &presetId);
    void addLinkPreset();
    void renameLinkPreset(const QString &presetId);
    void updateLinkPresetFromCurrent(const QString &presetId);
    void resetLinkPreset(const QString &presetId);
    void showLinkPresetMenu(const QString &presetId, const QPoint &globalPos);
    /// 当前线改了颜色/线型/粗细：把它记回最近应用的标签（只影响那一个标签）。
    void syncActiveLinkPreset(const BoardLink &link);
    void beginLink(const QString &fromId, bool bidirectional);
    void finishLink(const QString &toId);
    void cancelLink();
    void deleteLinkById(const QString &linkId);
    void showLinkMenu(const QString &linkId, const QPoint &globalPos);
    void createFrameAt(const QPointF &scenePos);
    void renameFrame(const QString &frameId, bool pushHistory = true);
    void setFrameTitle(const QString &frameId, const QString &title, bool pushHistory = true);
    void setFrameColor(const QString &frameId, const QColor &color);
    void pickFrameColor(const QString &frameId);
    void refreshFrameColors(const BoardFrame &frame);
    void resizeFrameDialog(const QString &frameId);
    void setFrameSize(const QString &frameId, const QSizeF &size, bool pushHistory = true);
    void deleteFrame(const QString &frameId);
    void showFrameMenu(const QString &frameId, const QPoint &globalPos);
    void restoreCardAutoHeight(const QString &cardId);
    void toggleCardExpanded(const QString &cardId);
    void applyBoardFilter(const QSet<QString> &changedCardIds = {}, bool full = false);
    /// 头部「类型：… ▾」：多选菜单（全部 / 便签 / 问题 / 假设 / 结论 / 行动）。
    void showTypeFilterMenu();
    /// 按钮式菜单的“再点一次关闭”：QMenu 因点击按钮而收起时，按钮的 release
    /// 还会再发一次 clicked；这两个小口子只用来吞掉紧随其后的那一次。
    void armButtonMenuToggleGuard(QPushButton *button);
    bool consumeButtonMenuToggleGuard(QPushButton *button);
    void setRoleFilter(BoardRoleMask mask, bool apply = true);
    void updateTypeFilterButton();
    /// 右栏从窗口里那一份 feed 取已经算好的分组与计数；本身不再扫卡表。
    void refreshInspector();
    /// 已经算过选中项时直接复用，别让一次 selectionChanged 再扫一遍 selectedItems。
    void refreshInspector(const BoardInspectorSelection &selection);
    /// 左素材栏 / 右卡片栏的展开与收起：只动布局宽度，不销毁面板（状态都还在）。
    void setRailExpanded(bool expanded);
    void setInspectorExpanded(bool expanded);
    /// 收起后的小圆钮贴在画布左上/右上；画布尺寸变了就重新贴边。
    void positionPanelReopenButtons();
    /// 侧栏只占窗口宽度，不该让画布内容横跳：变化前后把“窗口中心下的世界点”
    /// 放回原屏幕位置（收起左侧时补一次横向滚动）。
    QPointF boardAnchorScene(QPoint *windowPoint) const;
    void restoreBoardAnchor(const QPointF &scenePoint, const QPoint &windowPoint);
    /// 画布此刻选中了什么（右栏只收这一份值）。
    BoardInspectorSelection inspectorSelection() const;
    void selectCardAndCenter(const QString &cardId);
    void showBoardHint(const QString &text);

    // ---- Phase 5：写回与数据目录切换 ----
    void writeBackCard(const QString &cardId, BoardWriteBackKind kind, bool askConfirm = true);
    void openWriteBack(const QString &cardId);
    void applyWriteBackToHistory(const QString &cardId, const BoardWriteBack &writeBack);
    /// AppContext 换目录前的守卫：旧板能不能安全留在旧目录（存不进去就拒绝整次切换）。
    bool prepareLeavingDataPath();
    void rebindDataPath();

    QPointF viewCenterScene() const;
    /// 时长文案只读这一轮已经量好的事实；不再自己 `QFileInfo::exists`（架构审查 07）。
    QString attachmentDurationText(int kind, const QString &fullPath,
                                   const attachment_file_facts::Facts &facts) const;

    // ---- 板内媒体：运行时在 windows/BoardMediaRuntime ----
    /// 卡上的播放键：这一张（视频/语音）起播或暂停。
    void toggleBoardMedia(const QString &cardId);
    /// Space / 播放键：在播的暂停/继续，否则起播选中的那张。
    void toggleCurrentPlayback();
    void seekBoardMedia(const QString &cardId, qint64 positionMs);
    void stopBoardVideo();
    const TimelineEntrySnapshot *entryById(const QString &entryId) const;
    const GoalRow *goalRowById(const QString &goalId) const;
    void commitActiveEditor();
    void syncDocumentFromItems();
    /// API 编辑前的收尾：提交编辑器、对齐文档、flush 上一条手势；**不压起点**。
    /// 定向补丁由 `BoardEdit` 自己落历史。
    void pushUndo();
    /// 自由手势的起点：在 `pushUndo()` 之后再记一份 before，松手时算差量。
    void beginGestureUndo();
    /// 把 `m_history` 记下的起点 → `m_document` 的差量落进撤销栈；空差量丢弃。
    void flushHistory();
    /// 一次拖动/缩放松手：结束手势并把补丁落栈。
    void finishGesture();
    void rebuildCardIndex();
    BoardCard *cardById(const QString &id);
    const BoardCard *cardById(const QString &id) const;
    void undo();
    void redo();
    void updateHistoryButtons();
    void scheduleSave();
    bool saveNow();
    void setSaveStatus(const QString &text, bool error = false);
    void createNoteAt(const QPointF &scenePos);
    void deleteSelected();
    /// 清空整块板（卡 / 连线 / 区域）；先确认，清空后仍可一次撤销。
    void clearBoard();
    void fitBoard();
    /// 打开 / 换数据目录后的第一视角：适应内容，但不低于 `kBoardOpenMinZoom`。
    void showInitialView();

    const AppContext &m_context;
    QString m_goalId;
    QString m_goalTitle;
    /// 板文件/附件当前绑定的数据目录；与 `m_context.dataPath` 不同就重载（Phase 5）。
    /// 换目录的“先验证、后提交”状态也收在这里（见 windows/BoardDataPath.h）。
    board_data_path::Binding m_boundPath;
    /// 在 AppContext 那边登记换目录守卫的令牌（构造登记、析构注销）。
    int m_dataPathGuardToken = 0;
    /// 来源刷新这一轮的文件事实（存在 / 大小）。作用域只在 `refreshFromSources()` 里：
    /// 来源卡、时长文案与媒体运行时读同一份，出轮即清（ADR-0052）。
    mutable attachment_file_facts::RoundFacts m_fileFactsRound;
    BoardStore m_store;
    /// 板的内容与撤销历史归它；窗口只借一份引用读/写。
    BoardEdit m_edit;
    BoardDocument &m_document;

    /// 应用级媒体缓存的租约（与时间线窗共用同一份）：卡片可见时才解码缩略图。
    /// 声明在场景之前：板窗析构时先清场景（取消在飞的抽帧），再释放租约。
    std::shared_ptr<MediaCaches> m_mediaCacheLease;

    BoardScene *m_scene = nullptr;
    BoardView *m_view = nullptr;
    /// 板内媒体运行时（播放模型订阅 + 浮层 + 卡面 + 几何）：见 BoardMediaRuntime。
    BoardMediaRuntime *m_mediaRuntime = nullptr;
    BoardSourceRail *m_rail = nullptr;
    /// 包住来源栏的那块壳（固定 240）；收起时整块隐藏，画布拿到这 240。
    QWidget *m_railPanel = nullptr;
    QLabel *m_saveStatus = nullptr;
    /// 保存状态前的小圆点：绿=已保存，橙=编辑中/新板，红=失败。
    QLabel *m_saveDot = nullptr;
    QLabel *m_linkHint = nullptr;
    QPushButton *m_undoBtn = nullptr;
    QPushButton *m_redoBtn = nullptr;
    QPushButton *m_clearBtn = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    /// 画布搜索与来源栏共用同一条 200ms 去抖：连续 N 键只全扫一次。
    SearchDebounce m_boardSearchDebounce{[this]() {
        applyBoardFilter(QSet<QString>(), true);
        refreshInspector();
    }};
    QPushButton *m_typeFilterButton = nullptr;
    /// 头部「模板」：清空后/任何时候整板替换模板（可撤销）。
    QPushButton *m_templateButton = nullptr;
    /// 刚被“点按钮关掉”的那个菜单属于哪个按钮；`clicked` 紧接着到达时要吞掉。
    QPushButton *m_menuToggleGuardButton = nullptr;
    qint64 m_menuToggleGuardUntilMs = 0;
    /// 面板收起后贴在画布边缘的展开钮（父控件是 m_view，不占布局宽度）。
    QPushButton *m_railReopen = nullptr;
    QPushButton *m_inspectorReopen = nullptr;
    bool m_railExpanded = true;
    bool m_inspectorExpanded = true;
    QTimer *m_saveTimer = nullptr;
    QTimer *m_sourceRefreshTimer = nullptr;

    // 右栏：选中项工具 + 按类型分组的便签列表。装配、分组、指纹与空态都在 BoardInspector。
    BoardInspector *m_inspector = nullptr;
    /// 筛选结果、可见/总数、右栏五组内容只在这里算一次（ADR-0120）。
    BoardInspectorFeed m_inspectorFeed;
    /// 0 = 全部；非 0 只显示这些角色的便签（引用卡随之隐藏）。
    BoardRoleMask m_roleFilter = 0;

    QString m_linkFromId;
    bool m_linkBidirectional = false;
    QVector<BoardLinkPreset> m_linkPresets;
    QString m_linkPresetPath;
    /// 滑杆拖动中：已压过撤销起点，逐格只更新文档，松手/空闲再落一条历史。
    bool m_linkWidthPreviewActive = false;
    int m_linkWidthPreviewSerial = 0;
    QString m_linkWidthPreviewLinkId;
    /// 正在就地编辑的便签（没有则为空）。选中别的卡时先把它提交，
    /// 这样“点别处”不会像旧版那样在 focusOut 里悄悄结束输入。
    QString m_editingCardId;
    /// 正在编辑的这张卡正在被拖动：位移并进同一条编辑撤销步，等编辑收尾再 flush。
    bool m_editDragActive = false;
    /// 画布外的点击已经排了一次“先提交再处理点击”，同一次点击不要排第二次。
    bool m_commitOnClickScheduled = false;
    /// 后台期间 goals.json 变过：回前台时补一次来源刷新（不在后台白取数）。
    bool m_sourceRefreshPending = false;

    /// 最近一次读到的来源（板窗构造时与 DataChange 后刷新；来源栏与“加到画布”共用这一份）。
    QVector<TimelineEntrySnapshot> m_entries;
    /// 来源栏用的目标切片：板目标自己（给模型认 depth）+ 直接子目标。
    QVector<GoalRow> m_goalRows;
    /// 板上钉住的子目标卡（可能比直接子目标更深）：按 id 查，刷新卡面时用。
    QHash<QString, GoalRow> m_pinnedGoalRows;
    /// 上一次来源的轻量指纹：goals.json 变了但这块板的来源没变时，整轮刷新直接跳过。
    quint64 m_sourceSignature = 0;
    QString m_sourceNotice;

    BoardHistory &m_history;
    /// 拖动/缩放/编辑进行中：期间 scheduleSave 不落历史，松手才落。
    bool m_gestureActive = false;
    QHash<QString, int> m_cardIndex;
    QString m_loadError;
    QString m_lastSaveError;
    bool m_loaded = false;
    /// 目标已删除：关窗/析构都不再写盘（否则会把删掉的板文件写回来）。
    bool m_discardOnClose = false;
    /// `closeEvent` 已经处理过存盘（成功或用户明确放弃）；析构不再重复存一遍。
    bool m_closeSettled = false;
    bool m_syncing = false;
    bool m_fitDone = false;
    bool m_centered = false;
    bool m_needsTemplate = false;
};

} // namespace jiwei
