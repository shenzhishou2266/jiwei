// 分析板的探针面（候选 05，第一批）：压力板流程 `--debug-analysis-board`。
//
// 与时间线窗同一条接缝（`probes/TimelineProbes` / ADR-0038）：本册是 `BoardWindow`
// 的 friend，持有窗口成员的**同名引用**，所以流程体可以原样搬过来；窗口里只留一行转发。
// 报告字段、取样点、阈值一个没动——脚本按稳定名字断言。
#pragma once

#include <QObject>
#include <QPixmap>
#include <QString>

#include <memory>

#include "windows/BoardWindow.h"

class QLineEdit;
class QPushButton;

namespace jiwei
{

class BoardDocument;
class BoardHistory;
class BoardMediaRuntime;
class BoardScene;
class BoardView;
class BoardVideoOverlay;
struct MediaCaches;

namespace probes
{

class BoardProbes : public QObject
{
    Q_OBJECT
    friend class BoardWindow;

public:
    explicit BoardProbes(BoardWindow &window);

    /// `--debug-analysis-board <报告> [png]`：500 卡 / 1000 线的压力板。
    void debugRunAnalysisProbe(const QString &reportPath, const QString &pngPath = QString());
    /// `--debug-board-media <报告> [png]`：20 张视频卡，按相位报内存 / 抽帧 / 宿主几何。
    void debugRunBoardMediaProbe(const QString &reportPath, const QString &pngPath = QString(),
                                 qint64 openMs = -1, quint64 baselinePrivateBytes = 0,
                                 quint64 baselineWsBytes = 0);
    /// 让媒体探针不播放，只量纯缩略图浏览 / 关板。
    void debugSkipPlaybackForMediaProbe();

    // `--show board` 的各个小步骤（原 `BoardWindow::debug*`）。
    void debugCreateNote(const QString &text, const QPointF &scenePos);
    void debugEditFirstNote();
    void debugCommitFirstNote(const QString &text);
    void debugAddFirstSources();
    void debugSelectSourceTab(int tab);
    int debugSourceRowCount() const;
    void debugBuildPhase4();
    void debugSelectFirstFrame();
    void debugExpandInspectorGroup(int role);
    void debugSetSearch(const QString &text);
    void debugSetFocusOnly(bool enabled);
    void debugWriteBackFirstOutcomes();
    void debugSwitchDataPath(const QString &path);
    QString debugVideoOverlayFields() const;
    QString debugBoardMediaState() const;
    void debugDeletePlayingCard();
    void debugUndo();
    void debugStopPlaybackIfOwner();
    void debugPlayFirstVideo();
    void debugPlayFirstVoice();
    void debugRunBoardVoiceProbe(const QString &reportPath, const QString &pngPath = QString());
    void debugRunBoardVideoClickProbe(const QString &reportPath, int clicks);
    /// `--debug-board-video-perf`：同一条拖卡在“播放中 / 停播”各跑一遍，报绘制耗时。
    void debugRunBoardVideoPerfProbe(const QString &reportPath);
    void debugSwitchFirstTwoVideos(const QString &reportPath = QString());
    void debugHoverFirstVideoProgress(qint64 positionMs);
    void debugZoomTo100();

private:
    const AppContext &m_context;
    BoardDocument &m_document;
    BoardMediaRuntime *&m_mediaRuntime;
    BoardScene *&m_scene;
    BoardView *&m_view;
    BoardInspector *&m_inspector;
    BoardHistory &m_history;
    QLineEdit *&m_searchEdit;
    QTimer *&m_saveTimer;
    std::shared_ptr<MediaCaches> &m_mediaCacheLease;
    QString &m_goalId;
    bool &m_loaded;
    bool &m_gestureActive;
    /// 只服务探针：`--debug-board-media` 的纯缩略图账（不播放）。
    bool m_debugSkipPlayback = false;
    BoardSourceRail *&m_rail;
    QVector<TimelineEntrySnapshot> &m_entries;
    QVector<GoalRow> &m_goalRows;

    // 窗口方法的转发（流程体里的裸调用保持原样）。
    void rebuildScene();
    void updateHistoryButtons();
    void refreshInspector();
    void applyBoardFilter();
    void syncDocumentFromItems();
    void pushUndo();
    void finishGesture();
    void undo();
    void redo();
    BoardCard *cardById(const QString &id);
    const BoardCard *cardById(const QString &id) const;
    int width() const;
    int height() const;
    bool isVisible() const;
    QPixmap grab();
    quintptr winId() const;
    void activateWindow();
    void raise();
    bool close();
    void stopBoardVideo();
    void toggleBoardMedia(const QString &cardId);
    void addSourceAt(const BoardSourceRef &ref, const QPointF &scenePos);
    void applyBoardEdit(const BoardEditResult &edit);
    void deleteCardById(const QString &id);
    void refreshBoardMedia();
    void refreshFromSources();
    void scheduleSave();
    void writeBackCard(const QString &cardId, BoardWriteBackKind kind, bool askConfirm = true);
    /// 运行时里的浮层 / 当前在播卡（原先是窗口成员）。
    BoardVideoOverlay *overlay() const;
    QString activeCardId() const;

    BoardWindow &m_window;
};

/// 每个窗口一份（挂成窗口的子对象）。
BoardProbes &forBoard(BoardWindow &window);

} // namespace probes
} // namespace jiwei
