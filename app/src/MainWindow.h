// 主窗口外壳：左侧 60px 导航栏 + 四页内容区。
#pragma once

#include <QHash>
#include <QMainWindow>
#include <QPixmap>
#include <QVector>

#include "appcontext.h"
#include "controls/IdleWarmup.h"
#include "session/SessionAdapters.h"
#include "session/SessionRegistry.h"

class QCloseEvent;
class QColor;
class QKeyEvent;
class QLabel;
class QMenu;
class QStackedWidget;
class QPushButton;
class TrayIcon;

namespace jiwei
{
class SettingsPage;
class StatsPage;
class GoalsPage;
class WidgetWindow;
class HomePage;
class AlarmScheduler;
class AlarmRingController;
struct AlarmRing;
class UpdateService;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(const AppContext &context, TimerHandles &handles,
                        bool autostartSession = false, QWidget *parent = nullptr);
    ~MainWindow() override;

    // 小组件窗联动（窗口生命周期管理）。
    /// 从小组件打开主窗：显式回到小组件的计时模式（主页在闹钟时也一样），
    /// 再恢复窗口并落到首页。不能用"当前是不是番茄钟"来比较（07 的 Answer）。
    void showHomeTimerMode(bool pomodoroMode);
    void toggleWidgetWindow();
    /// 第二个进程交棒：唤出已有主窗（取消最小化 / show / raise / activate），再按参数导航。
    void activateFromSecondInstance(const QString &page, bool timer, bool alarm);

    /// 调试入口用：拿当前的小组件实例（它是不带父窗的顶层窗，findChild 找不到）。
    WidgetWindow *widgetWindow() const { return m_widgetWindow; }
    /// 调试入口用：确保小组件已构造并上屏（不受"启用小组件"设置影响；
    /// `--debug-widget-open-mode` 要验打开路径，不能因为设置里关了就空跑）。
    WidgetWindow *debugEnsureWidgetWindow();
    SessionRegistry &sessions() { return m_sessions; }
    /// 调试入口用：会话记录出口（`--debug-clock-gate` 自然完成段读 recordSessionMicros）。
    FileSessionSink &sessionSink() { return m_sessionSink; }
    /// 调试入口用：应用上下文（记录后按 goalsStamp 验下一次读命中快照）。
    const AppContext &context() const { return m_context; }
    /// 调试入口用：全局计时句柄（`--debug-clock-gate` 要把倒计时拨到 2 秒验自然完成）。
    TimerHandles &handles() { return m_handles; }
    /// 调试入口用：两个计时页所在的主页容器（探针要按页取标签，不能按名字 findChild——
    /// 两个页面各有一个同名 `goalNameLabel`，只会拿到先建的那个）。
    HomePage *homePage() const { return m_homePage; }

    /// 调试入口用：托盘图标（--tray-menu-shot）。
    TrayIcon *trayIcon() const { return m_tray; }
    bool hasTray() const;
    bool autostartSession() const { return m_autostartSession; }
    SettingsPage *settingsPage() { ensurePage(3); return m_settingsPage; }
    UpdateService *updateService() const { return m_updates; }

    // 换主题：只换颜色，不重建任何控件（重新求值）。
    // 设置页主题按钮与 --switch-theme 调试参数都走这里。
    void applyTheme(bool dark);

    /// 调试（`--debug-page-timing <file>`）：记录启动首帧、四页构造与每次切换的耗时。
    /// 切换走真实的 `showPage`（含导航按钮的选中态），并额外量"同步 showEvent / 事件循环
    /// 收敛 / 强制重绘"三段；它自己用定时器推进并退出。
    void debugPageTiming(const QString &file);

protected:
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;
    /// 标题栏 ✕ = 收进系统托盘（任务栏按钮消失，进程继续跑）；只有托盘「退出」才结束进程。
    void closeEvent(QCloseEvent *event) override;
    /// 暗色主题下"上屏第一帧白闪"的修复：把系统的 WM_ERASEBKGND 换成用主题底色擦
    /// （见 Theme::eraseWindowBackgroundWithTheme 的说明）。
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    /// Esc：闹钟页可见、无模态框、正在响铃 → 等价「关闭」。页面自己的 keyPress 兜同一件事。
    void keyPressEvent(QKeyEvent *event) override;

private slots:
    void showPage(int index);
    void toggleVisibility();
    void exitApplication();

private:
    void buildNavigation(QWidget *navRail);
    void updateNavIcons();
    /// 导航图标按 (路径, 颜色, dpr) 缓存：一次切页会触发两轮 `updateNavIcons`，8 个图标里
    /// 只有 2 个真的换了颜色；不缓存时每次都要重解析 SVG 并重分配位图。
    QPixmap navIcon(const QString &path, const QColor &color);
    void buildPages();
    /// 候选 5 的测量原型：页面延迟到首次显示 / 启动预热时构造，首帧只付首页。
    /// 页面栈里先放占位控件，保证导航下标不变。
    void ensurePage(int index);
    void connectSettingsPage();
    /// 主窗首次上屏 200 ms 后，把统计/目标页的取数/建卡排成"一步一让"的队列
    /// （`controls/IdleWarmup`，ADR-0072）：不改变可见性、不在这一拍连做两步。
    /// 顶层页面仍 eager 构造：构造本身（尤其第一次 QLineEdit polish）不能推到首次点击。
    void prewarmStartupPages();
    void showWidgetIfEnabled();
    void ensureWidgetWindow();
    /// 托盘按关闭档 + 自启会话创建 / 销毁（运行中改档立即生效）。
    void createTray();
    void destroyTray();
    void refreshTrayForSettings();
    /// 响铃时补一条系统托盘气泡（ADR-0154）；托盘不在时不弹。
    void showAlarmBalloon(const AlarmRing &ring);
    /// 点气泡：恢复主窗并落到首页闹钟模式（不清 ring，页面自己的 10 秒/关闭照旧）。
    void openAlarmPageFromBalloon();
    /// 设置一级导航与「关于」tab 的红点（只在有新版时亮）。
    void refreshUpdateIndicators();

    QStackedWidget *m_pages = nullptr;
    HomePage *m_homePage = nullptr;
    StatsPage *m_statsPage = nullptr;
    GoalsPage *m_goalsPage = nullptr;
    QList<QPushButton *> m_navButtons;
    QHash<QString, QPixmap> m_navIconCache; // 导航图标位图（见 navIcon）
    SettingsPage *m_settingsPage = nullptr;
    /// 未构造页在 `m_pages` 里的占位控件（下标 0 恒为 nullptr；home 永远 eager）。
    QVector<QWidget *> m_pagePlaceholders;
    int m_settingsTab = 0; // 设置页当前分类（页面重建时恢复用；换主题不重建）
    TrayIcon *m_tray = nullptr;
    QMenu *m_trayMenu = nullptr;
    QLabel *m_settingsNavDot = nullptr;
    UpdateService *m_updates = nullptr;
    bool m_autostartSession = false;
    WidgetWindow *m_widgetWindow = nullptr;
    bool m_themeIsDark = false;
    bool m_keepWidgetOnRestore = false; // 托盘打开主窗时保留小组件
    bool m_initialSizeAdjusted = false; // 首次显示时把 800x600 换算为"外框尺寸"（高/宽含标题栏）
    bool m_pageTimingEnabled = false;   // --debug-page-timing：只在这条探针下记构造耗时
    bool m_startupPrewarmScheduled = false; // 预热只在第一次上屏后排一次
    qint64 m_startupVisibleMs = -1;     // 进程开始 → 主窗第一次 showEvent
    qint64 m_emojiWarmMicros = -1;      // --debug-page-timing：首帧后那次 emoji 预热耗时
    QHash<QString, qint64> m_pageBuildMicros; // 页面名 → 构造耗时（µs）
    /// 启动预热的"一步一让"队列（ADR-0072）：统计/目标/设置各占一步，页面可见就跳过。
    IdleWarmup m_prewarm;

    const AppContext &m_context;
    TimerHandles &m_handles;
    // 会话编排的生产适配器：只在装配处认识 AppContext / GoalRepository / AudioService。
    // 声明在 m_sessions 之前，保证它们比注册表活得久（注册表只存引用）。
    RepositoryGoalPort m_sessionGoals;
    FileSessionSink m_sessionSink;
    AudioSoundPort m_sessionSound;
    SessionRegistry m_sessions;
    /// 闹钟调度 + 响铃状态机：与页面同层、由 MainWindow 持有（决定票 05）。
    AlarmScheduler *m_alarmScheduler = nullptr;
    AlarmRingController *m_alarmRing = nullptr;
    int m_currentPage = 0;
};

} // namespace jiwei
