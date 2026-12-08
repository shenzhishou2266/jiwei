#include "MainWindow.h"

#include "alarms/AlarmBalloon.h"
#include "alarms/AlarmRingController.h"
#include "alarms/AlarmScheduler.h"
#include "audio/AudioService.h"
#include "controls/ConfirmDialog.h"
#include "controls/GlyphWarmup.h"
#include "controls/LayoutSettle.h"
#include "controls/MenuPanel.h"
#include "controls/SaveFailureText.h"
#include "controls/VectorIcon.h"
#include "data/AlarmRepository.h"
#include "data/Settings.h"
#include "lifecycle/ClosePolicy.h"
#include "lifecycle/SingleInstanceArgs.h"
#include "pages/AlarmPage.h"
#include "pages/HomePage.h"
#include "pages/PomodoroPage.h"
#include "pages/GoalsPage.h"
#include "probes/GoalsProbes.h" // --debug-page-timing 的目标页数字住在探针那一册（ADR-0038）
#include "pages/SettingsPage.h"
#include "pages/StatsPage.h"
#include "pages/TimerPage.h"
#include "theme/Theme.h"
#include "tray/TrayIcon.h"
#include "update/UpdateService.h"
#include "windows/WidgetWindow.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <functional>

namespace jiwei
{
namespace
{
constexpr int kNavRailWidth = 60;
constexpr int kNavButtonSize = 40;  // 设计：40x40 按钮、20x20 图标、圆角 16
constexpr int kNavIconSize = 20;
constexpr int kPageCount = 4;

// 与主窗口版式的图标路径一致（主页/统计/目标/设置）
const QStringList kNavIconPaths = {
    QStringLiteral("M10 20v-6h4v6h5v-8h3L12 3 2 12h3v8z"),
    QStringLiteral("M3 3h18v18H3V3zm5 14h2V7H8v10zm4 0h2V5h-2v12zm4 0h2V9h-2v8z"),
    QStringLiteral("M12 2L2 7l10 5 10-5-10-5zM2 17l10 5 10-5M2 12l10 5 10-5"),
    QStringLiteral("M19.14,12.94c0.04-0.3,0.06-0.61,0.06-0.94c0-0.32-0.02-0.64-0.07-0.94l2.03-1.58"
                   "c0.18-0.14,0.23-0.41,0.12-0.61l-1.92-3.32c-0.12-0.22-0.37-0.29-0.59-0.22"
                   "l-2.39,0.96c-0.5-0.38-1.03-0.7-1.62-0.94L14.4,2.81c-0.04-0.24-0.24-0.41-0.48-0.41"
                   "h-3.84c-0.24,0-0.43,0.17-0.47,0.41L9.25,5.35C8.66,5.59,8.12,5.92,7.63,6.29L5.24,5.33"
                   "c-0.22-0.08-0.47,0-0.59,0.22L2.74,8.87C2.62,9.08,2.66,9.34,2.86,9.48l2.03,1.58"
                   "C4.84,11.36,4.8,11.69,4.8,12s0.02,0.64,0.07,0.94l-2.03,1.58c-0.18,0.14-0.23,0.41-0.12,0.61"
                   "l1.92,3.32c0.12,0.22,0.37,0.29,0.59,0.22l2.39-0.96c0.5,0.38,1.03,0.7,1.62,0.94l0.36,2.54"
                   "c0.05,0.24,0.24,0.41,0.48,0.41h3.84c0.24,0,0.44-0.17,0.47-0.41l0.36-2.54"
                   "c0.59-0.24,1.13-0.56,1.62-0.94l2.39,0.96c0.22,0.08,0.47,0,0.59-0.22l1.92-3.32"
                   "c0.12-0.22,0.07-0.47-0.12-0.61L19.14,12.94z M12,15.6c-1.98,0-3.6-1.62-3.6-3.6"
                   "s1.62-3.6,3.6-3.6s3.6,1.62,3.6,3.6S13.98,15.6,12,15.6z"),
};


QPushButton *makeNavButton(const QString &iconPath, const QString &tooltip)
{
    auto *button = new QPushButton;
    button->setObjectName("navButton");
    button->setCheckable(true);
    button->setFixedSize(kNavButtonSize, kNavButtonSize);
    button->setIconSize(QSize(kNavIconSize, kNavIconSize));
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    button->setToolTip(tooltip);
    return button;
}

} // namespace

MainWindow::~MainWindow()
{
    // AppContext 常比主窗活得久（main 里先删 window、再 reset context）：
    // 回调捕获了 this，必须在这里摘掉，别让后续换目录碰到已析构的主窗。
    m_context.beforeDataPathSwitch = nullptr;
}

bool MainWindow::hasTray() const
{
    return m_tray != nullptr && m_tray->isActive();
}

void MainWindow::createTray()
{    if (m_tray != nullptr) {
        return;
    }
    // 托盘：左键切换主窗口显示，右键菜单
    m_tray = new TrayIcon(QStringLiteral("积微"), this);
    m_trayMenu = new QMenu(this);
    m_trayMenu->addAction(QStringLiteral("显示小组件"), this, &MainWindow::toggleWidgetWindow);
    m_trayMenu->addAction(QStringLiteral("显示主窗口"), this, [this]() {
        // 托盘打开主窗时保留小组件（_keepWidgetOnRestore）。
        // 最小化也算"主窗还没显示出来"：这条路径恢复它时同样别把小组件收掉。
        if (!isVisible() || isMinimized()) {
            m_keepWidgetOnRestore = true;
        }
        toggleVisibility();
    });
    m_trayMenu->addSeparator();
    m_trayMenu->addAction(QStringLiteral("退出"), this, &MainWindow::exitApplication);
    // 托盘右键菜单**不跟随应用主题**：它是系统托盘的一部分，跟着应用切成暗色会跟
    // 系统托盘/其它托盘菜单不是一套观感（Windows 自己的托盘菜单是浅色的）。
    QFont menuFont = m_trayMenu->font();
    menuFont.setHintingPreference(QFont::PreferFullHinting);
    m_trayMenu->setFont(menuFont);
    m_trayMenu->setStyleSheet(QStringLiteral(
        "QMenu { background-color: #FFFFFF; color: #1F1F1F;"
        " border: 1px solid #D0D0D0; padding: 4px;"
        " font-size: %1px; font-family: %2; }"
        "QMenu::item { padding: 10px 16px; background: transparent; }"
        "QMenu::item:selected { background-color: #F3F4F6; }"
        "QMenu::separator { height: 1px; background-color: #E0E0E0; margin: 4px 8px; }")
                                  .arg(kMenuItemPixelSize)
                                  .arg(QString::fromLatin1(kMenuFontFamily)));
    Theme::markFixedColors(m_trayMenu);
    m_tray->setContextMenu(m_trayMenu);
    connect(m_tray, &TrayIcon::leftClicked, this, &MainWindow::toggleVisibility);
    connect(m_tray, &TrayIcon::balloonClicked, this, &MainWindow::openAlarmPageFromBalloon);
}

void MainWindow::destroyTray()
{
    if (m_tray == nullptr) {
        return;
    }
    delete m_tray;
    m_tray = nullptr;
    delete m_trayMenu;
    m_trayMenu = nullptr;
}

void MainWindow::refreshTrayForSettings()
{
    const CloseBehavior behavior = Settings::instance().current().closeBehavior;
    const bool wanted = lifecycle::shouldCreateTray(behavior, m_autostartSession);
    if (wanted && m_tray == nullptr) {
        createTray();
    } else if (!wanted && m_tray != nullptr) {
        // 主窗正隐藏在托盘（只可能是外部改写 settings.json）：先显示主窗再销毁托盘，
        // 否则用户失去入口（ADR-0144）。
        if (!isVisible()) {
            show();
            setWindowState(Qt::WindowNoState);
            activateWindow();
        }
        destroyTray();
    }
}

void MainWindow::showAlarmBalloon(const AlarmRing &ring)
{
    if (m_tray == nullptr || !ring.isRinging()) {
        return;
    }
    const AlarmBalloonText text = alarmBalloonText(ring);
    m_tray->showBalloon(text.title, text.body);
}

void MainWindow::refreshUpdateIndicators()
{
    if (m_updates == nullptr) {
        return;
    }
    const bool hasUpdate = m_updates->hasRedDot();
    if (m_settingsNavDot != nullptr) {
        m_settingsNavDot->setVisible(hasUpdate);
    }
    if (m_settingsPage != nullptr) {
        m_settingsPage->refreshUpdateIndicators();
    }
}

MainWindow::MainWindow(const AppContext &context, TimerHandles &handles,
                       bool autostartSession, QWidget *parent)
    : QMainWindow(parent)
    , m_context(context)
    , m_handles(handles)
    , m_autostartSession(autostartSession)
    , m_sessionGoals(context)
    , m_sessionSink(context)
    , m_sessions(handles, m_sessionGoals, m_sessionSink, m_sessionSound)
{
    // 会话写入失败（手动停止 / 自然完成 / 换目标结算）：控制器不是 QObject，只交回
    // 这一条窄回调；这里装配成"一次失败提示一次"（ADR-0167）。排队到事件循环，
    // 避免在时钟回调里开模态窗；成功路径不会走到这里。
    m_sessions.forEach([this](SessionController &controller) {
        controller.setSessionWriteFailureHandler([this](const QString &error) {
            const QString message =
                saveFailureText(QStringLiteral("这次计时没有记上"), error);
            QMetaObject::invokeMethod(
                this,
                [this, message]() {
                    MessageBoxWindow::information(this, QStringLiteral("记录失败"), message);
                },
                Qt::QueuedConnection);
        });
    });

    // 页面构造耗时只在 --debug-page-timing 下记录（正常启动不多拿时钟、不多留表项）。
    m_pageTimingEnabled =
        QApplication::arguments().contains(QStringLiteral("--debug-page-timing"));

    // 标题就是应用名（与早期实现一致）。构建时间戳不再挂在标题栏上——`--diagnose <file>`
    // 已经能报出 exe 的构建时间与源文件编译时间，排查"跑的是旧 exe"用它即可。
    setWindowTitle(QStringLiteral("积微"));
    resize(800, 600);

    // ---- 闹钟调度 + 响铃（决定票 05：都归 MainWindow 持有，不归闹钟页）----
    // 调度器只读仓库快照；响铃控制器在进入 Ringing 时写 LastFired、出声、起 10 秒表。
    m_alarmScheduler = new AlarmScheduler(
        [this]() {
            return m_context.alarms != nullptr ? m_context.alarms->snapshot() : AlarmsSnapshot{};
        },
        {}, this);
    m_alarmRing = new AlarmRingController(
        [this]() {
            return m_context.alarms != nullptr ? m_context.alarms->snapshot() : AlarmsSnapshot{};
        },
        [this](const QVector<AlarmRingItem> &items, QString *error) {
            if (m_context.alarms == nullptr) {
                if (error != nullptr) {
                    *error = QStringLiteral("闹钟数据未就绪");
                }
                return false;
            }
            QVector<AlarmFiredMark> marks;
            marks.reserve(items.size());
            for (const AlarmRingItem &item : items) {
                AlarmFiredMark mark;
                mark.alarmId = item.alarmId;
                mark.date = item.dueDate.toString(QStringLiteral("yyyy-MM-dd"));
                mark.time = item.dueTime.toString(QStringLiteral("HH:mm"));
                marks.append(mark);
            }
            const AlarmMutationResult result = m_context.alarms->markFired(marks);
            if (!result.success && error != nullptr) {
                *error = result.error;
            }
            return result.success;
        },
        {}, this);
    m_alarmRing->setSoundEnabledSource(
        []() { return Settings::instance().current().notificationSoundEnabled; });
    m_alarmRing->setSoundPort(
        [](const QString &soundName) {
            // 先标记响铃再出声：出声这一下不会让自动提示音钻进来。
            AudioService::instance().setAlarmRinging(true);
            AudioService::instance().playAlarm(soundName);
        },
        []() { AudioService::instance().stopAlarm(); });
    // LastFired 写失败：用与编辑保存同一套「保存失败」提示说一次；
    // 响铃本身不因此停止或缩短（ADR-0132 的数据安全口径）。
    connect(m_alarmRing, &AlarmRingController::markFailed, this,
            [this](const QString &error) {
                MessageBoxWindow::information(
                    this, QStringLiteral("保存失败"),
                    saveFailureText(QStringLiteral("这次响铃记录没能保存"), error));
            },
            Qt::QueuedConnection);
    // 数据目录切换：`AppContext::applyDataPath()` 在换 alarmsPath 前问一声，
    // 正在响的那一轮立即停声并清状态（不跨目录续响）。
    m_context.beforeDataPathSwitch = [this]() {
        if (m_alarmRing != nullptr) {
            m_alarmRing->stop();
        }
    };
    // 退出只停闹钟音频：不等待、不写额外状态。窗口析构里也会停（幂等）。
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, m_alarmRing,
            &AlarmRingController::stop);
    m_alarmRing->setResolve([this](const QVector<AlarmOccurrence> &group, bool fired) {
        m_alarmScheduler->resolve(group, fired);
    });
    connect(m_alarmScheduler, &AlarmScheduler::due, m_alarmRing,
            &AlarmRingController::onDue);
    if (m_context.alarms != nullptr) {
        // 先让响铃控制器按最新快照停 / 减项，再让调度器重排；快照变化可能当场发 due。
        connect(m_context.alarms, &AlarmRepository::changed, m_alarmRing,
                &AlarmRingController::refresh);
        connect(m_context.alarms, &AlarmRepository::changed, m_alarmScheduler,
                &AlarmScheduler::snapshotChanged);
    }

    // 托盘气泡：Windows 单个气泡约 5 秒，时长由系统决定；这里只弹一次。


    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *navRail = new QWidget(central);
    navRail->setObjectName("navRail");
    navRail->setFixedWidth(kNavRailWidth);
    buildNavigation(navRail);
    layout->addWidget(navRail);

    m_pages = new QStackedWidget(central);
    layout->addWidget(m_pages, 1);
    // 应用级更新检查器：先于设置页构造，设置页只观察它（页面重建不会重启检查）。
    m_updates = new UpdateService(this);
    connect(m_updates, &UpdateService::stateChanged, this, &MainWindow::refreshUpdateIndicators);
    connect(m_updates, &UpdateService::aboutSeen, this, &MainWindow::refreshUpdateIndicators);
    buildPages();
    setCentralWidget(central);

    // --timer：以计时器模式启动首页（调试/截图用）；--alarm：以闹钟模式启动。
    // 两者都用显式 setMode：switchTimerMode 的语义只在番茄钟/计时器之间。
    if (QApplication::arguments().contains(QStringLiteral("--timer"))) {
        m_homePage->setMode(HomeMode::Timer);
    }
    if (QApplication::arguments().contains(QStringLiteral("--alarm"))) {
        m_homePage->setMode(HomeMode::Alarm);
    }
    // --autoplay：启动 3 秒后自动开始秒表计时（调试/复现用）
    if (QApplication::arguments().contains(QStringLiteral("--autoplay"))) {
        QTimer::singleShot(3000, this, [this]() {
            if (m_homePage != nullptr) {
                m_homePage->findChild<TimerPage *>()->debugStartStopwatch();
            }
        });
    }
    // --page <name>：直接导航（调试/截图用）
    const QStringList args = QApplication::arguments();
    const int pageArg = int(args.indexOf(QStringLiteral("--page")));
    if (pageArg >= 0 && pageArg + 1 < args.size()) {
        const QString page = args.at(pageArg + 1);
        const int index = page == QStringLiteral("stats")     ? 1
                          : page == QStringLiteral("goals")   ? 2
                          : page == QStringLiteral("settings") ? 3
                                                              : 0;
        showPage(index);
    }

    // 托盘：关闭档 == 收进托盘，或本次是自启会话（ADR-0144）。完全退出档手动启动不建托盘。
    // `--tray-menu-shot` 需要托盘菜单：探针下强制按收托盘档跑（否则完全退出档没有菜单可截）。
    const bool forceTrayProbe =
        QApplication::arguments().contains(QStringLiteral("--tray-menu-shot"));
    if (forceTrayProbe
        || lifecycle::shouldCreateTray(Settings::instance().current().closeBehavior,
                                       m_autostartSession)) {
        createTray();
    }

    // 启动即评估一次（catchUpFrom = now - 120s）：应用启动晚了一分钟 / 休眠醒来仍补响。
    // 放在托盘之后：启动补响可能当场发 due，气泡需要托盘已经建好（ADR-0154）。
    m_alarmScheduler->start();

    m_themeIsDark = Theme::isDark();
    Theme::registerThemeWindow(this);

    // 派生状态的跟随：计时/番茄钟句柄在创建时按当时的时长设置装配，句柄内部只在
    // 「空闲」时接受新设置。此前只有设置页自己的
    // `settingsSaved` 会触发这次更新，于是**外部写入者**（早期实现、另一个实例）改了
    // 番茄钟时长后，界面读到的快照是新的、句柄还是旧的。这里接到统一的数据变更上，
    // 但**只认 settings.json**（ADR-0074）：goals/sessions 的变化与计时设置无关。
    connect(m_context.watcher, &Watcher::dataChangedPaths, this,
            [this](const QVector<QString> &paths) {
                if (anyPathChanged(paths, {Settings::filePath()})) {
                    m_handles.reloadIfIdle();
                    // 关闭档 / 自启 / 更新检查的持久化字段都可能被外部改写：
                    // 托盘立即跟上，更新检查器重读四个字段（ADR-0144 / ADR-0142）。
                    refreshTrayForSettings();
                    if (m_updates != nullptr) {
                        m_updates->reloadFromSettings();
                    }
                    refreshUpdateIndicators();
                    if (m_alarmRing != nullptr) {
                        // 响铃中关掉「启用提示音」：立即停声，卡片与 10 秒继续；
                        // 再打开不续响（决定票 05）。数据目录切换那一路由
                        // `AppContext::beforeDataPathSwitch` 在换路径前先停。
                        m_alarmRing->reapplySoundSetting();
                    }
                    // 外部改音量也要作用到两路输出（不只是拖设置页滑杆那一下）。
                    AudioService::instance().setNotificationVolume(
                        Settings::instance().current().notificationSoundVolume);
                    // 白噪音开关没有自己的信号（外部写 settings.json 时尤其如此）：
                    // 页面与小组件经数据变更统一补一次；隐藏页只记脏（ADR-0077）。
                    if (m_homePage != nullptr) {
                        m_homePage->pomodoroPage()->updateDisplay();
                        m_homePage->timerPage()->updateDisplay(false);
                    }
                    if (m_widgetWindow != nullptr) {
                        m_widgetWindow->refreshSettings();
                    }
                }
            });

    // 导航图标是烘焙好的位图，取的是主题次级文字色：换主题要按新主题色重渲染
    Theme::onThemeChanged(this, [this]() {
        m_navIconCache.clear(); // 主题色变了：旧位图作废（换主题本来就会重画一轮）
        updateNavIcons();
    });
}

void MainWindow::buildPages()
{
    // 启动/按需构造页面（页面内配色在构造期取 Theme::current()）。换主题只走
    // `Theme::apply()`，不重建任何页面；这里不会在切主题时被调用。
    const int current = m_pages->currentIndex();
    // 设置页当前分类要留住：页面若因其它原因重建，仍回到原来的 tab。
    if (m_settingsPage != nullptr) {
        m_settingsTab = m_settingsPage->currentTab();
    }
    while (m_pages->count() > 0) {
        QWidget *page = m_pages->widget(0);
        m_pages->removeWidget(page);
        page->deleteLater();
    }
    // 旧页已经交给 deleteLater；把指针先置空，下面的延迟构造才认得出“还没建”。
    m_statsPage = nullptr;
    m_goalsPage = nullptr;
    m_settingsPage = nullptr;
    m_pagePlaceholders.clear();

    // 每页构造耗时（--debug-page-timing）：只在这条探针下计时，正常启动只是四次 if。
    QElapsedTimer buildTimer;
    const auto beginBuild = [this, &buildTimer]() {
        if (m_pageTimingEnabled) {
            buildTimer.start();
        }
    };
    const auto endBuild = [this, &buildTimer](const char *name) {
        if (m_pageTimingEnabled) {
            m_pageBuildMicros.insert(QString::fromLatin1(name), buildTimer.nsecsElapsed() / 1000);
        }
    };

    beginBuild();
    m_homePage = new HomePage(m_context, m_handles, m_sessions, m_pages);
    endBuild("home");
    if (m_alarmRing != nullptr && m_homePage->alarmPage() != nullptr) {
        // 响铃状态机归 MainWindow；页面只是它的视图（决定票 05）。
        connect(m_alarmRing, &AlarmRingController::ringingChanged, m_homePage->alarmPage(),
                &AlarmPageWidget::setRinging);
        // 响铃状态与音频后端解耦：页面画卡片，AudioService 据此让自动提示音让路。
        connect(m_alarmRing, &AlarmRingController::ringingChanged, this,
                [this](const AlarmRing &ring) {
                    AudioService::instance().setAlarmRinging(ring.isRinging());
                    if (ring.isRinging()) {
                        showAlarmBalloon(ring);
                    }
                });
        connect(m_homePage->alarmPage(), &AlarmPageWidget::ringingCloseRequested, m_alarmRing,
                &AlarmRingController::closeRing);
        // 进度条与 10 秒状态共用控制器的时钟（探针假时钟也不会让两者各走一套）。
        m_homePage->alarmPage()->setClock([this]() { return m_alarmRing->now(); });
        // 页面构造晚于响铃时按当前状态补画；10 秒已过则 Idle。
        m_homePage->alarmPage()->setRinging(m_alarmRing->state());
    }
    // 唯一时钟源：推进两个计时器并广播 `ticked`（这里两个服务各自的
    // 计时器）。页面与小组件都只是订阅者，不再自持推进定时器。
    m_sessions.startClock();
    m_pages->addWidget(m_homePage);
    // --settings-tab <n>：设置页初始分类（调试/截图用），随后由用户实际停留的分类接管。
    // 必须在构造 SettingsPage 之前解析（eager 分支也用它）。
    const QStringList args = QApplication::arguments();
    const int tabArg = int(args.indexOf(QStringLiteral("--settings-tab")));
    if (tabArg >= 0 && tabArg + 1 < args.size()) {
        m_settingsTab = qBound(0, args.at(tabArg + 1).toInt(), 3);
    }

    // 候选 5：普通启动 / 自启会话只构造首页，统计 / 目标 / 设置首次导航或启动预热时再建。
    // 探针 / 截图脚本大量用 `findChild<XxxPage*>()` 直接取页面，它们是测试工具、不是用户
    // 启动路径；除 `--debug-page-timing`（它按 showPage 导航，正好用来量延迟构造）外仍 eager。
    const bool lazyPages = !lifecycle::isProbeInvocation(args)
                           || args.contains(QStringLiteral("--debug-page-timing"));
    if (lazyPages) {
        m_pagePlaceholders = QVector<QWidget *>(kPageCount, nullptr);
        for (int i = 1; i < kPageCount; ++i) {
            auto *placeholder = new QWidget(m_pages);
            m_pages->addWidget(placeholder);
            m_pagePlaceholders[i] = placeholder;
        }
    } else {
        beginBuild();
        m_statsPage = new StatsPage(m_context, m_pages);
        m_pages->addWidget(m_statsPage);
        endBuild("stats");
        beginBuild();
        m_goalsPage = new GoalsPage(m_context, m_sessions, m_pages);
        m_pages->addWidget(m_goalsPage);
        endBuild("goals");
        // `--debug-goals-tab` 报的 `refreshCount` / `watcherEchoSkips` 是累计值，取样点从
        // 页面第一次刷新算起（ADR-0038：字段与取样点不动）：探针进程里要在页面**首次显示
        // 之前**把探针面挂上。普通启动与其它探针流程不在这里建（它们按需 `forGoalsPage`）。
        if (args.contains(QStringLiteral("--debug-goals-tab"))) {
            probes::forGoalsPage(*m_goalsPage);
        }
        beginBuild();
        m_settingsPage =
            new SettingsPage(m_context, qBound(0, m_settingsTab, 3), m_updates, m_pages);
        endBuild("settings");
        m_pages->addWidget(m_settingsPage);
        connectSettingsPage();
    }

    m_navButtons.at(m_currentPage < kPageCount ? m_currentPage : 0)->setChecked(true);
    m_pages->setCurrentIndex(current);
}

void MainWindow::ensurePage(int index)
{
    if (index <= 0 || index >= kPageCount || m_pages == nullptr || index >= m_pages->count()) {
        return;
    }
    const bool built = (index == 1 && m_statsPage != nullptr)
                       || (index == 2 && m_goalsPage != nullptr)
                       || (index == 3 && m_settingsPage != nullptr);
    if (built) {
        return;
    }
    QElapsedTimer timer;
    if (m_pageTimingEnabled) {
        timer.start();
    }
    QWidget *placeholder =
        index < m_pagePlaceholders.size() ? m_pagePlaceholders.at(index) : nullptr;
    if (placeholder != nullptr) {
        m_pages->removeWidget(placeholder);
        placeholder->deleteLater();
        m_pagePlaceholders[index] = nullptr;
    }
    QWidget *page = nullptr;
    const char *name = "";
    switch (index) {
    case 1:
        m_statsPage = new StatsPage(m_context, m_pages);
        page = m_statsPage;
        name = "stats";
        break;
    case 2:
        m_goalsPage = new GoalsPage(m_context, m_sessions, m_pages);
        page = m_goalsPage;
        name = "goals";
        break;
    case 3:
        m_settingsPage =
            new SettingsPage(m_context, qBound(0, m_settingsTab, 3), m_updates, m_pages);
        page = m_settingsPage;
        name = "settings";
        break;
    default:
        return;
    }
    if (page == nullptr) {
        return;
    }
    // 占位已摘掉，插回同一个下标；不要让后面的页面移位。
    m_pages->insertWidget(index, page);
    // 延迟构造的目标页同样要在首次显示前挂上探针面（累计计数从第一次刷新算起）。
    if (index == 2
        && QApplication::arguments().contains(QStringLiteral("--debug-page-timing"))) {
        probes::forGoalsPage(*m_goalsPage);
    }
    if (m_pageTimingEnabled) {
        m_pageBuildMicros.insert(QString::fromLatin1(name), timer.nsecsElapsed() / 1000);
    }
    if (index == 3) {
        connectSettingsPage();
        refreshUpdateIndicators();
    }
}

void MainWindow::connectSettingsPage()
{
    connect(m_settingsPage, &SettingsPage::themeChangeRequested, this,
            [this](bool dark) { QTimer::singleShot(0, this, [this, dark]() { applyTheme(dark); }); });
    connect(m_settingsPage, &SettingsPage::settingsSaved, this, [this]() {
        m_handles.reloadIfIdle();
        // 关闭档可能在设置页刚改过：托盘图标立即出现 / 消失（ADR-0144）。
        refreshTrayForSettings();
        refreshUpdateIndicators();
        // 本进程改设置时监视器会因 rebase 看不到这次写：总开关关掉要当场停声。
        if (m_alarmRing != nullptr) {
            m_alarmRing->reapplySoundSetting();
        }
        const AppSettings &settings = Settings::instance().current();
        AudioService::instance().setNotificationVolume(settings.notificationSoundVolume);
        if (m_widgetWindow != nullptr) {
            // 关闭小组件开关后立即隐藏已存在的窗口
            if (!settings.widgetWindowEnabled) {
                m_widgetWindow->hide();
            }
            m_widgetWindow->applyTopmost(settings.widgetWindowTopmost);
        }
        // 白噪音开关/时长这类设置没有自己的信号；保存后补一次显示层刷新。
        // 隐藏页只会记脏，显示时由 RefreshGate 补（ADR-0077）。
        if (m_homePage != nullptr) {
            m_homePage->pomodoroPage()->updateDisplay();
            m_homePage->timerPage()->updateDisplay(false);
        }
    });
}

void MainWindow::buildNavigation(QWidget *navRail)
{
    auto *navLayout = new QVBoxLayout(navRail);
    // 设计：布局居中 + 外边距 5，按钮间距 10
    navLayout->setContentsMargins(5, 0, 5, 0);
    navLayout->setSpacing(10);

    const QStringList tooltips = {QStringLiteral("主页"), QStringLiteral("统计"),
                                  QStringLiteral("目标"), QStringLiteral("设置")};

    auto *group = new QButtonGroup(this);
    group->setExclusive(true);

    for (int i = 0; i < kPageCount; ++i) {
        auto *button = makeNavButton(kNavIconPaths.at(i), tooltips.at(i));
        group->addButton(button, i);
        connect(button, &QPushButton::clicked, this, [this, i]() { showPage(i); });
        connect(button, &QPushButton::toggled, this, &MainWindow::updateNavIcons);
        // 水平居中：QBoxLayout 对固定尺寸子项默认靠左排布，与 
        // 布局水平对齐=居中不一致（图标会偏左）
        navLayout->addWidget(button, 0, Qt::AlignHCenter);
        m_navButtons.append(button);
        if (i == 3) {
            // 「设置」一级导航的红点：只有「有新版」时亮；打开「关于」后清（ADR-0142）。
            m_settingsNavDot = new QLabel(button);
            m_settingsNavDot->setObjectName(QStringLiteral("settingsNavDot"));
            m_settingsNavDot->setFixedSize(8, 8);
            m_settingsNavDot->setStyleSheet(QStringLiteral(
                "background-color: #E5484D; border-radius: 4px;"));
            m_settingsNavDot->move(kNavButtonSize - 9, 1);
            m_settingsNavDot->hide();
        }
    }
    navLayout->addStretch();
    navLayout->insertStretch(0);
    m_navButtons.first()->setChecked(true);
}

QPixmap MainWindow::navIcon(const QString &path, const QColor &color)
{
    const qreal dpr = devicePixelRatioF();
    const QString key = path + QLatin1Char('|') + color.name(QColor::HexArgb) + QLatin1Char('|')
                        + QString::number(dpr, 'f', 3);
    const auto cached = m_navIconCache.constFind(key);
    if (cached != m_navIconCache.constEnd()) {
        return cached.value();
    }
    // 正常只会出现 4 路径 × 2 颜色 × 1~2 档 dpr；换主题时已清空。封个上界兜意外。
    if (m_navIconCache.size() >= 32) {
        m_navIconCache.clear();
    }
    const QPixmap icon = renderVectorIcon(path, color, kNavIconSize, dpr);
    m_navIconCache.insert(key, icon);
    return icon;
}

void MainWindow::updateNavIcons()
{
    // 选中：白图标 + 蓝底（QSS）；未选中用主题次级文字色
    // （每个图标路径的填充="{主题资源 TextSecondary}"：
    //  浅色 #374151、暗色 #8E8E93）。此前固定 Gray600 #4B5563，在纯黑侧栏上偏冷偏暗、
    //  看着发蓝，暗色下与观感不一致。
    const QColor inactive = Theme::color(ThemeColor::TextSecondary);
    for (int i = 0; i < m_navButtons.size(); ++i) {
        QPushButton *button = m_navButtons.at(i);
        button->setIcon(navIcon(kNavIconPaths.at(i),
                                button->isChecked() ? QColor(Qt::white) : inactive));
    }
}

void MainWindow::showPage(int index)
{
    // 候选 5 的测量原型：页面可能还没构造；导航到它时先建出来，再加入页面栈。
    ensurePage(index);
    if (index < 0 || index >= m_pages->count()) {
        return;
    }
    m_currentPage = index;
    // **首次显示**一页时，隐藏期间所有布局都是惰性的（`QLayout::activate()` 在控件不可见
    // 时直接返回），页面到这一步才拿到真实尺寸，布局要等后面的 LayoutRequest 才落地。
    // 连拍实测（18ms/帧）：Debug 构建因此会多露一帧——统计页六张卡片只有内边距、文字/
    // 热力图/柱图还空着，就是"第一次切统计微闪一下"；Release 两趟挤在同一个刷新周期里，
    // 平时看不见（慢机器/高负载下余量会变小）。
    // 与 `applyTheme` / `layout_settle::withoutIntermediateFrame` 同一手法：切之前先冻住
    // 重绘，切完当场把布局算完，再放开；放开时 Qt 把整块标脏、一次画出最终那一帧。
    // 只对首次显示这么做：之后再切页面布局已经热了，本来就只刷一趟。
    QWidget *page = m_pages->widget(index);
    if (page != nullptr && !page->isVisible()) {
        m_pages->setUpdatesEnabled(false);
        m_pages->setCurrentIndex(index);
        // 先让栈把最终几何交给这一页，再逐层激活页面内的布局（activate 会递归到子控件）
        if (QLayout *stackLayout = m_pages->layout()) {
            stackLayout->activate();
        }
        if (QLayout *pageLayout = page->layout()) {
            pageLayout->activate();
        }
        layout_settle::settleNow(page); // 滚动区/内容这类随后补的 LayoutRequest 一并收掉
        m_pages->setUpdatesEnabled(true);
    } else {
        m_pages->setCurrentIndex(index);
    }
    for (int i = 0; i < m_navButtons.size(); ++i) {
        m_navButtons.at(i)->setChecked(i == index);
    }
}

void MainWindow::openAlarmPageFromBalloon()
{
    // 气泡点击只负责把主窗和闹钟页带到前台；不 closeRing——页面自己的响铃卡 /
    // 10 秒 / 关闭按钮仍按原口径走（用户点「关闭」才算手动收）。
    if (!isVisible() || isMinimized()) {
        m_keepWidgetOnRestore = true;
    }
    show();
    setWindowState(Qt::WindowNoState);
    showPage(0);
    if (m_homePage != nullptr) {
        m_homePage->setMode(HomeMode::Alarm);
    }
    raise();
    activateWindow();
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_alarmRing != nullptr && m_alarmRing->isRinging()
        && m_currentPage == 0 && m_homePage != nullptr
        && m_homePage->mode() == HomeMode::Alarm
        && QApplication::activeModalWidget() == nullptr) {
        m_alarmRing->closeRing();
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::applyTheme(bool dark)
{
    m_themeIsDark = dark;

    // 换主题只换颜色：Theme::apply 会把各控件样式表里写死的旧主题色就地替换掉，并通知
    // 自绘控件与图标按新主题重新取色。控件一律不重建，所以滚动位置、焦点、展开状态、
    // 正在进行中的编辑都不会动（主题资源重新求值）。
    setUpdatesEnabled(false); // 整块只重绘一次，不出现"颜色一块一块地变"
    Theme::apply(dark);
    setUpdatesEnabled(true);
    update();
}

void MainWindow::showHomeTimerMode(bool pomodoroMode)
{
    // 小组件双击 → 主窗口显式切到它自己的计时模式。
    // 主页原本在闹钟页也照样切回计时；闹钟页的选中页与响铃不受影响。
    m_homePage->setMode(homeModeForWidgetOpen(pomodoroMode));
    show();
    setWindowState(Qt::WindowNoState);
    activateWindow();
    showPage(0);
}

void MainWindow::showWidgetIfEnabled()
{
    const AppSettings &settings = Settings::instance().current();
    if (!settings.widgetWindowEnabled || !settings.autoShowWidgetOnMinimize) {
        return;
    }
    ensureWidgetWindow();
    m_widgetWindow->show();
    m_widgetWindow->raise();
}

// 创建（首次）并返回小组件窗；仅由调用方确认启用后使用。
void MainWindow::ensureWidgetWindow()
{
    if (m_widgetWindow != nullptr) {
        return;
    }
    m_widgetWindow = new WidgetWindow(m_context, m_handles, m_sessions);
    m_widgetWindow->setAttribute(Qt::WA_DeleteOnClose, false);
    m_widgetWindow->setAttribute(Qt::WA_QuitOnClose, false); // 不阻止应用退出
    connect(m_widgetWindow, &WidgetWindow::showMainWindowRequested, this,
            &MainWindow::showHomeTimerMode);
    // 小组件与主页同拍：订阅**会话注册表**的唯一通知出口（这里小组件订阅
    // 番茄钟服务/计时服务的属性变更通知——同一个定时器推进状态并通知
    // 所有订阅者，因此两边没有显示偏移）。小组件自己的轮询定时器仍保留作兜底（例如
    // 当前页不是计时页时）。
    //
    // 此前这里是 8 条 connect（两页各 2 个信号 → 小组件，再加 4 条探针），主窗口必须同时
    // 认识 PomodoroPage / TimerPage / WidgetWindow 三种类型；加一个视图就要再改一遍主窗口。
    // 现在注册表发、视图收，主窗口只需认识注册表与小组件。
    connect(&m_sessions, &SessionRegistry::ticked, m_widgetWindow,
            &WidgetWindow::onSessionTicked);
    connect(&m_sessions, &SessionRegistry::stateChanged, m_widgetWindow,
            &WidgetWindow::onStateChanged, Qt::QueuedConnection);
    if (m_homePage != nullptr) {
        // 反方向：小组件改了计时状态（重置/播放暂停/停止/切换模式）后，主页面立刻刷新。
        // 这一条留在主窗口是对的：小组件是"另一个视图"，它的改动要回到页面；而页面的改动
        // 由注册表广播出去、不回广播给自己。
        connect(m_widgetWindow, &WidgetWindow::timerStateChanged, this,
                [this](jiwei::TimerKind timerKind) {
            if (m_homePage == nullptr) {
                return;
            }
            if (timerKind == jiwei::TimerKind::Pomodoro) {
                if (auto *pomodoro = m_homePage->pomodoroPage()) {
                    pomodoro->updateDisplay();
                }
            } else {
                if (auto *timer = m_homePage->timerPage()) {
                    // 与页面自己点重置/停止/切换模式走同一个出口（含滚动动画）：
                    // 同一个动作在哪个界面上点，主页面看起来都该一模一样。
                    timer->updateDisplay(true);
                }
            }
        });
        // 换目标单独走一条（这里 `当前目标` 的 `属性变更通知` → 页面刷新）。
        // 小组件选完目标后，页面不能只换名字：秒表会在控制器里按新目标的累计时长
        // 重新起步（ADR-0002 的修订），只刷名字会让页面停在旧读数上——用户报的
        // "小组件选目标、主页看不到累计时间"就是漏了这一拍。
        // 这里与页面自己点"选择目标"走**同一个出口**并同样传 `true`：数字要播滚动切换，
        // 否则同一个动作在主页面上是滚动、经小组件触发却是直接跳，观感上仍是两套行为
        // （番茄钟页的 `updateDisplay()` 本身没有数字动画）。
        // 少了这一条，页面还要等自己下一次 1s tick 才换名字（"小组件操作、主界面慢一拍"）。
        connect(m_widgetWindow, &WidgetWindow::goalChanged, this,
                [this](jiwei::TimerKind timerKind) {
            if (m_homePage == nullptr) {
                return;
            }
            if (timerKind == jiwei::TimerKind::Pomodoro) {
                if (auto *pomodoro = m_homePage->pomodoroPage()) {
                    pomodoro->updateDisplay();
                }
            } else {
                if (auto *timer = m_homePage->timerPage()) {
                    timer->updateDisplay(true);
                }
            }
        });
        // 调试探针：模拟"在主页面点重置"，用来量 page → widget 的方向
        connect(m_widgetWindow, &WidgetWindow::resetRequestedForProbe, this,
                [this](jiwei::TimerKind kind) {
            if (m_homePage == nullptr) {
                return;
            }
            if (kind == jiwei::TimerKind::Pomodoro) {
                if (auto *pomodoro = m_homePage->pomodoroPage()) {
                    // 直接调用：走的是页面自己的重置路径（不经队列），
                    // 这样"是否追上"只取决于 stateChanged → 小组件这一段
                    pomodoro->debugResetForProbe();
                }
            } else {
                if (auto *timer = m_homePage->timerPage()) {
                    timer->debugResetForProbe();
                }
            }
        });
    }
    m_widgetWindow->applyTopmost(Settings::instance().current().widgetWindowTopmost);
}

void MainWindow::activateFromSecondInstance(const QString &page, bool timer, bool alarm)
{
    // 唤出的是已有进程的现有窗口：不新建托盘、不新建 AppContext（ADR-0146）。
    if (isMinimized()) {
        setWindowState(Qt::WindowNoState);
    }
    show();
    raise();
    activateWindow();

    if (timer && m_homePage != nullptr) {
        m_homePage->setMode(HomeMode::Timer);
    }
    if (alarm && m_homePage != nullptr) {
        m_homePage->setMode(HomeMode::Alarm);
    }
    if (!page.isEmpty()) {
        const int index = page == QStringLiteral("stats")   ? 1
                          : page == QStringLiteral("goals") ? 2
                          : page == QStringLiteral("settings")
                              ? 3
                              : 0;
        showPage(index);
    }
}

void MainWindow::toggleWidgetWindow()
{
    if (!Settings::instance().current().widgetWindowEnabled) {
        return;
    }
    // 与"最小化自动显示"开关无关：托盘可随时按需显示/隐藏
    ensureWidgetWindow();
    if (m_widgetWindow->isVisible()) {
        m_widgetWindow->hide();
    } else {
        m_widgetWindow->show();
        m_widgetWindow->raise();
        m_widgetWindow->activateWindow();
    }
}

WidgetWindow *MainWindow::debugEnsureWidgetWindow()
{
    ensureWidgetWindow();
    if (m_widgetWindow != nullptr) {
        m_widgetWindow->show();
        m_widgetWindow->raise();
    }
    return m_widgetWindow;
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // 最小化 → **留在任务栏**（不再 hide）并按设置显示小组件；恢复到正常状态 → 收起小组件
    // （状态变化；托盘"显示主窗口"路径保留小组件）。
    //
    // 这里曾经是 `hide()`：窗口一收起，任务栏按钮也跟着没了，用户最小化后只能去托盘找。
    // 现在只有标题栏 ✕（`closeEvent`）才把任务栏按钮收掉。
    if (event->type() == QEvent::WindowStateChange) {
        if (windowState().testFlag(Qt::WindowMinimized)) {
            showWidgetIfEnabled();
        } else {
            if (m_keepWidgetOnRestore) {
                m_keepWidgetOnRestore = false;
            } else if (m_widgetWindow != nullptr && m_widgetWindow->isVisible()) {
                m_widgetWindow->hide();
            }
        }
    }
}

void MainWindow::toggleVisibility()
{
    // 最小化的窗口 `isVisible()` 仍为真，但用户看得到的是任务栏上那颗按钮：
    // 托盘左键/「显示主窗口」这时应当恢复它，而不是把窗口藏起来。
    if (isVisible() && !isMinimized()) {
        hide();
    } else {
        show();
        setWindowState(Qt::WindowNoState);
        activateWindow();
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    const CloseBehavior behavior = Settings::instance().current().closeBehavior;
    if (lifecycle::closeAction(behavior) == lifecycle::CloseAction::ExitProcess) {
        // 完全退出：走现有退出路径（其它顶层窗关闭并落盘 → 拆上下文 → 结束进程）。
        // 不弹确认：计时本来就不跨进程保存（ADR-0144）。
        event->accept();
        exitApplication();
        return;
    }

    // 收进托盘：主窗 hide()，任务栏按钮消失，进程 / 托盘 / 其它顶层窗继续。
    if (m_tray == nullptr) {
        createTray(); // 兜底：收托盘档运行时托盘不该缺席
    }
    if (!hasTray()) {
        // 托盘创建失败：宁可退出，也不要把进程藏成无入口的隐形进程。
        event->accept();
        exitApplication();
        return;
    }
    const bool probe = lifecycle::isProbeInvocation(QApplication::arguments());
    if (lifecycle::shouldShowTrayHint(behavior, Settings::instance().current().trayHintShown,
                                      probe)) {
        // 提示在隐藏之前弹；单按钮，不复用带「取消」的确认框。
        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("积微仍在运行"));
        box.setText(QStringLiteral("积微仍在后台运行，右键托盘图标可以退出。"));
        box.setIcon(QMessageBox::Information);
        box.addButton(QStringLiteral("知道了"), QMessageBox::AcceptRole);
        box.exec();
        Settings::instance().setTrayHintShown(true);
    }
    hide();
    event->ignore();
}

void MainWindow::exitApplication()
{
    // 直接退出（小组件等 Tool 窗口不再参与退出计数）
    QApplication::quit();
}

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    // 启动耗时探针：进程开始（main 里取的时间戳）→ 主窗第一次 showEvent。
    // 只由 --debug-page-timing 消费，正常启动不读这行属性。
    if (m_pageTimingEnabled && m_startupVisibleMs < 0) {
        const qint64 startedAt = qApp->property("jiweiProcessStartMs").toLongLong();
        if (startedAt > 0) {
            m_startupVisibleMs = QDateTime::currentMSecsSinceEpoch() - startedAt;
        }
    }
    // 启动后的空闲预热：等第一帧与事件队列先落地，再把隐藏页的取数/建卡做掉。
    // 200ms 是"用户通常还没点侧栏"的经验值；若用户更快点开，showEvent 会走原路径，
    // 预热到达时闸门已经干净，不会重复。
    if (!m_startupPrewarmScheduled) {
        m_startupPrewarmScheduled = true;
        QTimer::singleShot(200, this, [this]() { prewarmStartupPages(); });
    }
    // 高/宽（800x600）是含标题栏/边框的外框尺寸，而 QWidget::resize
    // 只设客户区。首次显示后按实际窗口装饰差值换算，使两版窗口整体大小一致。
    if (!m_initialSizeAdjusted) {
        m_initialSizeAdjusted = true;
        const QRect frame = frameGeometry();
        const QRect client = geometry();
        if (frame.width() != client.width() || frame.height() != client.height()) {
            resize(800 - (frame.width() - client.width()), 600 - (frame.height() - client.height()));
        }
    }
    // 窗口句柄就绪后设置暗色标题栏（重复调用由 Theme::registerThemeWindow 内部幂等处理：
    // 从托盘恢复时重做 SWP_FRAMECHANGED 会把非客户区算成 0，导致标题栏消失、右下露黑边）
    Theme::registerThemeWindow(this);
}

void MainWindow::prewarmStartupPages()
{
    // 200 ms 后到点：这里只**排队**，不在这一拍做活（ADR-0072）。每一步之间回到事件
    // 循环，用户点侧栏、首帧重绘、计时器都能插进来；某一页已经可见就跳过它
    // （showEvent 已经取过数，闸门是干净的）。
    m_prewarm.cancel();
    if (m_pages == nullptr) {
        return;
    }
    // 每一步都重新判一次：主窗还在吗、这一页是不是已经被用户点开。页面可能还没构造，
    // 所以按**下标**取；构造本身也放在这一步里（首帧之后，ADR-0072 的一步一让）。
    const auto enqueuePagePrewarm = [this](int index, const std::function<void()> &work) {
        m_prewarm.enqueue([this, index, work]() {
            if (!isVisible()) {
                return false; // 主窗已经隐藏/关闭：剩下的不做了
            }
            ensurePage(index);
            QWidget *page = m_pages->widget(index);
            if (page == nullptr || page->isVisible()) {
                return true; // 用户先点开了：这一页不用预热，继续下一项
            }
            work();
            return true;
        });
    };

    // **第一步：把彩色 emoji 的字体回退付掉。**
    //
    // 页面构造期已经刻意不把滚动内容挂进滚动区（GoalsPage / SettingsPage 的 setWidget
    // 推迟到首次显示或这里），所以首帧不必等那一次约 250–285ms 的 Windows 彩色字体初始化;
    // 到这一拍（首帧之后 200ms）再离屏画一次 emoji，后面挂内容/建页面都不再付。
    // 这是 ADR-0072 队列的第一项，也是一次性的：第二次调用是空操作。
    m_prewarm.enqueue([this]() {
        if (!isVisible()) {
            return false; // 主窗已经隐藏/关闭：剩下的不做了
        }
        QElapsedTimer timer;
        timer.start();
        glyph_warmup::warmEmoji();
        m_emojiWarmMicros = timer.nsecsElapsed() / 1000;
        return true;
    });

    // 顺序：统计取数 → 目标取数/建池 → 设置页挂内容。先统计后目标是为了把两份大的取数
    // 分开摊；设置页只挂内容、不重读设置，放在最后只是让出事件循环。
    //
    // **离屏 render 三处都删了**（ADR-0072）：ADR-0070 只量过设置页（20.2 → 19.1 ms，
    // 噪声内）；本轮用同一把尺子把统计页也量了（大夹具 7 轮中位数）——统计第一次切换
    // 带 render 15.5 ms / 不带 15.3 ms，设置 19.9 / 20.2 ms，两次都落在噪声里，而每次
    // render 本身要在启动后多画一整页。目标页本来就不 render（隐藏滚动区里会触发 Qt Debug
    // 的 qBound 断言）。等有证据再把它加回来。
    if (m_pages->count() > 1) {
        enqueuePagePrewarm(1, [this]() { m_statsPage->prewarm(); });
    }
    if (m_pages->count() > 2) {
        enqueuePagePrewarm(2, [this]() { m_goalsPage->prewarm(); });
    }
    if (m_pages->count() > 3) {
        enqueuePagePrewarm(3, [this]() { m_settingsPage->prewarm(); });
    }
    m_prewarm.start();
}

void MainWindow::debugPageTiming(const QString &file)
{
    // 四页各访问两次：第一次是真正付钱的那一次（首次 showEvent 取数/建卡 + 首次
    // polish/layout/paint），第二次是"已经热了"的对照。统计/目标/设置之间穿插切走，
    // 避免 setCurrentIndex 对同一页变成 no-op。
    struct Step
    {
        int index;
        int visit;
    };
    const QVector<Step> steps = {
        {1, 1}, {2, 1}, {1, 2}, {3, 1}, {2, 2}, {0, 1}, {3, 2}, {0, 2},
    };

    const auto pageName = [](int index) {
        switch (index) {
        case 1:
            return QStringLiteral("stats");
        case 2:
            return QStringLiteral("goals");
        case 3:
            return QStringLiteral("settings");
        default:
            return QStringLiteral("home");
        }
    };
    // 页面在这次 showEvent 里真正花在"取数/建卡"上的时间；首页没有 showEvent 取数。
    const auto dataMicros = [this](int index) {
        QWidget *page = m_pages->widget(index);
        if (auto *stats = qobject_cast<StatsPage *>(page)) {
            return stats->lastShowLoadMicros();
        }
        if (auto *goals = qobject_cast<GoalsPage *>(page)) {
            return probes::forGoalsPage(*goals).lastShowRefreshMicros();
        }
        if (auto *settings = qobject_cast<SettingsPage *>(page)) {
            return settings->lastShowLoadMicros();
        }
        return qint64(-1);
    };

    // 探针进入时主窗刚 show() 完；离屏抓一帧把当前可见内容画出来，作为"启动到首帧"的
    // 上界。不要用 QWidget::repaint()：在事件循环还没接管时它会触发 Qt Debug 的
    // "Recursive repaint" 与 qBound 断言；grab() 只做离屏渲染，不碰窗口重绘队列。
    //
    // **它不是用户看到首帧的时间**：grab() 会在这里同步 polish 一遍，于是 emoji 的彩色
    // 字体回退（ADR-0088，正常启动由首帧后的 GlyphWarmup 付）会被它提前付掉。用户可见
    // 时间看 `startupVisibleMs`；`prewarm.emojiUs` 在探针里因此只有几十毫秒，正常启动
    // 约 287ms（见 ADR-0088 的实测表）。
    auto *lines = new QStringList;
    const qint64 startedAt = qApp->property("jiweiProcessStartMs").toLongLong();
    const QPixmap firstFrame = grab();
    const qint64 firstPaintMs =
        startedAt > 0 ? QDateTime::currentMSecsSinceEpoch() - startedAt : -1;
    lines->append(QStringLiteral("startupVisibleMs=%1 startupPaintedMs=%2 startupFrameOk=%3")
                      .arg(m_startupVisibleMs)
                      .arg(firstPaintMs)
                      .arg(firstFrame.isNull() ? 0 : 1));
    for (const char *name : {"home", "stats", "goals", "settings"}) {
        lines->append(QStringLiteral("build.%1Us=%2")
                          .arg(QString::fromLatin1(name))
                          .arg(m_pageBuildMicros.value(QString::fromLatin1(name), -1)));
    }

    auto *step = new int(0);
    auto *timer = new QTimer(this);
    timer->setInterval(250);
    connect(timer, &QTimer::timeout, this, [this, timer, lines, step, steps, pageName,
                                             dataMicros, file]() {
        if (*step >= steps.size()) {
            timer->stop();
            lines->append(QStringLiteral("prewarm.statsUs=%1")
                              .arg(m_statsPage != nullptr ? m_statsPage->lastPrewarmMicros() : -1));
            lines->append(QStringLiteral("prewarm.goalsUs=%1")
                              .arg(m_goalsPage != nullptr
                                       ? probes::forGoalsPage(*m_goalsPage).lastPrewarmMicros()
                                       : -1));
            lines->append(QStringLiteral("prewarm.settingsUs=%1")
                              .arg(m_settingsPage != nullptr ? m_settingsPage->lastPrewarmMicros() : -1));
            lines->append(QStringLiteral("prewarm.emojiUs=%1").arg(m_emojiWarmMicros));
            // 滚动内容列是否“整块不透明”（见 controls/ScrollSurface.h）：只有标记 + 真画满底色，
            // QScrollArea 才会在滚动时搬像素而不是每步重画整页。统计 / 设置两页曾经漏了这一层，
            // 每步 3.6–5.0 ms；改后统计 1.1–1.5 ms、设置 <0.1 ms（2026-11-03）。
            // 报 -1 = 页面还没建，0 = 不是不透明，1 = 是。
            const auto scrollOpaque = [this](int index) {
                QWidget *page = m_pages != nullptr ? m_pages->widget(index) : nullptr;
                if (page == nullptr) {
                    return -1;
                }
                auto *scroll = page->findChild<QScrollArea *>();
                if (scroll == nullptr || scroll->widget() == nullptr) {
                    return 0;
                }
                return scroll->widget()->testAttribute(Qt::WA_OpaquePaintEvent) ? 1 : 0;
            };
            lines->append(QStringLiteral("scroll.statsOpaque=%1").arg(scrollOpaque(1)));
            lines->append(QStringLiteral("scroll.goalsOpaque=%1").arg(scrollOpaque(2)));
            lines->append(QStringLiteral("scroll.settingsOpaque=%1").arg(scrollOpaque(3)));
            // 候选 5 测量原型：设置页延迟构造，`build.settingsUs` 在导航前可能还是 -1；
            // 这里补一行导航后的值，便于和 eager 版本对比。
            lines->append(QStringLiteral("postNav.settingsBuildUs=%1")
                              .arg(m_pageBuildMicros.value(QStringLiteral("settings"), -1)));
            lines->append(QStringLiteral("postNav.statsBuildUs=%1")
                              .arg(m_pageBuildMicros.value(QStringLiteral("stats"), -1)));
            lines->append(QStringLiteral("postNav.goalsBuildUs=%1")
                              .arg(m_pageBuildMicros.value(QStringLiteral("goals"), -1)));
            // 目标读快照的命中/未命中（ADR-0151）：启动维护 + 统计预热 + 目标预热应当
            // 只让 misses 增加 1；之后每次切换/刷新只增加 hits。
            uint64_t snapshotHits = 0;
            uint64_t snapshotMisses = 0;
            uint64_t snapshotEntries = 0;
            jiwei_goals_snapshot_stats(&snapshotHits, &snapshotMisses, &snapshotEntries);
            lines->append(QStringLiteral("goalsSnapshot.hits=%1 misses=%2 entries=%3")
                              .arg(qulonglong(snapshotHits))
                              .arg(qulonglong(snapshotMisses))
                              .arg(qulonglong(snapshotEntries)));
            QFile out(file);
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(lines->join(QLatin1Char('\n')).toUtf8());
                out.write("\n");
            }
            QApplication::quit();
            return;
        }
        const int index = steps.at(*step).index;
        const int visit = steps.at(*step).visit;

        // 一段：真实的 showPage（导航按钮选中态 + QStackedWidget::setCurrentIndex），
        // 首次 showEvent 的取数/建卡、首次 polish/layout 都在这一段里同步发生。
        QElapsedTimer switchTimer;
        switchTimer.start();
        showPage(index);
        const qint64 switchUs = switchTimer.nsecsElapsed() / 1000;
        const qint64 dataUs = dataMicros(index);

        // 二段：让事件循环把 showEvent 之后排队的 layout/paint 收敛掉。
        QElapsedTimer settleTimer;
        settleTimer.start();
        QApplication::processEvents(QEventLoop::ExcludeUserInputEvents
                                    | QEventLoop::ExcludeSocketNotifiers);
        const qint64 settleUs = settleTimer.nsecsElapsed() / 1000;

        // 三段：强制整页同步重绘（含子控件），把"首次 paint"单独量出来。
        QElapsedTimer paintTimer;
        paintTimer.start();
        m_pages->widget(index)->repaint();
        const qint64 paintUs = paintTimer.nsecsElapsed() / 1000;

        lines->append(QStringLiteral("switch page=%1 visit=%2 switchUs=%3 dataUs=%4 "
                                     "settleUs=%5 paintUs=%6")
                          .arg(pageName(index))
                          .arg(visit)
                          .arg(switchUs)
                          .arg(dataUs)
                          .arg(settleUs)
                          .arg(paintUs));
        ++(*step);
    });
    timer->start();
}

bool MainWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    // 暗色主题下主窗口"上屏第一帧"同样是白底（系统按 COLOR_WINDOW 擦客户区），
    // 这里改成用主题底色擦：启动/从托盘恢复时不再白闪一下。
    if (eventType == QByteArrayLiteral("windows_generic_MSG")
        && eraseWindowBackgroundWithTheme(message, result)) {
        return true;
    }
    return QMainWindow::nativeEvent(eventType, message, result);
}

} // namespace jiwei
