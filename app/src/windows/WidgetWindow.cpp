#include "WidgetWindow.h"

#include "audio/AudioService.h"
#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "controls/WhiteNoiseButton.h"
#include "data/Settings.h"
#include "pages/GoalSelectionMenu.h" // GoalSelectionMenu + buildGoalSelectionMenu（与主页同一套）
#include "theme/Theme.h"
#include "windows/quick_record.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QCursor>
#include <QFile>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QDateTime>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QVariantAnimation>

namespace jiwei
{
namespace
{
// 小组件窗的固定尺寸与圆角（430x110、展开/收起 430↔220）
constexpr int kExpandedWidth = 430;
constexpr int kCollapsedWidth = 220;
constexpr int kWidgetHeight = 110;
/// 内容区四周边距（边框内边距 16,8）。
constexpr int kSideMargin = 16;
constexpr int kVerticalMargin = 8;
/// 右栏（控制区）宽度与它左边的列间距——收起时两者都要归零，否则左栏被挤偏
/// （`右栏.宽` 的 200 ↔ 0）。
constexpr int kRightPanelWidth = 200;
/// 左右两栏之间的**总间隙**（展开态）：展开钮居中在它里面，所以拆成左右两半各
/// `kColumnGap / 2`（见 buildUi），收起时两半一起归零。
constexpr int kColumnGap = 20;
/// 展开/收起按钮。展开态它**浮**在两栏间隙正中那条 20 宽的"车道"上（布局里只留
/// 同样宽的 spacer，按钮本身不进布局，见 position切换按钮），收起态浮在内容右侧
/// 那块空隙的正中。
constexpr int kToggleWidth = 20;
constexpr int kToggleHeight = 80;
/// 展开钮与读数之间至少留的空隙（兜底 clamp 用，见 position切换按钮）。
constexpr int kToggleTextGap = 6;
/// 展开钮贴窗口右缘时留的余量（不能正好顶到边）。
constexpr int kToggleEdgeGap = 2;
// 圆角：用 Win11 系统圆角（约 8），这里自绘（见 paintEvent）并取更圆的 16
constexpr int kCornerRadius = 16;
constexpr int kExpandDurationMs = 200;
/// 收起态展开钮的淡入/淡出（只改不透明度，不动版式）。
constexpr int kToggleFadeDurationMs = 130;
/// 收起态按钮可见期间复核鼠标位置的间隔（见 updateToggleHover / ensureHoverWatch）。
constexpr int kToggleHoverWatchMs = 180;
constexpr int kControlButtonSize = 36;

// 各按钮里的图标路径（填充=#6B7280，除白噪音按播放状态换色）。
//
// 重置/播放/停止/白噪音四个与两页共用（见 controls/SessionIcons.h），这里不重复定义。
// **只有暂停图标是小组件自己的形状**：小组件版式用的是"两条粗竖条"
// （M6,19H10V5H6M14,5V19H18V5），与两页的 M8,4V20H10V4H8M14,4V20H16V4H14Z 不同——
// 这也是它不能并进共用表的原因。
constexpr const char *kPauseIcon = "M6,19H10V5H6M14,5V19H18V5";
constexpr const char *kModeToggleIcon =
    "M12,20A8,8 0 0,0 20,12A8,8 0 0,0 12,4A8,8 0 0,0 4,12A8,8 0 0,0 12,20M12.5,7V12.25L17,14.92L16.25,16.15L11,"
    "13V7H12.5Z";

// 写死的固定色（两套主题同值）
constexpr const char *kModeActiveBg = "#9CA3AF";   // Mode切换按钮Style 激活底
constexpr const char *kModeIdleBg = "#F3F4F6";     // 未激活底
constexpr const char *kModeBorder = "#E5E7EB";     // 边框
constexpr const char *kModeHoverBg = "#D1D5DB";
constexpr const char *kModeText = "#4B5563";       // 未激活文字
constexpr const char *kGoalBgLight = "#F3F4F6";    // GoalButtonStyle 背景（浅色主题）
constexpr const char *kGoalBgDark = "#3A3A3C";     // 暗色主题
constexpr const char *kGoalHoverBg = "#E5E7EB";
constexpr const char *kControlIconColor = "#6B7280";
constexpr const char *kToggleLineColor = "#D1D5DB"; // 展开按钮的双竖线

// 早期实现这里是 16px，实测在 36px 按钮里偏小、看不清图形，按用户要求放大到 20px
// （只放图标，按钮仍按当前设计36x36，不改版式）。
constexpr int kControlIconSize = 20;

/// 控制按钮（36x36、透明底、内边距 2、悬停 0.8 / 按下 0.6 +
/// 缩到 0.95）。这里用 HoverScaleButton 承担悬停放大，图标按主题色渲染。
HoverScaleButton *controlButton(const char *pathData, const QString &toolTip, QWidget *parent)
{
    auto *button = new HoverScaleButton(parent);
    button->setFixedSize(kControlButtonSize, kControlButtonSize);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(toolTip);
    button->setIconSize(QSize(kControlIconSize, kControlIconSize));
    button->setStyleSheet(QStringLiteral("QPushButton { background-color: transparent;"
                                         " border: none; border-radius: 8px; }"));
    setThemedIcon(button, QString::fromLatin1(pathData), ThemeColor::None, kControlIconSize,
                  QColor(kControlIconColor));
    return button;
}

/// 展开/收起按钮的两条竖线（两段 Line：
/// x=9/11、y 15..65、#D1D5DB、线宽 1.5）。
///
/// 注意必须自己跟着父按钮改尺寸：它没有任何布局管理，不设 geometry 就是 0x0——
/// 早期实现正是漏了这一步，"看得见按钮悬停高亮、看不见竖线"。
class ToggleLines : public QWidget
{
public:
    explicit ToggleLines(QWidget *parent)
        : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        if (parent != nullptr) {
            setGeometry(parent->rect());
            parent->installEventFilter(this);
        }
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Resize && watched == parentWidget()) {
            setGeometry(parentWidget()->rect());
        }
        return QWidget::eventFilter(watched, event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(kToggleLineColor), 1.5));
        // 以控件中心为基准摆两条线（这里它们各长 50，居中于 20x80 的按钮）
        const QPoint center = rect().center();
        const int halfLength = 25;
        painter.drawLine(center.x() - 1, center.y() - halfLength, center.x() - 1,
                         center.y() + halfLength);
        painter.drawLine(center.x() + 1, center.y() - halfLength, center.x() + 1,
                         center.y() + halfLength);
    }
};

// 目标名截断（10 字截断）。
QString elideGoalName(const QString &name)
{
    return name.size() > 10 ? name.left(10) + QStringLiteral("...") : name;
}

/// 给动画置 start/end。`QVariantAnimation` 在**停止态**改这两个值会把当前值置成终值并
/// 补发一次 valueChanged——动画还没开始就先按终态摆一帧（看起来是"回弹闪一下"）。
/// 所以统一屏蔽信号，真正的第一帧由 `start()` 给出。
void setAnimationRange(QVariantAnimation *animation, const QVariant &from, const QVariant &to)
{
    const QSignalBlocker blocker(animation);
    animation->stop();
    animation->setStartValue(from);
    animation->setEndValue(to);
}
} // namespace

WidgetWindow::WidgetWindow(const AppContext &context, TimerHandles &handles,
                           SessionRegistry &sessions, QWidget *parent)
    : QWidget(parent)
    , m_context(context)
    , m_handles(handles)
    , m_sessions(sessions)
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
    setWindowTitle(QStringLiteral("番茄钟小组件"));
    // 自绘圆角要露出窗口外的桌面（用 Win11 系统圆角约 8，这里取更圆的 16，见 paintEvent）
    setAttribute(Qt::WA_TranslucentBackground);

    // 位置：读取保存值（-1 表示首次，放右下角）；置顶跟随设置
    {
        const AppSettings &settings = Settings::instance().current();
        if (settings.widgetWindowLeft >= 0 && settings.widgetWindowTop >= 0) {
            move(int(settings.widgetWindowLeft), int(settings.widgetWindowTop));
        } else {
            const QRect area = QGuiApplication::primaryScreen()->availableGeometry();
            move(area.right() - kExpandedWidth - 20, area.bottom() - kWidgetHeight - 20);
        }
        applyTopmost(settings.widgetWindowTopmost);
    }

    // 不用 setFixedSize：展开/收起要动画改宽度（见 animateToWidth）
    resize(kExpandedWidth, kWidgetHeight);
    buildUi();

    // Enter → 快速记录窗（按键处理；无目标 → 全局目标）
    installQuickRecordHandler(this, m_context, [this]() { return session().goalId(); });

    // **不再自持 100ms 表**：推进只跟 `SessionRegistry::ticked`、状态变化只跟
    // `stateChanged`（连接在 MainWindow）。从前那只是"主页 1s tick 与小组件起点不同"
    // 的补丁；时钟收成一个源之后它反而成了空闲时 10 次/秒的唤醒（ADR-0077）。
    updateDisplay();
    updateGoalButton();
    updateWhiteNoiseButton();

    // 白噪音可能从主页面开关：AudioService 只在状态真的变了时发一条信号。
    // 小组件不再靠轮询读 `isWhiteNoisePlaying()`。
    connect(&AudioService::instance(), &AudioService::whiteNoisePlayingChanged, this,
            [this](bool) {
                if (!isVisible()) {
                    m_refreshGate.markDirty();
                    return;
                }
                updateWhiteNoiseButton();
            });
}

void WidgetWindow::buildUi()
{
    const Theme &theme = Theme::current();

    // 外层：Border Padding 16,8 + 网格（* | 20 | 200）
    auto *rootLayout = new QHBoxLayout(this);
    rootLayout->setContentsMargins(kSideMargin, kVerticalMargin, kSideMargin, kVerticalMargin);
    rootLayout->setSpacing(0);

    // 左侧：会话标签 + 大字计时 + 目标按钮（三行 Auto，整组垂直居中）
    auto *leftPanel = new QWidget(this);
    Theme::setTransparentBackground(leftPanel);
    auto *leftLayout = new QVBoxLayout(leftPanel);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(0);
    leftLayout->addStretch(); // 整组垂直居中（LeftPanel 垂直对齐=居中）
    m_sessionLabel = new QLabel(QStringLiteral("专注"), leftPanel);
    m_sessionLabel->setAlignment(Qt::AlignCenter);
    m_sessionLabel->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 11px;")
                                      .arg(theme.textSecondary.name()));
    // 外边距 0,0,0,4（标签下方 4）
    leftLayout->addSpacing(0);
    m_timerLabel = new QLabel(QStringLiteral("25:00"), leftPanel);
    m_timerLabel->setAlignment(Qt::AlignCenter);
    m_timerLabel->setStyleSheet(QStringLiteral(
        "color: %1; background: transparent; border: none; font-size: 40px; font-weight: bold;")
                                    .arg(theme.textPrimary.name()));
    m_goalButton = new QPushButton(leftPanel);
    m_goalButton->setFixedSize(120, 20);
    m_goalButton->setCursor(Qt::PointingHandCursor);
    connect(m_goalButton, &QPushButton::clicked, this, &WidgetWindow::selectGoal);
    leftLayout->addWidget(m_sessionLabel);
    leftLayout->addSpacing(4);   // 标签 Margin 0,0,0,4
    leftLayout->addWidget(m_timerLabel);
    leftLayout->addSpacing(6);   // 计时 Margin 0,0,0,6
    leftLayout->addWidget(m_goalButton, 0, Qt::AlignCenter);
    leftLayout->addStretch();
    rootLayout->addWidget(leftPanel, 1);   // 第 0 列（*）
    // 间隙与展开钮的"车道"：展开态 = 10 | 20（按钮浮在它上面）| 10；
    // 收起态三个都归零，否则左栏可用宽度少 40，居中的内容会整体偏左。
    // 用 QSpacerItem + changeSize 而不是 addSpacing：后者拿不到可以改尺寸的句柄。
    m_columnGap = new QSpacerItem(kColumnGap / 2, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
    rootLayout->addItem(m_columnGap);
    updateGoalButtonStyle();
    // 换主题后就地刷新：目标按钮的配色是"按明暗二选一"算出来的，而且它被标记为固定色、
    // 不参与 Theme::apply 的样式表重染——不登记这条回调的话，切主题后它会一直停在上一个
    // 主题的底色/文字色（实测切换后 themeIsDark=1 但样式表仍是 #f3f4f6 + #374151）。
    Theme::onThemeChanged(this, [this]() {
        updateGoalButtonStyle();
        update();
    });

    // 展开/收起按钮（20x80，图标居中；点击切换展开）。
    //
    // 它**不进布局**，浮在两栏间隙正中那条 20 宽的车道上（布局里只留同宽的 spacer）：
    // 这样收起态把车道归零后，左栏能占满整窗、内容真正居中。具体落点见 position切换按钮。
    m_toggleButton = new QPushButton(this);
    m_toggleButton->setFixedSize(kToggleWidth, kToggleHeight);
    m_toggleButton->setCursor(Qt::PointingHandCursor);
    m_toggleButton->setToolTip(QStringLiteral("展开/收起"));
    m_toggleButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: transparent; border: none; border-radius: 8px; }"
        "QPushButton:hover { background-color: %1; }")
                                      .arg(theme.hoverColor.name()));
    // 双竖线铺满按钮（ToggleLines 对鼠标透明，点击照常落到按钮上）
    new ToggleLines(m_toggleButton);
    connect(m_toggleButton, &QPushButton::clicked, this, &WidgetWindow::toggleExpanded);
    // 收起态只在鼠标位于卡片内时淡入（见 updateToggleHover）：小窗平时不画那两条竖线，
    // 展开态常显（它是两栏之间唯一的分隔/入口）。渐变靠 QGraphics不透明度Effect。
    m_toggleOpacity = new QGraphicsOpacityEffect(m_toggleButton);
    m_toggleButton->setGraphicsEffect(m_toggleOpacity);
    m_toggleLane = new QSpacerItem(kToggleWidth, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
    rootLayout->addItem(m_toggleLane);
    m_columnGapAfter =
        new QSpacerItem(kColumnGap / 2, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
    rootLayout->addItem(m_columnGapAfter);

    // 右侧控制区（第 2 列，200 宽；两行等高：模式按钮 / 控制按钮）
    //
    // 展开/收起时这一栏的宽度要从 0 长到 200（见 applyExpandProgress）。**里面必须保持
    // 200 的排版、只把超出部分裁掉**：直接让 200 的排版跟着变窄，按钮会被挤成一团、
    // 互相压住。所以外面这层 `m_rightPanel` 只负责"当前可见宽度"，真正的排版在
    // 固定 200 宽的 `m_rightInner` 里，由外层裁切（子控件超出父控件时自动被裁）。
    m_rightPanel = new QWidget(this);
    Theme::setTransparentBackground(m_rightPanel);
    m_rightPanel->setFixedWidth(kRightPanelWidth);
    auto *clipLayout = new QVBoxLayout(m_rightPanel);
    clipLayout->setContentsMargins(0, 0, 0, 0);
    clipLayout->setSpacing(0);
    m_rightInner = new QWidget(m_rightPanel);
    Theme::setTransparentBackground(m_rightInner);
    m_rightInner->setFixedWidth(kRightPanelWidth);
    clipLayout->addWidget(m_rightInner);
    auto *rightLayout = new QVBoxLayout(m_rightInner);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    auto *modeRow = new QHBoxLayout;
    modeRow->setContentsMargins(0, 0, 0, 0);
    modeRow->setSpacing(0);
    modeRow->addStretch();
    m_pomodoroModeButton = new QPushButton(QStringLiteral("番茄钟"), m_rightInner);
    m_timerModeButton = new QPushButton(QStringLiteral("计时器"), m_rightInner);
    for (QPushButton *button : {m_pomodoroModeButton, m_timerModeButton}) {
        button->setMinimumWidth(50);
        button->setFixedHeight(22);
        button->setCursor(Qt::PointingHandCursor);
        modeRow->addWidget(button);
    }
    modeRow->addSpacing(6); // 两颗按钮各带 6 的间距
    connect(m_pomodoroModeButton, &QPushButton::clicked, this, [this]() {
        m_mode = TimerKind::Pomodoro;
        updateModeButtons();
        updateDisplay();
        updateGoalButton();
    });
    connect(m_timerModeButton, &QPushButton::clicked, this, [this]() {
        m_mode = TimerKind::Timer;
        updateModeButtons();
        updateDisplay();
        updateGoalButton();
    });
    modeRow->addStretch();
    rightLayout->addStretch(); // 上行内容靠下（垂直对齐=底部）

    auto *controlRow = new QHBoxLayout;
    controlRow->setContentsMargins(0, 0, 0, 0);
    controlRow->setSpacing(6);
    controlRow->addStretch();
    m_resetButton = controlButton(session_icons::kResetIcon, QStringLiteral("重置"), m_rightInner);
    m_playButton = controlButton(session_icons::kPlayIcon, QStringLiteral("播放/暂停"), m_rightInner);
    m_stopButton = controlButton(session_icons::kStopIcon, QStringLiteral("停止"), m_rightInner);
    m_modeToggleButton = controlButton(kModeToggleIcon, QStringLiteral("切换模式"), m_rightInner);
    m_whiteNoiseButton = controlButton(session_icons::kWhiteNoiseIcon, QStringLiteral("播放/暂停白噪音"),
                                       m_rightInner);
    for (QPushButton *button :
         {m_resetButton, m_playButton, m_stopButton, m_modeToggleButton, m_whiteNoiseButton}) {
        controlRow->addWidget(button);
    }
    controlRow->addStretch();
    // 两行等高时的落点：模式行的 6 下边距 + 控制行上方的 18 = 24（
    // 上下对齐与模式按钮的外边距 0,0,0,6）
    rightLayout->addLayout(modeRow);
    rightLayout->addSpacing(24);
    rightLayout->addLayout(controlRow);
    rightLayout->addStretch(); // 下行内容靠上（垂直对齐=顶部）
    rootLayout->addWidget(m_rightPanel, 0);

    connect(m_resetButton, &QPushButton::clicked, this, [this]() {
        if (m_mode == TimerKind::Pomodoro) {
            jiwei_pomodoro_reset(m_handles.pomodoro);
        } else {
            jiwei_timer_reset(m_handles.timer);
        }
        m_sessions.refreshClock(); // 重置会停表：时钟要重新判断
        updateDisplay();
        // 通知主页面立刻刷新：它平时只在**自己的 1s tick** 里读状态，少了这条通知就会
        // 晚一拍才重置（小组件点重置、主界面要等一下才变）。
        emit timerStateChanged(m_mode);
    });
    connect(m_playButton, &QPushButton::clicked, this, [this]() {
        // 互斥裁定 + 句柄切换 + 注册表运行标记同步都在控制器里
        if (const QString conflict = session().togglePlayPause(); !conflict.isEmpty()) {
            MessageBoxWindow::information(this, QStringLiteral("提示"), conflict);
            return;
        }
        updateDisplay();
        emit timerStateChanged(m_mode);
    });
    connect(m_stopButton, &QPushButton::clicked, this, [this]() {
        // 停止并记录（与主页停止按钮同语义；记录协议在控制器里）
        session().stopAndRecord();
        updateDisplay();
        emit timerStateChanged(m_mode);
    });
    connect(m_modeToggleButton, &QPushButton::clicked, this, [this]() {
        if (m_mode == TimerKind::Pomodoro) {
            if (jiwei_pomodoro_is_work_session(m_handles.pomodoro)) {
                jiwei_pomodoro_switch_to_break(m_handles.pomodoro);
            } else {
                jiwei_pomodoro_switch_to_work(m_handles.pomodoro);
            }
        } else if (jiwei_timer_is_stopwatch(m_handles.timer)) {
            jiwei_timer_switch_to_countdown(m_handles.timer);
        } else {
            // 与计时器页"计时/倒计时"按钮同一口径：切回秒表要按当前目标的累计时长
            // 起步（此前传 0，小组件一换模式就显示 0:00，主页却显示累计值）。
            jiwei_timer_switch_to_stopwatch(m_handles.timer, session().goalSeedSeconds());
        }
        m_sessions.refreshClock(); // 切换模式会停表：时钟要重新判断
        updateDisplay();
        emit timerStateChanged(m_mode);
    });
    connect(m_whiteNoiseButton, &QPushButton::clicked, this, [this]() {
        // "启用白噪音"开关取 Settings 的当前快照（按文件指纹惰性重读，
        // 设置页保存后即刻可见），不再每次点击重读 settings.json
        if (Settings::instance().current().whiteNoiseEnabled) {
            if (AudioService::instance().isWhiteNoisePlaying()) {
                AudioService::instance().stopWhiteNoise();
            } else {
                AudioService::instance().playWhiteNoise();
            }
            updateWhiteNoiseButton();
        }
    });

    updateModeButtons();
    // 展开钮不在布局里，得自己摆第一格（构造期 resize 早于 buildUi，不会有 resizeEvent）。
    positionToggleButton();
    if (m_expanded) {
        // 起始就是展开态：读数已经带小时位时窗口要按内容宽度起步（与 expandedTargetWidth 同口径）
        resize(expandedTargetWidth(), kWidgetHeight);
    }
    // 卡片内任何子控件进/出都要重算"鼠标在不在窗里"（Qt 的 Enter/Leave 只发给直接目标，
    // 父窗在鼠标进入子控件时反而会收到 Leave，所以不能只看窗口自己的 enterEvent）。
    installEventFilter(this);
    for (QWidget *child : findChildren<QWidget *>()) {
        child->installEventFilter(this);
    }
}

void WidgetWindow::paintEvent(QPaintEvent *event)
{
    QWidget::paintEvent(event);
    // 圆角卡片：用 Win11 系统圆角（约 8，且随系统变化），这里自绘并取更圆的 16；
    // 圆角外由 WA_TranslucentBackground 露出桌面，所以描边不用画，只填主题卡片底。
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Theme::current().cardBackground);
    painter.drawRoundedRect(QRectF(rect()), kCornerRadius, kCornerRadius);
}

void WidgetWindow::applyExpandProgress(double progress)
{
    // 右栏、间隙、车道与窗口宽度**按同一进度**一起长/缩。只动窗口宽度的话，右栏在第一帧
    // 就占满 200：左栏被瞬间挤到最左（内容中心从 110 跳到 -10 一带），再随窗口变宽滑回
    // 95——看上去就是"先跳一下、再滑一段"的两段位移。现在每一帧：
    //   左栏宽 = 窗口宽 - 边距 - 40p - 200p，中心从 110 线性走到 95（带小时位时 110→102）。
    m_expandProgress = qBound(0.0, progress, 1.0);
    const int rightWidth = qRound(kRightPanelWidth * m_expandProgress);
    m_rightPanel->setFixedWidth(rightWidth);
    const bool rightVisible = rightWidth > 0;
    if (m_rightPanel->isVisible() != rightVisible) {
        m_rightPanel->setVisible(rightVisible);
    }
    const auto setSpacer = [](QSpacerItem *item, int width) {
        if (item != nullptr) {
            item->changeSize(width, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
        }
    };
    setSpacer(m_columnGap, qRound(kColumnGap / 2 * m_expandProgress));
    setSpacer(m_toggleLane, qRound(kToggleWidth * m_expandProgress));
    setSpacer(m_columnGapAfter, qRound(kColumnGap / 2 * m_expandProgress));
    const int target = expandedTargetWidth();
    // 窗口的最小宽度是布局按**上一帧**的右栏/左栏尺寸算出来的，直接 resize 会被它夹住
    // （实测请求 320 实际得到 347：右栏还按上一帧更大的宽度算最小值）。先放开最小宽度。
    setMinimumWidth(0);
    resize(qRound(kCollapsedWidth + (target - kCollapsedWidth) * m_expandProgress),
           kWidgetHeight);
    // 立刻把布局算完：窗口宽度是同步变的，右栏/间隙是"改固定尺寸 + 等布局激活"。
    // 不激活的话同一拍里读到的几何会一半新一半旧（脚本核对时会看到内容位置跳一下），
    // 画面上也把一致性押在"LayoutRequest 一定先于下一帧绘制"上。
    if (layout() != nullptr) {
        layout()->activate();
    }
    positionToggleButton();
}

void WidgetWindow::animateExpansion()
{
    // 200ms 动画；这里插值的是"展开进度"而不是窗口宽度，
    // 好让右栏/间隙/车道跟着一起长（见 applyExpandProgress）。从当前进度接着走，
    // 连点两下也能平滑接上。
    if (m_expandAnimation == nullptr) {
        m_expandAnimation = new QVariantAnimation(this);
        m_expandAnimation->setDuration(kExpandDurationMs);
        // 两端都平缓：OutCubic 起步一帧就走掉 22%（收起时右栏控件会在一帧里被切掉
        // 一大块，看着像闪一下）；InOutCubic 起步每帧只有几像素，收放都是连续的。
        m_expandAnimation->setEasingCurve(QEasingCurve::InOutCubic);
        connect(m_expandAnimation, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) { applyExpandProgress(value.toDouble()); });
        connect(m_expandAnimation, &QVariantAnimation::finished, this,
                [this]() { applyExpandProgress(m_expanded ? 1.0 : 0.0); });
    }
    if (m_widthAnimation != nullptr) {
        m_widthAnimation->stop(); // 读数变宽触发的那条宽度动画不能和它抢窗口尺寸
    }
    setAnimationRange(m_expandAnimation, m_expandProgress, m_expanded ? 1.0 : 0.0);
    m_expandAnimation->start();
}

void WidgetWindow::animateToWidth(int targetWidth)
{
    // 只改窗口宽度（读数出现/消失小时位时把窗口收回或放到目标宽度）：右栏与间隙
    // 保持在展开态的尺寸，只有左栏宽/窄一点。
    if (m_widthAnimation == nullptr) {
        m_widthAnimation = new QVariantAnimation(this);
        m_widthAnimation->setDuration(kExpandDurationMs);
        m_widthAnimation->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_widthAnimation, &QVariantAnimation::valueChanged, this,
                [this](const QVariant &value) {
                    resize(value.toInt(), kWidgetHeight);
                });
    }
    setAnimationRange(m_widthAnimation, width(), targetWidth);
    m_widthAnimation->start();
}

bool WidgetWindow::expansionRunning() const
{
    return m_expandAnimation != nullptr
           && m_expandAnimation->state() == QAbstractAnimation::Running;
}

void WidgetWindow::updateDisplay()
{
    // 目标按钮与白噪音按钮同步（小组件订阅单例属性/服务状态；
    // 主页换目标走 `stateChanged`、白噪音走 AudioService/数据变更的信号）
    updateGoalButton();
    updateWhiteNoiseButton();

    // 只在文本真的变化时才 setText：QLabel::setText 同值也会触发 relayout+repaint；
    // 推进是 1s 一跳，没必要每个 tick 都重排一遍。
    // 返回值告诉调用方"读数变宽/变窄了"——收起态展开钮的落点跟着内容右缘走，
    // 出现/消失小时位（hh:mm:ss ↔ mm:ss）时要重新摆一次，否则会压到秒位上。
    const auto setIfChanged = [](QLabel *label, const QString &text) {
        if (label->text() == text) {
            return false;
        }
        label->setText(text);
        return true;
    };

    bool contentWidthChanged = false;
    if (m_mode == TimerKind::Pomodoro) {
        contentWidthChanged =
            setIfChanged(m_sessionLabel, jiwei_pomodoro_is_work_session(m_handles.pomodoro)
                                             ? QStringLiteral("专注")
                                             : QStringLiteral("休息"));
        const int minutes = jiwei_pomodoro_minutes(m_handles.pomodoro);
        const int seconds = jiwei_pomodoro_seconds(m_handles.pomodoro);
        contentWidthChanged |=
            setIfChanged(m_timerLabel, QString::fromUtf8("%1:%2")
                                           .arg(minutes, 2, 10, QLatin1Char('0'))
                                           .arg(seconds, 2, 10, QLatin1Char('0')));
        updatePlayPauseIcon(jiwei_pomodoro_is_active(m_handles.pomodoro));
    } else {
        contentWidthChanged |=
            setIfChanged(m_sessionLabel, jiwei_timer_is_stopwatch(m_handles.timer)
                                             ? QStringLiteral("秒表")
                                             : QStringLiteral("倒计时"));
        int days = 0, hours = 0, minutes = 0, seconds = 0;
        jiwei_timer_parts(m_handles.timer, &days, &hours, &minutes, &seconds);
        // 短显示（不含天数）
        contentWidthChanged |=
            setIfChanged(m_timerLabel, hours > 0 ? QString::fromUtf8("%1:%2:%3")
                                                       .arg(hours, 2, 10, QLatin1Char('0'))
                                                       .arg(minutes, 2, 10, QLatin1Char('0'))
                                                       .arg(seconds, 2, 10, QLatin1Char('0'))
                                                 : QString::fromUtf8("%1:%2")
                                                       .arg(minutes, 2, 10, QLatin1Char('0'))
                                                       .arg(seconds, 2, 10, QLatin1Char('0')));
        updatePlayPauseIcon(jiwei_timer_is_active(m_handles.timer));
    }
    if (contentWidthChanged) {
        // 读数变宽/变窄（出现或消失小时位）：展开态窗口的最小宽度会跟着变，
        // 这里把它收回/放到目标宽度；收起态宽度固定，只需重摆展开钮。
        // 展开动画自己在按目标宽度走，别让两条动画抢窗口尺寸。
        if (m_expanded && !expansionRunning()) {
            const int target = expandedTargetWidth();
            if (width() != target) {
                animateToWidth(target);
            }
        }
        positionToggleButton();
    }
}

void WidgetWindow::updatePlayPauseIcon(bool running)
{
    // 播放/暂停两个路径互换（不是文字符号）
    if (running == m_playIconRunning && m_playButton->icon().cacheKey() != 0) {
        return;
    }
    m_playIconRunning = running;
    setThemedIcon(m_playButton, QString::fromLatin1(running ? kPauseIcon : session_icons::kPlayIcon),
                  ThemeColor::None, kControlIconSize, QColor(kControlIconColor));
}

void WidgetWindow::updateGoalButton()
{
    // 当前目标以会话控制器为单一事实源（主页选择经控制器广播，不再轮询注册表；
    // 标题也在控制器缓存，选定时取一次）
    const QString goalId = session().goalId();
    const bool globalGoal = goalId.isEmpty() || goalId == QStringLiteral("global-goal");
    const QString goalTitle = globalGoal ? QString() : session().goalTitle();
    // 空目标时把 Content 置空（按钮仍占位 120x20），不显示"选择目标"占位文字。
    // 同值不写：每秒推进都会走到这里，同值 `setText` 仍会让按钮的 sizeHint/layout 失效。
    const QString buttonText = goalTitle.isEmpty() ? QString() : elideGoalName(goalTitle);
    if (m_goalButton->text() != buttonText) {
        m_goalButton->setText(buttonText);
    }
    if (m_goalButton->toolTip() != goalTitle) {
        m_goalButton->setToolTip(goalTitle);
    }
    // 调试（--debug-widget-trace）：把本次取标题的决策记下来，便于核对"切换目标不更新"
    if (!m_tracePath.isEmpty()) {
        m_lastPickDebug += QStringLiteral("\n  [updateGoalButton] goalId='%1' buttonText='%2' title='%3'")
                               .arg(goalId, m_goalButton->text(), goalTitle);
    }
}

void WidgetWindow::updateGoalButtonStyle()
{
    // 底色/文字色按明暗主题二选一。
    // 底色沿用写死色（#F3F4F6 / #3A3A3C）；文字色**必须与底色成对取**：
    // 写死的 #4B5563 是给浅色底用的，配暗色底几乎看不见（"黑暗模式目标文本看不见"）。
    //
    // 悬停态同样要成对：原来只换 background-color（沿 #E5E7EB），暗色分支下
    // 就变成"白字 + 浅灰底"，字直接糊掉——所以 hover 的 background 与 color 都显式给。
    const bool dark = Theme::isDark();
    const QColor bg = dark ? QColor(kGoalBgDark) : QColor(kGoalBgLight);
    const QColor fg = dark ? QColor(Qt::white) : Theme::current().textSecondary;
    const QColor hoverBg = dark ? QColor(0x4A, 0x4A, 0x4D) : QColor(kGoalHoverBg);
    const QColor hoverFg = dark ? QColor(Qt::white) : QColor(kModeText);
    m_goalButton->setStyleSheet(
        QStringLiteral("QPushButton { background-color: %1; color: %2; border: none;"
                       " border-radius: 10px; font-size: 10px; }"
                       "QPushButton:hover { background-color: %3; color: %4; }")
            .arg(bg.name(), fg.name(), hoverBg.name(), hoverFg.name()));
    Theme::markFixedColors(m_goalButton);
}

void WidgetWindow::refreshSettings()
{
    // 白噪音开关（Settings::whiteNoiseEnabled）没有 QObject 信号；外部写 settings.json
    // 时由 MainWindow 的数据变更分支推到这里。隐藏时只记脏，显示时补一次。
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    updateWhiteNoiseButton();
}

void WidgetWindow::updateWhiteNoiseButton()
{
    // 可见性/提示/颜色是共用口径（决策在 controls/WhiteNoiseButton.h，纯函数、有测试）。
    // 小组件的未播放色用固定写死的 #6B7280——
    // 与两页用主题次要文字色不同，这是三处**有意保留**的差异，所以作为参数传进去。
    const bool playing = AudioService::instance().isWhiteNoisePlaying();
    const session::WhiteNoisePresentation presentation = session::whiteNoisePresentation(
        Settings::instance().current().whiteNoiseEnabled, playing, QColor(kControlIconColor));
    // 每秒调用：仅在可见性/播放状态变化时更新（避免逐秒重建样式表）
    if (m_whiteNoiseInitialized && presentation.visible == m_whiteNoiseVisible
        && playing == m_whiteNoisePlayingState) {
        return;
    }
    m_whiteNoiseInitialized = true;
    m_whiteNoiseVisible = presentation.visible;
    m_whiteNoisePlayingState = playing;
    m_whiteNoiseButton->setVisible(presentation.visible);
    setThemedIcon(m_whiteNoiseButton, QString::fromLatin1(session_icons::kWhiteNoiseIcon),
                  ThemeColor::None, kControlIconSize, presentation.color);
    m_whiteNoiseButton->setToolTip(presentation.tooltip);
}

void WidgetWindow::updateModeButtons()
{
    const bool pomodoroActive = m_mode == TimerKind::Pomodoro;
    // 配色是小组件版式写死的固定色（#9CA3AF / #F3F4F6 / #4B5563，
    // 不随主题变化）；#F3F4F6、#4B5563 恰好等于浅色主题的悬停色/次级文字色，
    // 必须标记为固定色，否则换主题时会被误当成主题色替换掉。
    Theme::markFixedColors(m_pomodoroModeButton);
    Theme::markFixedColors(m_timerModeButton);
    m_pomodoroModeButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: %2; border: none; border-radius: 10px;"
        " font-size: 11px; }"
        "QPushButton:hover { background-color: %3; }")
                                            .arg(pomodoroActive ? Theme::color(ThemeColor::Gray400).name()
                                                                : Theme::color(ThemeColor::Gray100).name(),
                                                 pomodoroActive ? QStringLiteral("white")
                                                                : Theme::color(ThemeColor::Gray600).name(),
                                                 Theme::color(ThemeColor::Gray300).name()));
    m_timerModeButton->setStyleSheet(QStringLiteral(
        "QPushButton { background-color: %1; color: %2; border: none; border-radius: 10px;"
        " font-size: 11px; }"
        "QPushButton:hover { background-color: %3; }")
                                          .arg(!pomodoroActive ? Theme::color(ThemeColor::Gray400).name()
                                                               : Theme::color(ThemeColor::Gray100).name(),
                                               !pomodoroActive ? QStringLiteral("white")
                                                               : Theme::color(ThemeColor::Gray600).name(),
                                               Theme::color(ThemeColor::Gray300).name()));
}

void WidgetWindow::toggleExpanded()
{
    // 宽度 430 ↔ 220 动画 200ms。
    //
    // **收起时右栏必须真的不占宽度**：Qt 里 `setVisible(false)` 的控件**仍然占着布局空间**
    // （与 `隐藏` 不同），而 `m_rightPanel` 是 `setFixedWidth(200)`，
    // 加上左栏右侧那 20 的列间距——左栏可用宽度整整少 220，内容被挤到偏左。
    // 做法是把 `右栏.宽` 设成 0（见 `更新小组件尺寸`），这里照做：
    // 收起时把右栏宽度与列间距都归零，左栏因此占满剩余宽度并居中（下次布局时生效——
    // `changeSize` 会 invalidate，恰好与 200ms 宽度动画同步）。
    //
    // **展开钮也不许占位**：这里那个 20 宽是网格的一列，收起时仍会把左栏挤偏
    // （左栏 168 宽、中心 100，比窗口中心 110 偏左 10）。这里它根本不在布局里，收起时
    // 连车道 spacer 也归零——左栏拿到 188 宽、真正居中于整个窗口。右栏/间隙/车道和窗口
    // 宽度按同一进度长/缩（见 applyExpandProgress），不能在这一拍直接设成终值。
    m_expanded = !m_expanded;
    updateToggleHover();
    animateExpansion();
}

void WidgetWindow::positionToggleButton()
{
    // 落点按两个稳定态算，宽度动画期间按进度线性过渡：
    //   展开 = 两栏间隙正中（右栏左缘 - 半间隙 - 按钮宽）；
    //   收起 = 内容右侧空隙的正中（内容右缘与窗口右缘之间）。
    // "内容宽度"不能用常数：hh:mm:ss 比固定的 120 宽目标按钮宽，窗口也会被读数顶大
    // （见 widestContentWidth / expandedTargetWidth）。
    if (m_toggleButton == nullptr) {
        return;
    }
    const int buttonWidth = m_toggleButton->width();
    const int expandedTarget = expandedTargetWidth();
    // 静止时直接用右栏的实际位置；展开动画期间它还没排到最终位置，才按目标宽度推。
    const bool animating = expansionRunning();
    const int expandedX =
        (!animating && m_rightPanel != nullptr && m_rightPanel->isVisible())
            ? m_rightPanel->x() - kColumnGap / 2 - buttonWidth
            : expandedTarget - kSideMargin - kRightPanelWidth - kColumnGap / 2
                  - buttonWidth;
    // 收起态：居中于 [内容右缘, 窗口右缘]，但不越出窗口（最宽只能贴到右缘留一点余量）
    const int contentRight = collapsedContentRight();
    const int collapsedX =
        qMin(contentRight + (kCollapsedWidth - contentRight - buttonWidth) / 2,
             kCollapsedWidth - buttonWidth - kToggleEdgeGap);
    const double progress =
        qBound(0.0, double(expandedTarget - width()) / double(expandedTarget - kCollapsedWidth),
               1.0);
    // 兜底：不管窗口/布局处于哪一拍（内容把窗口顶大的瞬间、宽度动画中间帧），展开钮
    // 都不许压到正在显示的读数上。按标签**当前**几何 + 字体宽度算，所以动画中的每一帧也成立；
    // 再夹住不越出窗口（动画开始时窗口只有 220，放不下"读数右边再留 6"）。
    int textRight = 0;
    if (m_timerLabel != nullptr) {
        const QPoint labelPos = m_timerLabel->mapTo(this, QPoint(0, 0));
        const int textWidth =
            m_timerLabel->fontMetrics().horizontalAdvance(m_timerLabel->text());
        textRight = qMin(labelPos.x() + m_timerLabel->width() / 2 + (textWidth + 1) / 2,
                         labelPos.x() + m_timerLabel->width());
    }
    const int x = qMax(qRound(expandedX + (collapsedX - expandedX) * progress),
                       qMin(textRight + kToggleTextGap, width() - buttonWidth - kToggleEdgeGap));
    m_toggleButton->move(x, (height() - m_toggleButton->height()) / 2);
    m_toggleButton->raise();
}

int WidgetWindow::widestContentWidth() const
{
    // 左栏三行里最宽的一行（实际渲染宽度）：目标按钮是固定 120，会话标签
    // （专注/休息/秒表/倒计时）与计时读数则按文字量，hh:mm:ss 会比 120 宽。
    int widest = m_goalButton != nullptr ? m_goalButton->width() : 0;
    for (const QLabel *label : {m_sessionLabel, m_timerLabel}) {
        if (label != nullptr) {
            widest = qMax(widest, label->fontMetrics().horizontalAdvance(label->text()));
        }
    }
    return widest;
}

int WidgetWindow::expandedTargetWidth() const
{
    // 展开态窗口至少要 kExpandedWidth；读数变宽时左栏的最小宽度会把它顶大：
    // 16 + 内容 + 10 | 20 | 10 + 200 + 16。实测 01:23:45（宽 172）→ 444。
    return qMax(kExpandedWidth, 2 * kSideMargin + widestContentWidth() + kColumnGap
                                    + kToggleWidth + kRightPanelWidth);
}

int WidgetWindow::collapsedContentRight() const
{
    // 收起态左栏占满整窗、三行都居中 → 内容右缘 = 窗口中心 + 最宽那一行的一半，
    // 但不会越过内容区右缘（更宽的读数会被 QLabel 裁掉，按钮只需要让开可见部分）。
    return qMin(kCollapsedWidth / 2 + (widestContentWidth() + 1) / 2,
                kCollapsedWidth - kSideMargin);
}

void WidgetWindow::selectGoal()
{
    // 与主页"选择目标"用同一套菜单（GoalSelectionMenu + buildGoalSelectionMenu）：
    // 面板底色/描边/圆角、菜单项内边距、层级与"点父项选父目标"的语义都跟着主页走
    // （原来这里自己拼了一个原生 QMenu，样式与主页不一致）。
    FlatGoalsGuard flat = m_context.goals->flatten();
    if (!flat) {
        return;
    }
    GoalSelectionMenu menu(this);
    // 第一项"无目标" + 分隔线（先加一个
    // Header="无目标" 的项、点击把目标设成全局目标，再加一个 Separator）。
    // 小组件没有"清空目标"按钮，清空目标就走这一项。
    QAction *noGoal = menu.addAction(QStringLiteral("无目标"));
    noGoal->setData(QStringLiteral("global-goal"));
    menu.addSeparator();
    if (!buildGoalSelectionMenu(&menu, flat)) {
        // 空列表占位（"没有正在进行的目标"）
        menu.addAction(QStringLiteral("没有正在进行的目标"))->setEnabled(false);
    }

    // 调试追溯（--debug-widget-trace <file>，生产不设就完全不落盘）：
    // 菜单上屏后把每一项的全局中心点写出来——合成鼠标点击要用准确坐标，
    // 而构造期 actionGeometry 还没布局（停在 0,0 100x30），必须等 exec 的 nested loop。
    if (!m_tracePath.isEmpty()) {
        const QString tracePath = m_tracePath;
        QTimer::singleShot(250, &menu, [&menu, tracePath]() {
            QFile f(tracePath);
            if (!f.open(QIODevice::Append | QIODevice::Text)) {
                return;
            }
            QTextStream s(&f);
            s << "menuShownGeom=" << menu.geometry().x() << "," << menu.geometry().y() << " "
              << menu.width() << "x" << menu.height() << "\n";
            for (QAction *a : menu.actions()) {
                if (a->isSeparator()) {
                    continue;
                }
                const QPoint c = menu.mapToGlobal(menu.actionGeometry(a).center());
                s << "  item '" << a->text() << "' center=" << c.x() << "," << c.y()
                  << " data=" << a->data().toString() << "\n";
            }
            s.flush();
        });
    }
    QAction *chosen = menu.exec(mapToGlobal(m_goalButton->geometry().bottomLeft()));
    if (!m_tracePath.isEmpty()) {
        QFile f(m_tracePath);
        if (f.open(QIODevice::Append | QIODevice::Text)) {
            QTextStream s(&f);
            s << "exec 返回 chosen="
              << (chosen != nullptr ? chosen->text() : QStringLiteral("<null>"))
              << " chosenGoalId=" << menu.chosenGoalId() << "\n";
            s.flush();
        }
    }
    // 点击带次级菜单的父目标时由 GoalSelectionMenu 记录 id（exec 返回空）
    const QString newGoalId =
        chosen != nullptr ? chosen->data().toString() : menu.chosenGoalId();
    m_lastPickDebug = QStringLiteral("chosen=%1")
                          .arg(chosen != nullptr ? chosen->text() : QStringLiteral("<null>"));
    m_lastPickDebug += QStringLiteral(" newGoalId=%1").arg(newGoalId);
    if (newGoalId.isEmpty()) {
        m_lastPickDebug += QStringLiteral(" -> 空 id，直接返回（按钮不变）");
        updateGoalButton();
        return;
    }
    // 与页面"选择目标"同一条落点（停表 / 倒计时复位 / 秒表按累计时长起步）；
    // 回读控制器状态作一致性核对
    applyPickedGoal(newGoalId);
    m_lastPickDebug += QStringLiteral(" readBack=%1").arg(session().goalId());
    m_lastPickDebug += QStringLiteral(" goalsPath=%1").arg(m_context.goalsPath);
    m_lastPickDebug += QStringLiteral(" -> buttonText='%1' title='%2'")
                           .arg(m_goalButton->text(), session().goalTitle());
}

void WidgetWindow::applyPickedGoal(const QString &goalId)
{
    if (goalId == QStringLiteral("global-goal")) {
        // "无目标"是小组件唯一等价于页面"清空当前目标"的入口：计时器页的清空会停表并
        // 复位（`TimerPage` 走 `clearGoal()`），番茄钟页只换目标、不动计时
        // （`PomodoroPage` 走 `setGoalId()`）。两页怎么分，这里就怎么分。
        if (m_mode == TimerKind::Timer) {
            session().clearGoal();
        } else {
            session().setGoalId(goalId);
        }
    } else {
        // 真实目标与页面"选择目标"走**同一个入口**（`selectGoal`）：停表、倒计时复位、
        // 秒表按新目标的累计时长起步、番茄钟重置。小组件不再保留"只换目标不停表"的
        // 旧快捷语义——同一个动作在两个界面上必须得到同一个结果。
        session().selectGoal(goalId);
    }
    // 目标变了要连**计时读数**一起刷：秒表会在 `selectGoal`/`setGoalId`/`clearGoal` 里
    // 按新目标的累计时长重新起步（ADR-0002 的修订），只刷按钮会让小组件停在旧读数上——
    // 用户报的"小组件选目标不显示累计时间"正是漏了这一拍。
    updateDisplay();
    // 广播给两个页面：否则它们要等自己下一次 1s tick 才刷目标名与读数（靠
    // `计时服务` 的属性变更通知里，`当前目标` 分支即时推过去）
    emit goalChanged(m_mode);
}

QString WidgetWindow::debugGoalButtonText() const
{
    return m_goalButton != nullptr ? m_goalButton->text() : QString();
}

void WidgetWindow::debugPickFirstGoal()
{
    // 调试：直接把第一个"进行中"的目标设为当前目标（跳过菜单交互），
    // 用来核对目标按钮的文字在明暗两套主题下的可读性。
    for (const GoalRow &row : m_context.goals->snapshot().flattenRows()) {
        if (row.status == 0 && row.id != QStringLiteral("global-goal")) {
            applyPickedGoal(row.id); // 与 selectGoal 同一个落点（含读数刷新与广播）
            break;
        }
    }
}

void WidgetWindow::onSessionTicked(jiwei::TimerKind kind)
{
    // 只关心当前模式：另一侧就算在跑，也不用把这一侧的标签重画一遍。
    if (kind != m_mode) {
        return;
    }
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    // `updateDisplay()` 已经刷过目标按钮；每秒推进只走这一条链。
    updateDisplay();
    m_refreshGate.markClean();
}

void WidgetWindow::onStateChanged(jiwei::TimerKind kind)
{
    // 主页面的状态变了（重置/播放暂停/停止/切换模式/应用设置）：
    // 立刻跟上，不靠轮询。目标同步也顺带做一次（目标可能是在主页选的）。
    if (kind != m_mode) {
        return;
    }
    ++m_stateChangedHits; // 探针计数
    if (!isVisible()) {
        m_refreshGate.markDirty();
        return;
    }
    // `updateDisplay()` 已经刷过目标按钮（换目标也走这里）。
    updateDisplay();
    m_refreshGate.markClean();
}

void WidgetWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_refreshGate.shouldRefreshOnShow()) {
        updateDisplay();
    }
    // 自动显示/置顶后窗口可能正好出现在光标下：按当前位置补一次显隐判断。
    updateToggleHover();
}

void WidgetWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // 展开钮浮在布局之上：两种状态都要按当前窗口宽度重算落点（宽度动画每帧都走这里）。
    positionToggleButton();
}

void WidgetWindow::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    // 窗口收起来时别让看门狗空转（下次显示由 showEvent 重新判一次）。
    ensureHoverWatch(false);
}

bool WidgetWindow::eventFilter(QObject *watched, QEvent *event)
{
    // 鼠标进/出卡片（或在其子控件之间移动）时重算展开钮的显隐。子控件之间切换会先发
    // Leave 再发 Enter，所以不计数，每次都拿"光标是否还在窗口矩形里"重新判一遍。
    if (event->type() == QEvent::Enter || event->type() == QEvent::Leave) {
        updateToggleHover();
    }
    return QWidget::eventFilter(watched, event);
}

void WidgetWindow::updateToggleHover()
{
    if (m_toggleButton == nullptr) {
        return;
    }
    // 展开态常显（它是两栏之间唯一的分隔/入口）；收起态只在鼠标位于卡片内时显示——
    // 两张竖线是给"想展开"的人看的，不占用平时观感。窗口本身不可见时一律按"不在里面"
    // 处理（hideEvent 已经停表，这里兜住排队中的那一拍）。
    const bool inside = isVisible() && rect().contains(mapFromGlobal(QCursor::pos()));
    setToggleVisible(m_expanded || inside);
    // 收起态按钮可见期间用一只轻量看门狗复核光标：窗口收放时尺寸一直在变，Windows 不保证
    // 这时补一个 Leave，只靠 Enter/Leave 会把"第一次离开"漏掉（按钮就一直挂着）。
    // 只在正悬停着收起态小组件的那段时间走（180ms 一次），按钮一隐藏/展开就停表。
    ensureHoverWatch(!m_expanded && inside);
}

void WidgetWindow::ensureHoverWatch(bool on)
{
    if (on) {
        if (m_hoverWatch == nullptr) {
            m_hoverWatch = new QTimer(this);
            m_hoverWatch->setInterval(kToggleHoverWatchMs);
            connect(m_hoverWatch, &QTimer::timeout, this, [this]() {
                ++m_hoverWatchTicks; // 调试：dumpGeometry 里能看出看门狗在走/已停
                updateToggleHover();
            });
        }
        if (!m_hoverWatch->isActive()) {
            m_hoverWatch->start();
        }
    } else if (m_hoverWatch != nullptr) {
        m_hoverWatch->stop();
    }
}

void WidgetWindow::setToggleVisible(bool visible)
{
    if (m_toggleButton == nullptr || m_toggleOpacity == nullptr || m_toggleVisible == visible) {
        return;
    }
    m_toggleVisible = visible;
    // 隐形时别吃点击：否则用户会在看不见的按钮上误触展开（此时点击应落回窗口的拖动）。
    m_toggleButton->setAttribute(Qt::WA_TransparentForMouseEvents, !visible);
    if (visible) {
        m_toggleButton->show();
    }
    if (m_toggleFade == nullptr) {
        m_toggleFade = new QPropertyAnimation(m_toggleOpacity, "opacity", this);
        m_toggleFade->setDuration(kToggleFadeDurationMs);
        m_toggleFade->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_toggleFade, &QPropertyAnimation::finished, this, [this]() {
            if (!m_toggleVisible) {
                m_toggleButton->hide();
            }
        });
    }
    m_toggleFade->stop();
    m_toggleFade->setStartValue(m_toggleOpacity->opacity());
    m_toggleFade->setEndValue(visible ? 1.0 : 0.0);
    m_toggleFade->start();
}

void WidgetWindow::debugClickGoalButton()
{
    // 合成点击目标按钮 → 走真实 selectGoal() → menu.exec() 打开菜单。
    // 该调用会阻塞在菜单的事件循环里，所以后面的步骤由 MainWindow 的定时器在
    // exec 期间触发（nested event loop 照常跑定时器）。
    const QPoint center = m_goalButton->rect().center();
    QMouseEvent press(QEvent::MouseButtonPress, center, m_goalButton->mapToGlobal(center),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, center, m_goalButton->mapToGlobal(center),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(m_goalButton, &press);
    QApplication::sendEvent(m_goalButton, &release);
}

void WidgetWindow::debugClickActiveMenuItem(int index, const QString &resultFile)
{
    // 菜单已打开（selectGoal 正在 exec）时，合成点击它的第 index 个可点项。
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (menu == nullptr) {
        m_lastPickDebug = QStringLiteral("菜单没打开");
        if (!resultFile.isEmpty()) {
            QFile f(resultFile);
            if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream s(&f);
                s << m_lastPickDebug << "\n";
            }
        }
        return;
    }
    QList<QAction *> items;
    for (QAction *a : menu->actions()) {
        if (!a->isSeparator()) {
            items << a;
        }
    }
    m_lastPickDebug = QStringLiteral("菜单项=%1").arg(items.size());
    for (QAction *a : items) {
        m_lastPickDebug += QStringLiteral(" [%1 data=%2]").arg(a->text(), a->data().toString());
    }
    if (!items.isEmpty()) {
        const int idx = qBound(0, index, items.size() - 1);
        QAction *target = items.at(idx);
        m_lastPickDebug += QStringLiteral(" -> 点第%1项 '%2'").arg(idx).arg(target->text());
        const QPoint pos = menu->actionGeometry(target).center();
        QMouseEvent press(QEvent::MouseButtonPress, pos, menu->mapToGlobal(pos), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease, pos, menu->mapToGlobal(pos),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(menu, &press);
        QApplication::sendEvent(menu, &release);
        menu->close();
    }
    // 结果写在点击之后（此时 selectGoal 的收尾逻辑已把目标落到注册表与按钮上）
    if (!resultFile.isEmpty()) {
        QFile f(resultFile);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream s(&f);
            s << m_lastPickDebug << "\n";
            s << "buttonText='" << m_goalButton->text() << "' title='"
              << session().goalTitle() << "'\n";
            s.flush();
        }
    }
}

void WidgetWindow::debugPickTwice(int firstIndex, int secondIndex, const QString &resultFile)
{
    // 关键场景：已经选了一个目标，再切到另一个——用户反馈这时按钮文字不更新。
    // 两次都走与 selectGoal 相同的"菜单读结果 → 落控制器 → 刷新按钮"链路，
    // 但共用同一个 WidgetWindow 实例（目标状态在控制器，跨次选择自然延续）。
    const auto pick = [this](int index) {
        FlatGoalsGuard flat = m_context.goals->flatten();
        if (!flat) {
            return QStringLiteral("goals=null");
        }
        GoalSelectionMenu menu(this);
        QAction *noGoal = menu.addAction(QStringLiteral("无目标"));
        noGoal->setData(QStringLiteral("global-goal"));
        menu.addSeparator();
        if (!buildGoalSelectionMenu(&menu, flat)) {
            menu.addAction(QStringLiteral("没有正在进行的目标"))->setEnabled(false);
        }

        QList<QAction *> items;
        for (QAction *a : menu.actions()) {
            if (!a->isSeparator()) {
                items << a;
            }
        }
        if (items.isEmpty()) {
            return QStringLiteral("no items");
        }
        QAction *target = items.at(qBound(0, index, items.size() - 1));
        const QString newGoalId = target->data().toString();
        const QString before =
            QStringLiteral("改前 id='%1' title='%2'")
                .arg(session().goalId(), session().goalTitle());
        if (newGoalId.isEmpty()) {
            updateGoalButton();
            return before + QStringLiteral(" -> 空 id");
        }
        applyPickedGoal(newGoalId);
        return QStringLiteral("点'%1' newId=%2 回读=%3 | %4 | 结果 buttonText='%5' title='%6'%7")
            .arg(target->text(), newGoalId, session().goalId(), before, m_goalButton->text(),
                 session().goalTitle(), m_lastPickDebug);
    };

    // 必须先回到"无目标"，保证第一次是"从无到有"（控制器状态回读一致）
    applyPickedGoal(QStringLiteral("global-goal"));

    QString log = QStringLiteral("初始 buttonText='%1'\n").arg(m_goalButton->text());
    log += QStringLiteral("第1次: ") + pick(firstIndex) + QStringLiteral("\n");
    log += QStringLiteral("第2次: ") + pick(secondIndex) + QStringLiteral("\n");
    log += QStringLiteral("第2次后按钮: '%1'\n").arg(m_goalButton->text());

    QFile out(resultFile);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QTextStream s(&out);
        s << log;
        s.flush();
    }
    m_lastPickDebug = log;
    QApplication::quit();
}

void WidgetWindow::debugTimerSeedProbe(const QString &file, bool quitWhenDone)
{
    // 找第一个"进行中"目标（排除全局哨兵）：与 debugPickFirstGoal 同一口径
    QString goalId;
    for (const GoalRow &row : m_context.goals->snapshot().flattenRows()) {
        if (row.status == 0 && !row.id.isEmpty() && row.id != QStringLiteral("global-goal")) {
            goalId = row.id;
            break;
        }
    }

    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    stream << "goalId=" << goalId << "\n";
    if (goalId.isEmpty()) {
        stream << "没有进行中的目标，无法核对\n";
        stream.flush();
        if (quitWhenDone) {
            QApplication::quit();
        }
        return;
    }
    const int expected = m_context.goals->durations(goalId).elapsedSeconds;
    stream << "该目标累计时长=" << expected << " 秒\n";

    // 切到计时器模式（走模式按钮的同一条路径）
    m_timerModeButton->click();
    stream << "模式=计时器 是秒表=" << (jiwei_timer_is_stopwatch(m_handles.timer) ? 1 : 0) << "\n";

    // 计时前先记下当前秒数，便于分辨"播种"与"沿用旧值"
    int d0 = 0, h0 = 0, m0 = 0, s0 = 0;
    jiwei_timer_parts(m_handles.timer, &d0, &h0, &m0, &s0);
    stream << "选目标前的秒表读数=" << (d0 * 86400 + h0 * 3600 + m0 * 60 + s0) << " 秒\n";

    // 走真实的"小组件选目标"路径（applyPickedGoal 内含读数刷新与向页面广播）
    applyPickedGoal(goalId);

    int d = 0, h = 0, m = 0, s = 0;
    jiwei_timer_parts(m_handles.timer, &d, &h, &m, &s);
    const int actual = d * 86400 + h * 3600 + m * 60 + s;
    stream << "选目标后的秒表读数=" << actual << " 秒\n";
    stream << "与累计时长一致=" << (actual == expected ? 1 : 0) << "\n";
    stream << "目标按钮文字='" << m_goalButton->text() << "'\n";
    // **不再手动刷显示**：标签必须在选完目标的同一条调用链里就是新值（这正是
    // "小组件选了目标却看不到累计时长"的判据）。探针自己补刷会把回归掩盖成通过。
    stream << "计时标签文字='" << m_timerLabel->text() << "'\n";

    // 模式切换按钮：倒计时 → 秒表。与计时器页的"计时"按钮同一口径——切回秒表
    // 必须按当前目标的累计时长起步（此前小组件这里传 0，换模式后显示 0:00）。
    m_modeToggleButton->click();
    stream << "切到倒计时后标签='" << m_timerLabel->text() << "'\n";
    m_modeToggleButton->click();
    stream << "切回秒表后标签='" << m_timerLabel->text() << "'（应为累计时长）\n";
    stream.flush();
    if (quitWhenDone) {
        QApplication::quit();
    }
}

void WidgetWindow::debugModeSyncProbe(const QString &file)
{
    // 量"切换番茄钟/计时器模式后，目标显示有没有跟着换"：
    // 两个模式在共享注册表里各存一个不同的目标（kind 0=番茄钟、1=计时器），
    // 然后来回切模式，记录每次切换后按钮文字。若按钮不跟着变，就是缓存/读取的问题。
    QString pomodoroGoal = QStringLiteral("global-goal");
    QString timerGoal = QStringLiteral("global-goal");
    {
        int taken = 0;
        for (const GoalRow &row : m_context.goals->snapshot().flattenRows()) {
            if (row.status != 0 || row.id.isEmpty() || row.id == QStringLiteral("global-goal")) {
                continue;
            }
            if (taken == 0) {
                pomodoroGoal = row.id;
            } else {
                timerGoal = row.id;
            }
            if (++taken >= 2) {
                break;
            }
        }
    }
    // 两个控制器各持一个不同的目标（互斥判定与回读都在控制器上）
    m_sessions.at(TimerKind::Pomodoro).debugSetGoalId(pomodoroGoal);
    m_sessions.at(TimerKind::Timer).debugSetGoalId(timerGoal);

    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    stream << "sessions: pomodoro=" << pomodoroGoal << " timer=" << timerGoal
           << "\n";

    const auto report = [&](const char *step) {
        // 目标以当前模式的控制器为准，按钮直接跟它（不再有"清缓存重读注册表"一步）
        updateGoalButton();
        stream << QString::fromUtf8(step) << ": mode="
               << (m_mode == TimerKind::Pomodoro ? "pomodoro" : "timer")
               << " buttonText='" << m_goalButton->text() << "'" << "\n";
        stream.flush();
    };

    m_mode = TimerKind::Pomodoro;
    updateModeButtons();
    report("初始（番茄钟）");

    // 模拟点"计时器"模式按钮（走按钮的 clicked → 同一段 lambda）
    m_timerModeButton->click();
    report("点击『计时器』后");

    // 模拟点"番茄钟"模式按钮
    m_pomodoroModeButton->click();
    report("点击『番茄钟』后");
    out.close();
    QApplication::quit();
}

void WidgetWindow::debugSetTimerMode(bool pomodoro)
{
    // 走真按钮的同一条 clicked 路径（与用户点模式按钮一致）。
    if (pomodoro) {
        m_pomodoroModeButton->click();
    } else {
        m_timerModeButton->click();
    }
}

QString WidgetWindow::debugTimerModeName() const
{
    return m_mode == TimerKind::Pomodoro ? QStringLiteral("pomodoro") : QStringLiteral("timer");
}

void WidgetWindow::debugRequestOpenMainWindow()
{
    emit showMainWindowRequested(m_mode == TimerKind::Pomodoro);
}

void WidgetWindow::debugPickGoalMenu(bool pickNoGoal)
{
    // 用与 selectGoal 完全相同的菜单构建 + 合成点击，走一遍真实的
    // "选中 → 写入注册表 → 刷新按钮"链路。pickNoGoal=true 时点的是第一项"无目标"。
    FlatGoalsGuard flat = m_context.goals->flatten();
    if (!flat) {
        m_lastPickDebug = QStringLiteral("goals=null path=%1").arg(m_context.goalsPath);
        return;
    }
    GoalSelectionMenu menu(this);
    // 与 selectGoal 保持完全一致的构建顺序
    QAction *noGoal = menu.addAction(QStringLiteral("无目标"));
    noGoal->setData(QStringLiteral("global-goal"));
    menu.addSeparator();
    if (!buildGoalSelectionMenu(&menu, flat)) {
        menu.addAction(QStringLiteral("没有正在进行的目标"))->setEnabled(false);
    }

    m_lastPickDebug = QStringLiteral("menuItems=%1").arg(menu.actions().size());
    for (QAction *a : menu.actions()) {
        m_lastPickDebug += QStringLiteral(" [%1 data=%2]")
                               .arg(a->text(), a->data().toString());
    }

    // 合成点击（与鼠标点击走同一条 mouseReleaseEvent）
    QAction *target = nullptr;
    if (pickNoGoal) {
        target = noGoal;
    } else {
        for (QAction *a : menu.actions()) {
            // 跳过"无目标"和分隔线，取第一个真目标
            if (a->isEnabled() && !a->isSeparator()
                && a->data().toString() != QStringLiteral("global-goal")
                && !a->data().toString().isEmpty()) {
                target = a;
                break;
            }
        }
    }
    if (target == nullptr) {
        m_lastPickDebug += QStringLiteral(" -> 没有可点项");
        return;
    }
    m_lastPickDebug += QStringLiteral(" -> 点击 '%1'").arg(target->text());
    menu.popup(mapToGlobal(m_goalButton->geometry().bottomLeft()));
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    const QPoint itemPos = menu.actionGeometry(target).center();
    QMouseEvent press(QEvent::MouseButtonPress, itemPos, menu.mapToGlobal(itemPos),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, itemPos, menu.mapToGlobal(itemPos),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(&menu, &press);
    QApplication::sendEvent(&menu, &release);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    menu.close();

    // 菜单关掉后回到 selectGoal 的收尾逻辑（把选中项落到注册表与按钮）
    const QString newGoalId =
        target->data().toString().isEmpty() ? menu.chosenGoalId() : target->data().toString();
    m_lastPickDebug += QStringLiteral(" newGoalId=%1").arg(newGoalId);
    if (newGoalId.isEmpty()) {
        updateGoalButton();
        return;
    }
    applyPickedGoal(newGoalId);
    m_lastPickDebug += QStringLiteral(" readBack=%1").arg(session().goalId());
    m_lastPickDebug += QStringLiteral(" -> buttonText='%1' title='%2' goalId='%3'")
                           .arg(m_goalButton->text(), session().goalTitle(), session().goalId());
}

void WidgetWindow::debugResetSyncProbe(const QString &file)
{
    // 量"另一侧改状态 → 本侧立刻跟"的延迟，两个方向都测：
    //  A) 小组件点重置  → 主页面刷新（widget → page）
    //  B) 主页面点重置  → 小组件刷新（page → widget，靠 PomodoroPage::stateChanged）
    // 判据都是"同一轮事件里是否已经跟上了"：如果只能靠各自的定时器（页面 1s tick /
    // 小组件 100ms 轮询），那一轮事件里是追不上的。
    m_mode = TimerKind::Pomodoro;
    updateModeButtons();

    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    const auto expectedText = [this]() {
        return QString::fromUtf8("%1:%2")
            .arg(jiwei_pomodoro_minutes(m_handles.pomodoro), 2, 10, QLatin1Char('0'))
            .arg(jiwei_pomodoro_seconds(m_handles.pomodoro), 2, 10, QLatin1Char('0'));
    };

    // 先让两边跑几拍
    for (int i = 0; i < 40; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(10);
    }

    // ---- A) 小组件改状态 → 主页面刷新（主页面只在自己的 tick 里读状态） ----
    jiwei_pomodoro_toggle_play_pause(m_handles.pomodoro);
    const qint64 aEmit = QDateTime::currentMSecsSinceEpoch();
    jiwei_pomodoro_reset(m_handles.pomodoro);
    m_sessions.refreshClock();
    updateDisplay();
    emit timerStateChanged(TimerKind::Pomodoro);
    const qint64 aDone = QDateTime::currentMSecsSinceEpoch();
    stream << "A widget->page: emitRoundTripMs=" << (aDone - aEmit)
           << " (0 = 主页面在同一轮事件里就刷新了)\n";

    // ---- B) 主页面改状态 → 小组件刷新：直接走页面的重置路径 ----
    // 把小组件的标签故意写成过期值，再让主页面重置；若小组件能在一轮事件里改回来，
    // 说明 stateChanged 通知生效（否则要等最久 100ms 的轮询）。
    jiwei_pomodoro_toggle_play_pause(m_handles.pomodoro); // 跑起来
    m_sessions.refreshClock();
    for (int i = 0; i < 20; ++i) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(10);
    }
    m_timerLabel->setText(QStringLiteral("88:88")); // 故意过期
    emit resetRequestedForProbe(TimerKind::Pomodoro);                 // MainWindow 接去调页面的重置
    // 只投递队列事件（不跑定时器、不 sleep）：给 stateChanged 的队列连接执行机会。
    // 队列投递是嵌套的（探针→MainWindow→页面→emit→小组件），所以多投递几轮；
    // 关键是全程不 sleep，若小组件只有 100ms 轮询，这些投递里它是追不上来的。
    for (int i = 0; i < 8; ++i) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    }
    const bool caughtUp = m_timerLabel->text() == expectedText();
    stream << "stateChangedHits=" << m_stateChangedHits << "\n";
    stream << "B page->widget: afterOneEventLoop caughtUp=" << (caughtUp ? 1 : 0)
           << " label=" << m_timerLabel->text() << " state=" << expectedText() << "\n";
    stream << "B 对照：只靠 100ms 轮询时，一轮事件循环内追上来的概率≈0\n";
    stream.flush();
    out.close();
    QApplication::quit();
}

void WidgetWindow::debugSyncProbe(const QString &file)
{
    // 量"小组件显示"与"核心状态"的偏差：核心状态每秒被注册表推进一次，
    // 小组件只跟 `ticked`/`stateChanged`。若两者长期不一致，说明显示链路自己慢了。
    jiwei_pomodoro_reset(m_handles.pomodoro);
    jiwei_pomodoro_toggle_play_pause(m_handles.pomodoro); // 启动
    m_sessions.refreshClock();
    m_mode = TimerKind::Pomodoro;
    updateModeButtons();

    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    QTextStream stream(&out);
    const qint64 start = QDateTime::currentMSecsSinceEpoch();
    int samples = 0;
    int mismatches = 0;
    int maxLagMs = 0;
    qint64 mismatchSince = 0;
    QStringList events;
    // 跑 6 秒：前 5 秒每秒会被主页面 tick 一次（--page 切到番茄钟页时其 1s 定时器在跑）
    while (QDateTime::currentMSecsSinceEpoch() - start < 6000) {
        // 先跑一轮事件循环（主页面的 1s tick 与小组件自己的定时器都在这里触发），
        // 再**先读标签、后读核心状态**：若两者不同，说明显示落后于状态。
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        const QString label = m_timerLabel->text();
        const QString expected = QString::fromUtf8("%1:%2")
                                     .arg(jiwei_pomodoro_minutes(m_handles.pomodoro), 2, 10,
                                          QLatin1Char('0'))
                                     .arg(jiwei_pomodoro_seconds(m_handles.pomodoro), 2, 10,
                                          QLatin1Char('0'));
        ++samples;
        const bool same = label == expected;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (!same) {
            ++mismatches;
            if (mismatchSince == 0) {
                mismatchSince = now;
            }
            maxLagMs = qMax(maxLagMs, int(now - mismatchSince));
            if (events.size() < 12) {
                events << QStringLiteral("t=%1ms label=%2 state=%3")
                              .arg(now - start)
                              .arg(label, expected);
            }
        } else {
            mismatchSince = 0;
        }
        QThread::msleep(15);
    }
    stream << "samples=" << samples << " mismatches=" << mismatches
           << " maxMismatchMs=" << maxLagMs << "\n";
    stream << "events:\n" << events.join(QLatin1Char('\n')) << "\n";
    stream.flush();
    out.close();
    QApplication::quit();
}

void WidgetWindow::debugOpenGoalMenu()
{
    selectGoal();
}

void WidgetWindow::applyTopmost(bool topmost)
{
    setWindowFlag(Qt::WindowStaysOnTopHint, topmost);
    if (isVisible()) {
        show(); // 窗口标志变更需要重新 show
    }
}

void WidgetWindow::mousePressEvent(QMouseEvent *event)
{
    QWidget::mousePressEvent(event);
    if (event->button() == Qt::LeftButton) {
        m_dragging = true;
        m_dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
    }
}

void WidgetWindow::mouseMoveEvent(QMouseEvent *event)
{
    QWidget::mouseMoveEvent(event);
    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - m_dragOffset);
    }
}

void WidgetWindow::mouseReleaseEvent(QMouseEvent *event)
{
    QWidget::mouseReleaseEvent(event);
    if (m_dragging) {
        m_dragging = false;
        // 保存位置（位置持久化）
        Settings::instance().setWidgetPosition(x(), y());
    }
}

void WidgetWindow::mouseDoubleClickEvent(QMouseEvent *event)
{
    QWidget::mouseDoubleClickEvent(event);
    // 双击打开主窗口并切到对应模式
    emit showMainWindowRequested(m_mode == TimerKind::Pomodoro);
}

void WidgetWindow::contextMenuEvent(QContextMenuEvent *event)
{
    QWidget::contextMenuEvent(event);
    QMenu menu(this);
    menu.addAction(QStringLiteral("关闭小组件"), this, [this]() { hide(); });
    menu.exec(event->globalPos());
}

void WidgetWindow::debugToggleExpanded()
{
    toggleExpanded();
}

void WidgetWindow::debugShowHoursReading()
{
    // 只换读数文本（不跑计时器）：updateDisplay 的 1s tick 没会话推进就不会来覆盖它。
    m_timerLabel->setText(QStringLiteral("01:23:45"));
    positionToggleButton();
    update();
}

void WidgetWindow::dumpGeometry(const QString &file)
{
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    grab().save(file + QStringLiteral(".png")); // 顺带留整窗截图
    QTextStream stream(&out);
    stream << "window=" << width() << "x" << height() << " dpr=" << devicePixelRatioF() << "\n";
    stream << "expanded=" << (m_expanded ? 1 : 0) << "\n";
    stream << "themeIsDark=" << (Theme::isDark() ? 1 : 0) << "\n";
    // 位置/置顶来自设置（Settings 模块读 settings.json 的 WidgetWindowLeft/Top/Topmost）：
    // 写进几何文本才能核对"设置里的位置真的被读到了"，否则只能目测窗口落在哪。
    stream << "pos=" << x() << "," << y() << " topmost="
           << (windowFlags().testFlag(Qt::WindowStaysOnTopHint) ? 1 : 0) << "\n";
    stream << "whiteNoiseEnabled=" << (Settings::instance().current().whiteNoiseEnabled ? 1 : 0)
           << "\n";
    // 读数宽度决定收起态展开钮的落点（见 collapsedContentRight）：写出来便于核对
    // "带小时位的读数比目标按钮宽"时按钮有没有跟着让位。
    stream << "timerTextWidth=" << m_timerLabel->fontMetrics().horizontalAdvance(
                                      m_timerLabel->text())
           << " label='" << m_timerLabel->text() << "'\n";
    // 展开/收起的进度：宽度动画期间几何文本能看出"右栏/间隙/窗口是同一进度"。
    stream << "expandProgress=" << m_expandProgress << " animRunning="
           << (expansionRunning() ? 1 : 0) << "\n";
    // 收起态看门狗的拍数：悬停期间应持续增长，移出/展开后应停住（见 ensureHoverWatch）。
    stream << "hoverWatchTicks=" << m_hoverWatchTicks << " active="
           << (m_hoverWatch != nullptr && m_hoverWatch->isActive() ? 1 : 0) << "\n";
    stream << "goalStyleSheet=" << m_goalButton->styleSheet().replace(QLatin1Char('\n'), ' ')
           << "\n";
    const auto report = [&](const char *name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QPoint pos = widget->mapTo(this, QPoint(0, 0));
        stream << name << "=" << pos.x() << "," << pos.y() << " " << widget->width() << "x"
               << widget->height() << " visible=" << (widget->isVisible() ? 1 : 0) << "\n";
    };
    report("sessionLabel", m_sessionLabel);
    report("timerLabel", m_timerLabel);
    report("goalButton", m_goalButton);
    report("toggleButton", m_toggleButton);
    report("rightPanel", m_rightPanel);
    report("pomodoroMode", m_pomodoroModeButton);
    report("timerMode", m_timerModeButton);
    report("reset", m_resetButton);
    report("play", m_playButton);
    report("stop", m_stopButton);
    report("modeToggle", m_modeToggleButton);
    report("whiteNoise", m_whiteNoiseButton);
    stream.flush();
    out.close();
}

} // namespace jiwei
