// 桌面小组件窗：小组件。迷你计时器 + 目标快速访问 + 展开控制区。
#pragma once

#include <QWidget>

#include "appcontext.h"
#include "controls/RefreshGate.h"
#include "session/SessionRegistry.h"

class QLabel;
class QPushButton;
class QMenu;
class QTimer;
class QVariantAnimation;
class QSpacerItem;
class QResizeEvent;
class QHideEvent;
class QGraphicsOpacityEffect;
class QPropertyAnimation;

namespace jiwei
{

class WidgetWindow : public QWidget
{
    Q_OBJECT

public:
    WidgetWindow(const AppContext &context, TimerHandles &handles, SessionRegistry &sessions,
                 QWidget *parent = nullptr);

    /// 主页计时状态推进了（由 `SessionRegistry::ticked` 驱动，连接在 MainWindow）：
    /// 小组件与主页在同一个事件周期里刷新，**没有自己的表**——这里
    /// 小组件订阅番茄钟服务/计时服务的属性变更通知。
    void onSessionTicked(jiwei::TimerKind kind);
    /// 计时状态发生**变化**（重置/播放暂停/停止/切换模式/应用设置）后由注册表驱动。
    /// 与 onSessionTicked 的区别：这个还会同步目标按钮（目标可能是在主页改的）。
    void onStateChanged(jiwei::TimerKind kind);

    /// 调试（--debug-dump-widget）：把根布局/左栏/右栏/各按钮的几何写进文本（版式核对用）。
    void dumpGeometry(const QString &file);
    /// 调试（--widget-collapse）：收起/展开一次（核对 430↔220 与右栏显隐）。
    void debugToggleExpanded();
    /// 调试（--widget-hours）：把计时标签强制成带小时位的读数（01:23:45）并重排展开钮，
    /// 核对收起态下"读数变宽后按钮会不会压到秒位"。
    void debugShowHoursReading();
    /// 调试（--widget-goal-menu）：打开目标选择菜单（核对菜单样式与暗色下的文字可读性）。
    void debugOpenGoalMenu();
    /// 调试（--debug-widget-pick-goal）：直接选第一个进行中目标（核对目标按钮文字可读性）。
    void debugPickFirstGoal();
    /// 调试：小组件目标按钮当前文字（探针核对"换目标后页面同步没跟上"用）。
    QString debugGoalButtonText() const;
    /// 调试（--debug-widget-pick-menu）：合成点击一次目标菜单项，走完整链路。
    void debugPickGoalMenu(bool pickNoGoal = false);
    /// 调试（--debug-widget-timer-seed <file>）：切到计时器模式、选一个进行中目标，
    /// 把"秒表当前秒数 vs 该目标累计时长"写进文本。
    ///
    /// 盯的是这条差异：选目标后秒表要按目标累计时长起步，而且**界面读数**必须当拍
    /// 变成新值（小组件标签 + 主页渲染值）；探针不再自己补刷显示。还会来回点一次
    /// 模式切换按钮，确认"倒计时 → 秒表"同样按累计时长起步。
    /// `quitWhenDone=false` 供调用方接着读主页读数/截图（读完自己退）。
    void debugTimerSeedProbe(const QString &file, bool quitWhenDone = true);
    /// 设置文件被外部改了（MainWindow 的 DataChange 分支调用）：白噪音按钮的
    /// 可见性来自 `whiteNoiseEnabled`，它没有自己的信号，由数据变更统一推一次。
    void refreshSettings();
    /// 调试（--debug-widget-mode-sync <file>）：来回切模式，记录目标按钮文字有没有跟着换。
    void debugModeSyncProbe(const QString &file);
    /// 调试（--debug-widget-open-mode）：显式把小组件切到某一计时模式（走真按钮路径），
    /// 并读出它自己当前的模式名。它们只改小组件，不推主页。
    void debugSetTimerMode(bool pomodoro);
    QString debugTimerModeName() const;
    /// 调试（--debug-widget-open-mode）：走"双击打开主窗"的同一条信号路径。
    void debugRequestOpenMainWindow();
    /// 调试（--debug-widget-pick-twice a,b <file>）：同进程连续选两次目标（复现切换目标不更新）。
    void debugPickTwice(int firstIndex, int secondIndex, const QString &resultFile);
    /// 调试（--debug-widget-real-pick <n>）：合成点击目标按钮并用真实事件点菜单第 n 项。
    void debugClickGoalButton();
    void debugClickActiveMenuItem(int index, const QString &resultFile = QString());
    /// 调试追溯（--debug-widget-trace <file>）：设了才把目标菜单的坐标/选中结果落盘。
    void setTracePath(const QString &path) { m_tracePath = path; }
    /// 调试（--debug-widget-sync <file>）：启动番茄钟后，以 20ms 间隔比对
    /// 小组件标签文字与核心状态的分秒，记录"不一致持续多久"。
    void debugSyncProbe(const QString &file);
    /// 调试（--debug-widget-reset-sync <file>）：量"小组件重置 → 主页面刷新"的延迟。
    void debugResetSyncProbe(const QString &file);
    // 最小化联动/托盘开关（不重复创建语义由 MainWindow 控制 show/hide）。
    void applyTopmost(bool topmost);

signals:
    void showMainWindowRequested(bool pomodoroMode);
    /// 小组件改动了计时状态（重置/播放暂停/停止/切换模式）后广播，
    /// 让主页面立刻刷新——这里两边共用同一个服务的属性变更通知。
    /// 少了这条通知，主页面要等自己下一次 1s tick 才显示新状态（"小组件重置后主界面
    /// 晚一拍"）。参数是受影响的一侧。
    void timerStateChanged(jiwei::TimerKind timerKind);
    /// 小组件换了目标后广播（这里小组件改的是共享服务的 `当前目标`，其
    /// `属性变更通知` 直接驱动两个页面刷新）。
    ///
    /// 少了这条，页面只能等自己下一次 1s tick 才跟上——"小组件选目标、主界面慢一拍"
    /// 就是这个。页面收到后走 `updateDisplay()`：换目标会让秒表按新目标的累计时长
    /// 重新起步，只刷目标名会让读数停在旧值（ADR-0002 的修订）。
    void goalChanged(jiwei::TimerKind timerKind);
    /// 调试用：请求 MainWindow 走"页面自己重置"的路径（测 page → widget 方向）。
    void resetRequestedForProbe(jiwei::TimerKind timerKind);

protected:
    void paintEvent(QPaintEvent *event) override;
    /// 隐藏期间只记脏；显示时补一次当前值（ADR-0077）。
    void showEvent(QShowEvent *event) override;
    /// 窗口收起时停掉悬停看门狗（见 ensureHoverWatch）。
    void hideEvent(QHideEvent *event) override;
    /// 收起态的展开钮不在布局里，宽度动画期间每帧重算落点（见 position切换按钮）。
    void resizeEvent(QResizeEvent *event) override;
    /// 鼠标进/出卡片（含子控件之间移动）时重算收起态展开钮的显隐。
    bool eventFilter(QObject *watched, QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    /// 当前模式对应的会话控制器（目标状态经它读写，不再自持副本轮询注册表）。
    SessionController &session() { return m_sessions.at(m_mode); }

    void buildUi();
    void updateDisplay();
    void updateGoalButton();
    void updateGoalButtonStyle();
    void updatePlayPauseIcon(bool running);
    void updateWhiteNoiseButton();
    void updateModeButtons();
    void animateToWidth(int targetWidth);
    /// 展开/收起：插值"展开进度"，右栏/间隙/车道/窗口宽度按同一进度一起变
    /// （见 applyExpandProgress；只动窗口宽度会变成两段位移）。
    void animateExpansion();
    /// 把展开/收起进度落到版式上（0 = 收起，1 = 展开）。
    void applyExpandProgress(double progress);
    /// 展开/收起进度动画是否在跑（读数变宽的那条宽度动画不能和它抢窗口尺寸）。
    bool expansionRunning() const;
    void toggleExpanded();
    /// 摆展开/收起按钮（它不在任何布局里）：展开态居中于左右两栏之间，收起态居中于
    /// 内容右侧的空隙；宽度动画期间按"到目标宽度的进度"线性过渡。
    void positionToggleButton();
    /// 收起态内容的右缘（窗口坐标）：取三行里最宽的一项（目标按钮 120 或实际读数宽度），
    /// 让展开钮的落点跟着 hh:mm:ss 这种变长的读数走，不会压在秒位上。
    int collapsedContentRight() const;
    /// 左栏三行里最宽那一行的实际渲染宽度（目标按钮 120 / 会话标签 / 计时读数）。
    int widestContentWidth() const;
    /// 展开态窗口的目标宽度：至少 430；读数出现小时位时左栏最小宽度会把它顶大（实测 444）。
    int expandedTargetWidth() const;
    /// 按当前鼠标位置决定展开钮显隐（展开态常显；收起态只在鼠标位于卡片内时显示）。
    void updateToggleHover();
    /// 收起态按钮可见期间的轻量看门狗：窗口收放时 Leave 可能不补发，用它复核光标。
    void ensureHoverWatch(bool on);
    /// 淡入/淡出展开钮（不透明度动画；隐藏时不接收鼠标，点击落回窗口拖动）。
    void setToggleVisible(bool visible);
    void selectGoal();
    /// 选完目标后的落点（生产路径与调试探针共用）：写控制器 → 刷本窗读数与按钮 →
    /// 广播给页面。真实目标走页面的 `selectGoal` 语义（停表 + 复位/起步）；
    /// `global-goal` 按当前模式走与页面"清空当前目标"相同的语义。
    void applyPickedGoal(const QString &goalId);

    const AppContext &m_context;
    TimerHandles &m_handles;
    SessionRegistry &m_sessions;
    TimerKind m_mode = TimerKind::Pomodoro;
    bool m_expanded = true;
    bool m_dragging = false;
    QPoint m_dragOffset;

    QLabel *m_sessionLabel = nullptr;
    QLabel *m_timerLabel = nullptr;
    QPushButton *m_goalButton = nullptr;
    QPushButton *m_toggleButton = nullptr;
    /// 收起态展开钮的淡入淡出（`m_toggleVisible` 是目标状态，动画结束后才 hide）。
    QGraphicsOpacityEffect *m_toggleOpacity = nullptr;
    QPropertyAnimation *m_toggleFade = nullptr;
    bool m_toggleVisible = true;
    /// 收起态按钮可见期间复核光标的表（展开/隐藏即停；见 ensureHoverWatch）。
    QTimer *m_hoverWatch = nullptr;
    int m_hoverWatchTicks = 0; // 调试：看门狗拍数（dumpGeometry 用）
    QWidget *m_rightPanel = nullptr;
    /// 右栏固定 200 宽的排版层：外层 `m_rightPanel` 只改可见宽度，这层保持 200 被裁切。
    QWidget *m_rightInner = nullptr;
    /// 左栏与右栏之间的间隙（20 ↔ 0）：展开时拆成左右两半，展开钮居中在它里面；
    /// 收起时两半一起归零，否则左栏被挤偏。
    QSpacerItem *m_columnGap = nullptr;
    QSpacerItem *m_columnGapAfter = nullptr;
    /// 展开态给浮在间隙正中的展开钮留的车道（20 ↔ 0，按钮本身不进布局）。
    QSpacerItem *m_toggleLane = nullptr;
    QPushButton *m_pomodoroModeButton = nullptr;
    QPushButton *m_timerModeButton = nullptr;
    QPushButton *m_resetButton = nullptr;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_modeToggleButton = nullptr;
    QPushButton *m_whiteNoiseButton = nullptr;
    bool m_whiteNoiseInitialized = false;
    bool m_whiteNoiseVisible = false;
    bool m_whiteNoisePlayingState = false;
    bool m_playIconRunning = false;   // 播放/暂停图标当前是否为"暂停"态
    QVariantAnimation *m_widthAnimation = nullptr; // 读数变宽/变窄时的窗口宽度动画
    /// 展开/收起的进度动画（0..1）与当前进度（连点两下从当前进度接着走）。
    QVariantAnimation *m_expandAnimation = nullptr;
    double m_expandProgress = 1.0;
    int m_stateChangedHits = 0;                    // 调试探针：onStateChanged 被调用次数
    QString m_tracePath;                            // 调试追溯文件（空=不落盘）
    QString m_lastPickDebug;                       // 探针：最近一次目标选择的链路记录
    /// 隐藏时的刷新闸门：不可见只记脏，显示时补一次（不再有 100ms 轮询表）。
    RefreshGate m_refreshGate;
};

} // namespace jiwei
