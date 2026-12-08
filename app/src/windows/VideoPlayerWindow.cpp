#include "VideoPlayerWindow.h"

#include "controls/ConfirmDialog.h"
#include "controls/HoverEffects.h"
#include "controls/SeekSlider.h" // 可定位进度条（与语音内联播放条**同一颗**）
#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "durationtext.h" // formatMediaTime：进度文案与缩略图角标是同一个口径
#include "theme/Theme.h"
#include "windows/file_reveal.h" // "打开所在目录"的判定（与图片查看窗、附件行共用一份）
#include "windows/MissingAttachment.h" // "文件找不到了"那句话（票 08：与卡片上同一份字面量）
#include "windows/window_frame.h" // 整窗尺寸 → 客户区（与图片查看窗共用一份）

#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSlider>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoWidget>

namespace jiwei
{
namespace
{
// 播放窗自己的版式（逻辑像素）。早期实现没有这个窗，所以数值是按既有两个窗（时间线 550x660、
// 图片查看 800x600）的骨架定的：视频区吃掉剩余高度，底部一条固定高的控件条。
constexpr int kWindowWidth = 900;
constexpr int kWindowHeight = 600;
constexpr int kBarPadding = 10;
constexpr int kBarHeight = 68;      // 10 + 48 + 10（进度那颗要放下读数气泡，见 SeekSlider.h）
constexpr int kButtonSide = 36;
constexpr int kButtonGap = 8;
constexpr int kIconSize = 20;
constexpr int kVolumeWidth = 96;
/// 音量数值那颗小字的宽度（"100%" 放得下，且不会随数值跳动而改变布局）
constexpr int kVolumeLabelWidth = 38;

// 控件条上的图标（24x24 视图框的 Path Data；播放/暂停复用会话界面那一份，
// 另外四颗是本窗独有的）。
constexpr const char *kVolumeIcon =
    "M14,3.23V5.29C16.89,6.15 19,8.83 19,12C19,15.17 16.89,17.85 14,18.71V20.77C18,19.86 21,16.28 "
    "21,12C21,7.72 18,4.14 14,3.23M16.5,12C16.5,10.23 15.48,8.71 14,7.97V16.02C15.48,15.29 "
    "16.5,13.77 16.5,12M3,9V15H7L12,20V4L7,9H3Z";
constexpr const char *kVolumeMuteIcon =
    "M12,4L9.91,6.09L12,8.18M4.27,3L3,4.27L7.73,9H3V15H7L12,20V13.27L16.25,17.53C15.58,18.04 "
    "14.83,18.46 14,18.7V20.77C15.38,20.45 16.63,19.82 17.68,18.96L19.73,21L21,19.73L12,10.73M19,12"
    "C19,12.94 18.8,13.82 18.46,14.64L19.97,16.15C20.62,14.91 21,13.5 21,12C21,7.72 18,4.14 14,3.23"
    "V5.29C16.89,6.15 19,8.83 19,12M16.5,12C16.5,10.23 15.48,8.71 14,7.97V10.18L16.45,12.63"
    "C16.5,12.43 16.5,12.21 16.5,12Z";
constexpr const char *kFullscreenIcon =
    "M5,5H9V3H3V9H5V5M19,5V9H21V3H15V5H19M5,19V15H3V21H9V19H5M19,19H15V21H21V15H19V19Z";
// 文件夹图标（"打开所在目录"）与输入入口那颗"添加附件"**共用一份定义**：见
// `controls/SessionIcons.h` 的 `kFolderIcon`（它此前住在这里的匿名命名空间里，搬出去是为了
// 两处不可能画得不一样）。
// 这里此前还有一颗 kCloseIcon（控件条右端的"关闭"）。它删掉了：系统标题栏已有 ✕，而
// **图片查看窗早就因为同一条理由删过它自己那颗**（见 ImageViewerWindow.cpp 里那句
// "红色按钮既重复又抢眼"）。关窗仍是两条路：标题栏 ✕ 与 Esc（见 keyPressEvent）。

/// 控件条上的图标按钮（透明底、悬停换 HoverColor）。
QPushButton *barButton(QWidget *parent, const QString &pathData, const QString &tooltip)
{
    auto *button = new QPushButton(parent);
    button->setFixedSize(kButtonSide, kButtonSide);
    button->setCursor(Qt::PointingHandCursor);
    button->setToolTip(tooltip);
    button->setStyleSheet(QStringLiteral("QPushButton { background: transparent; border: none;"
                                         " border-radius: 8px; }"
                                         "QPushButton:hover { background-color: %1; }")
                              .arg(Theme::current().hoverColor.name()));
    setThemedIcon(button, pathData, ThemeColor::TextSecondary, kIconSize);
    return button;
}

/// 音量滑块：与进度那一颗**同一套轨道/滑块数**（`seek_slider::styleSheet`），但它**不是**
/// 可定位进度（点一下跳到某个音量没有意义），所以它仍是普通 `QSlider`，旁边另有一颗数值标签。
QString volumeSliderStyleSheet()
{
    return seek_slider::styleSheet();
}
} // namespace

VideoPlayerWindow::VideoPlayerWindow(const QString &absolutePath, QWidget *owner,
                                     media_playback::MediaPlayback *playback)
    // **不要**把 owner 传给 QWidget：那会让播放窗成为 owner 的子对象，时间线/板窗带
    // `WA_DeleteOnClose`，一关就把播放窗一起析构。owner 只在 showEvent 里用来居中。
    : QWidget(nullptr)
    , m_path(absolutePath)
    , m_owner(owner)
    , m_playback(playback)
{
    setWindowTitle(QStringLiteral("视频播放"));
    // 显式声明成顶层窗口。本窗不以打开它的窗口为 Qt 父对象：与图片查看窗、分析板
    // 同一条生命周期——关掉时间线/板窗不会带走正在播放的这一个。
    setWindowFlags(Qt::Window);
    resize(kWindowWidth, kWindowHeight);

    buildUi();

    // **不再持有自己的 QMediaPlayer**（决定票 04 第 3 条）：本窗只是应用级模型的另一个
    // 画面宿主。播放/暂停/进度/音量/全屏全部变成对模型的操作。
    if (m_playback != nullptr) {
        m_playback->attachVideoHost(m_video);
        connect(m_playback, &media_playback::MediaPlayback::changed, this,
                [this]() { applyModelState(); });
    }

    if (!QFileInfo::exists(m_path)) {
        // 卡片上写着同一句（`missing_attachment::missingText()`）：点开一个丢了的视频，
        // 播放窗说的与卡片上说的是同一件事、同一句话。
        m_statusLabel->setText(QStringLiteral("%1：%2")
                                   .arg(missing_attachment::missingText(),
                                        QDir::toNativeSeparators(m_path)));
    } else if (m_playback == nullptr) {
        m_statusLabel->setText(QStringLiteral("播放器不可用"));
    } else {
        startPlayback(); // 点开就播（用户点缩略图就是为了看那一段）
    }
    applyModelState();
    Theme::registerThemeWindow(this);
}

void VideoPlayerWindow::startPlayback()
{
    if (m_playback == nullptr || m_path.isEmpty()) {
        return;
    }
    m_playback->play(&m_playbackOwner, m_path, m_path, media_playback::MediaKind::Video);
}

VideoPlayerWindow::~VideoPlayerWindow()
{
    // 兜底：即使窗口不是经 closeEvent 关的（应用收尾直接析构），也要停自己起的播放、
    // 摘掉画面宿主——不能留下一个指着正在销毁控件的原生子窗。
    if (m_playback != nullptr) {
        m_playback->stopIfOwner(&m_playbackOwner);
        m_playback->detachVideoHost(m_video);
    }
}

void VideoPlayerWindow::buildUi()
{
    const Theme &theme = Theme::current();
    m_layout = new QVBoxLayout(this);
    auto *layout = m_layout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // 视频区：黑洞底（视频没上屏时这一块也是清楚的"这里放视频"）
    m_video = new QVideoWidget(this);
    m_video->setStyleSheet(QStringLiteral("background-color: #000000;"));
    layout->addWidget(m_video, 1);

    // 控件条：播放/暂停 | 时间 | 进度 | 音量 | 打开目录 | 全屏
    m_controlBar = new QWidget(this);
    m_controlBar->setObjectName(QStringLiteral("videoControlBar"));
    m_controlBar->setFixedHeight(kBarHeight);
    // 全屏时控件条浮在视频上面。视频画面由 `QVideoWindow`（原生子窗）承载，普通兄弟控件
    // 抬不到它上面，所以控件条也要有自己的原生句柄，raise() 才会真的把 SetWindowPos 落到系统层。
    m_controlBar->setAttribute(Qt::WA_NativeWindow, true);
    m_controlBar->setStyleSheet(QStringLiteral(
        "QWidget#videoControlBar { background-color: %1; border-top: 1px solid %2; }")
                                    .arg(theme.cardBackground.name(), theme.borderColor.name()));
    auto *bar = new QHBoxLayout(m_controlBar);
    bar->setContentsMargins(kBarPadding, kBarPadding, kBarPadding, kBarPadding);
    bar->setSpacing(kButtonGap);

    m_playButton = barButton(m_controlBar, QString::fromUtf8(session_icons::kPlayIcon),
                             QStringLiteral("播放/暂停"));
    connect(m_playButton, &QPushButton::clicked, this, [this]() {
        if (m_playback == nullptr) {
            return;
        }
        m_playback->toggle(&m_playbackOwner, m_path, m_path, media_playback::MediaKind::Video);
    });
    bar->addWidget(m_playButton);

    m_timeLabel = new QLabel(m_controlBar);
    m_timeLabel->setFixedWidth(110);
    m_timeLabel->setAlignment(Qt::AlignCenter);
    m_timeLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; border: none;"
                                             " background: transparent;")
                                   .arg(theme.textSecondary.name()));
    bar->addWidget(m_timeLabel);

    m_progress = new SeekSlider(m_controlBar);
    m_progress->setRange(0, 0);
    // **有读数那一档**（48 高）：轨道在这 48 里居中，读数气泡画在它上方那条留白里——
    // 于是"轨道居中"与"读数离轨道 ≥4px"同时成立（控件条跟着长到 68）。
    m_progress->setFixedHeight(seek_slider::kHeightWithReadout);
    // 悬停读数与时间标签同一份口径（只写"那一点对应的时间"，"/ 总长"是标签那一栏的事）
    m_progress->setTimeFormatter([](qint64 ms) { return formatMediaTime(ms); });
    // 拖动中只更新读数、**松手才定位**（这一条语义在 `SeekSlider` 里，与语音播放条一字不差）。
    // 判定与定位照旧收在 `seekTo` 里，探针也调它（同一条路）。
    connect(m_progress, &SeekSlider::previewed, this, [this](int value) {
        if (m_timeLabel != nullptr && m_playback != nullptr) {
            m_timeLabel->setText(QStringLiteral("%1 / %2")
                                     .arg(formatMediaTime(value),
                                          formatMediaTime(m_playback->duration())));
        }
    });
    connect(m_progress, &SeekSlider::seekRequested, this, [this](int value) { seekTo(value); });
    bar->addWidget(m_progress, 1);

    auto *volumeIcon = new QLabel(m_controlBar);
    volumeIcon->setFixedSize(kIconSize, kIconSize);
    const auto renderVolumeIcon = [volumeIcon](bool muted) {
        const QPixmap pixmap = renderVectorIcon(
            QString::fromUtf8(muted ? kVolumeMuteIcon : kVolumeIcon),
            Theme::color(ThemeColor::TextSecondary), kIconSize);
        volumeIcon->setPixmap(pixmap);
    };
    renderVolumeIcon(false);
    Theme::onThemeChanged(this, [this, renderVolumeIcon]() {
        renderVolumeIcon(m_volume != nullptr && m_volume->value() == 0);
        if (m_progress != nullptr) {
            // 进度那一颗自己按它的三个数重算；音量这颗不是可定位进度，样式表在这儿给它
            m_volume->setStyleSheet(volumeSliderStyleSheet());
        }
    });
    bar->addWidget(volumeIcon);

    m_volume = new QSlider(Qt::Horizontal, m_controlBar);
    m_volume->setRange(0, 100);
    m_volume->setValue(m_playback != nullptr ? int(qRound(m_playback->volume() * 100.0)) : 80);
    m_volume->setFixedWidth(kVolumeWidth);
    m_volume->setCursor(Qt::PointingHandCursor);
    m_volume->setStyleSheet(volumeSliderStyleSheet());
    m_volume->setToolTip(QStringLiteral("音量"));
    bar->addWidget(m_volume);

    // 音量**多少**要看得到（用户报过"没有数值显示"）：滑条**右边**一颗常驻小字（`80%`）。
    // 进度条那边是"悬停读数"，音量这边是"设定值"——设定值常驻更符合"我在设多少"。
    m_volumeLabel = new QLabel(m_controlBar);
    m_volumeLabel->setObjectName(QStringLiteral("videoVolumeLabel"));
    m_volumeLabel->setFixedWidth(kVolumeLabelWidth);
    m_volumeLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; border: none;"
                                               " background: transparent;")
                                    .arg(theme.textSecondary.name()));
    bar->addWidget(m_volumeLabel);

    const auto renderVolumeValue = [this](int value) {
        if (m_volumeLabel != nullptr) {
            m_volumeLabel->setText(QStringLiteral("%1%").arg(value));
        }
    };
    renderVolumeValue(m_volume->value());
    connect(m_volume, &QSlider::valueChanged, this, [this, renderVolumeIcon, renderVolumeValue](
                                                    int value) {
        if (m_playback != nullptr) {
            m_playback->setVolume(double(value) / 100.0);
        }
        renderVolumeIcon(value == 0);
        renderVolumeValue(value);
    });

    m_openFolderButton = barButton(m_controlBar, QString::fromUtf8(session_icons::kFolderIcon),
                                   QStringLiteral("打开所在目录"));
    connect(m_openFolderButton, &QPushButton::clicked, this, [this]() { openContainingFolder(); });
    bar->addWidget(m_openFolderButton);

    m_fullscreenButton = barButton(m_controlBar, QString::fromUtf8(kFullscreenIcon),
                                   QStringLiteral("全屏"));
    connect(m_fullscreenButton, &QPushButton::clicked, this, [this]() { toggleFullScreen(); });
    bar->addWidget(m_fullscreenButton);

    // 控件条右端**没有**"关闭"：系统标题栏已有 ✕，图片查看窗早就删过它自己那颗
    // （ImageViewerWindow.cpp 里那句"红色按钮既重复又抢眼"），这个窗此后与它一致。
    // 关窗仍是两条路：标题栏 ✕ 与 Esc（Esc 在全屏时先退全屏、再按一次关窗，见 keyPressEvent）。

    // 打不开/文件不在时的可见反馈（正常时为空、不占视线）
    m_statusLabel = new QLabel(m_controlBar);
    m_statusLabel->setStyleSheet(QStringLiteral("color: %1; font-size: 12px; border: none;"
                                               " background: transparent;")
                                     .arg(Theme::color(ThemeColor::StatusRed).name()));
    bar->addWidget(m_statusLabel);

    layout->addWidget(m_controlBar);

    // 全屏时的"无操作 / 离开控件条就收起"：鼠标事件只送到指针下的那个控件，不冒泡到父窗，
    // 所以本窗、视频区、控件条以及控件条上的每个子控件（按钮 / 进度 / 音量）都装同一个过滤器。
    installEventFilter(this);
    m_video->installEventFilter(this);
    m_video->setMouseTracking(true);
    m_controlBar->installEventFilter(this);
    m_controlBar->setMouseTracking(true);
    setMouseTracking(true);
    for (QWidget *child : m_controlBar->findChildren<QWidget *>()) {
        child->installEventFilter(this);
        child->setMouseTracking(true); // 不定着鼠标也要收到 MouseMove（否则全屏唤不出控件条）
    }

    m_controlsTimer = new QTimer(this);
    m_controlsTimer->setObjectName(QStringLiteral("videoControlsTimer"));
    m_controlsTimer->setSingleShot(true);
    m_controlsTimer->setInterval(2800);
    connect(m_controlsTimer, &QTimer::timeout, this, [this]() {
        if (!m_wantFullscreen || m_controlsHidden) {
            return;
        }
        // 正在拖进度/音量时不收：那正是"有操作"，收掉等于把用户手里的控件藏了
        if ((m_progress != nullptr && m_progress->isSliderDown())
            || (m_volume != nullptr && m_volume->isSliderDown())) {
            restartControlsTimer();
            return;
        }
        hideControls(false);
    });

    // 视频画面在 Windows 上由原生子窗呈现，MouseMove 未必送到 QVideoWidget（实测全屏收起后
    // 移动鼠标唤不出来）。收起期间轮询一下指针位置，动了就重新亮出来——只在隐藏时跑。
    m_cursorWatch = new QTimer(this);
    m_cursorWatch->setObjectName(QStringLiteral("videoCursorWatch"));
    m_cursorWatch->setInterval(100);
    connect(m_cursorWatch, &QTimer::timeout, this, [this]() {
        if (!m_controlsHidden || !m_wantFullscreen) {
            return;
        }
        const QPoint cursor = QCursor::pos();
        if (cursor != m_lastCursorPos) {
            m_lastCursorPos = cursor;
            if (QDateTime::currentMSecsSinceEpoch() >= m_showControlsAfterMs) {
                showControls();
            }
        }
    });
}

void VideoPlayerWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    Theme::registerThemeWindow(this);
    if (!m_frameAdjusted) {
        m_frameAdjusted = true;
        applyFrameSize(this, kWindowWidth, kWindowHeight);
        // 打开时居中在 owner 上（与图片查看窗同一口径）。owner 已经
        // 关掉/销毁时不做，交给系统默认摆放——播放窗仍按自己的生命周期继续开着。
        if (m_owner != nullptr) {
            QWidget *ownerWindow = m_owner->window();
            if (ownerWindow != nullptr && ownerWindow->isVisible()) {
                const QPoint center = ownerWindow->frameGeometry().center();
                move(center.x() - width() / 2, center.y() - height() / 2);
            }
        }
    }
}

void VideoPlayerWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        // 全屏时 Esc 退出全屏（不关窗）；否则关窗——与"看视频"的习惯一致
        if (isFullScreen() || m_wantFullscreen) {
            setFullScreen(false);
        } else {
            m_lastAction = QStringLiteral("close");
            close();
        }
        return;
    }
    showControls(); // 任何按键也算"有操作"（全屏时把控件条亮回来）
    QWidget::keyPressEvent(event);
}

void VideoPlayerWindow::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    // 系统把窗口从全屏改回来（F11、任务栏、Esc 之外的路径）时，把意图对齐回来
    if (event->type() == QEvent::WindowStateChange && m_wantFullscreen && !isFullScreen()) {
        m_wantFullscreen = false;
        m_fullscreenButton->setToolTip(QStringLiteral("全屏"));
        updateControlBarPlacement();
        showControls(); // 窗口态必须留着控件条
    }
}

void VideoPlayerWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_wantFullscreen) {
        updateControlBarPlacement(); // 浮层贴回底边
    }
}

void VideoPlayerWindow::setFullScreen(bool on)
{
    m_wantFullscreen = on;
    if (on) {
        showFullScreen();
        m_fullscreenButton->setToolTip(QStringLiteral("退出全屏"));
        // 先亮出来：刚进全屏时用户还要能看到"怎么退出"，随后无操作才收起
        updateControlBarPlacement();
        showControls();
    } else {
        showNormal();
        m_fullscreenButton->setToolTip(QStringLiteral("全屏"));
        updateControlBarPlacement();
        showControls();
    }
}

void VideoPlayerWindow::updateControlBarPlacement()
{
    if (m_layout == nullptr || m_controlBar == nullptr) {
        return;
    }
    if (m_wantFullscreen) {
        // 全屏：把控件条从布局里摘出来，浮在画面底边。视频区因此是整块屏幕，
        // 画面按比例居中（有黑边时上下对称），不会因为底部留出一行而整体偏上。
        if (m_layout->indexOf(m_controlBar) >= 0) {
            m_layout->removeWidget(m_controlBar);
        }
        m_controlBar->setGeometry(0, height() - kBarHeight, width(), kBarHeight);
        m_controlBar->raise();
    } else if (m_layout->indexOf(m_controlBar) < 0) {
        m_layout->addWidget(m_controlBar); // 窗口态：回到"底部一行"的版式
    }
}

void VideoPlayerWindow::toggleFullScreen()
{
    setFullScreen(!m_wantFullscreen);
}

void VideoPlayerWindow::showControls()
{
    if (m_controlBar == nullptr) {
        return;
    }
    if (m_controlsHidden) {
        m_controlBar->show();
        m_controlsHidden = false;
        if (m_video != nullptr) {
            m_video->unsetCursor();
        }
        if (m_cursorWatch != nullptr) {
            m_cursorWatch->stop();
        }
    }
    if (m_controlsTimer != nullptr) {
        if (m_wantFullscreen) {
            m_controlsTimer->start();
        } else {
            m_controlsTimer->stop();
        }
    }
}

void VideoPlayerWindow::hideControls(bool byLeavingBar)
{
    if (!m_wantFullscreen || m_controlsHidden || m_controlBar == nullptr) {
        return;
    }
    if ((m_progress != nullptr && m_progress->isSliderDown())
        || (m_volume != nullptr && m_volume->isSliderDown())) {
        return;
    }
    m_controlsTimer->stop();
    // 全屏时控件条本来就浮在画面上，收起只是把这一层拿掉；视频区一直是整屏
    m_controlBar->hide();
    m_controlsHidden = true;
    if (m_video != nullptr) {
        m_video->setCursor(Qt::BlankCursor); // 全屏看片时指针也别挡着
    }
    if (byLeavingBar) {
        // 从控件条移向画面：别让紧接着的 MouseMove 立刻把它亮回来（会闪一下）
        m_showControlsAfterMs = QDateTime::currentMSecsSinceEpoch() + 500;
    } else {
        m_showControlsAfterMs = 0;
    }
    if (m_cursorWatch != nullptr) {
        m_lastCursorPos = QCursor::pos(); // 以"收起那一刻"为基准，指针动了才算操作
        m_cursorWatch->start();
    }
}

void VideoPlayerWindow::restartControlsTimer()
{
    if (m_controlsTimer == nullptr || m_controlsHidden || !m_wantFullscreen) {
        return;
    }
    m_controlsTimer->start();
}

bool VideoPlayerWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (!m_wantFullscreen || m_controlBar == nullptr) {
        return QWidget::eventFilter(watched, event);
    }
    switch (event->type()) {
    case QEvent::MouseMove: {
        if (m_controlsHidden) {
            // 刚因"离开控件条"收起时留 500ms 宽限，避免鼠标划过画面又把面板闪出来
            if (QDateTime::currentMSecsSinceEpoch() >= m_showControlsAfterMs) {
                showControls();
            }
        } else {
            restartControlsTimer();
        }
        break;
    }
    case QEvent::Enter: {
        // 只重新计时、不靠 Enter 亮出来：控件条收起/亮出会改变布局，指针可能"被动"
        // 落到另一个控件上并触发 Enter——那不是用户的操作，不能把它当成"要亮出来"。
        if (!m_controlsHidden) {
            restartControlsTimer();
        }
        break;
    }
    case QEvent::Leave: {
        if (m_controlsHidden) {
            break;
        }
        const QPoint inWindow = mapFromGlobal(QCursor::pos());
        if (!rect().contains(inWindow)) {
            // 指针离开整扇窗（副屏、别的窗口）——没有理由继续占着控件条
            hideControls(false);
            break;
        }
        QWidget *widget = qobject_cast<QWidget *>(watched);
        const bool fromBar =
            widget != nullptr && (widget == m_controlBar || m_controlBar->isAncestorOf(widget));
        const QPoint inBar = m_controlBar->mapFromGlobal(QCursor::pos());
        if (fromBar && !m_controlBar->rect().contains(inBar)) {
            hideControls(true); // 鼠标移出了控件条区域
        } else {
            // 在视频区里移动 / 控件条内部换控件：都算"还在操作"
            restartControlsTimer();
        }
        break;
    }
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void VideoPlayerWindow::closeEvent(QCloseEvent *event)
{
    // 手动关这一扇播放窗：停播 → 清 source → 摘掉画面宿主（决定票 07 第 4 条）。
    // 关时间线/板窗不会走到这里——它们只关自己，播放窗继续开着、继续放。
    if (m_playback != nullptr) {
        m_playback->stopIfOwner(&m_playbackOwner);
        m_playback->detachVideoHost(m_video);
    }
    QWidget::closeEvent(event);
}

void VideoPlayerWindow::updatePlayButton()
{
    if (m_playButton == nullptr) {
        return;
    }
    const bool playing = m_playback != nullptr && m_playback->isPlaying(m_path);
    setThemedIcon(m_playButton,
                  QString::fromUtf8(playing ? session_icons::kPauseIcon : session_icons::kPlayIcon),
                  ThemeColor::TextSecondary, kIconSize);
}

QString VideoPlayerWindow::timeText() const
{
    if (m_playback == nullptr || m_playback->currentId() != m_path) {
        return QStringLiteral("%1 / %2").arg(formatMediaTime(0), formatMediaTime(-1));
    }
    return QStringLiteral("%1 / %2")
        .arg(formatMediaTime(m_playback->position()), formatMediaTime(m_playback->duration()));
}

void VideoPlayerWindow::updateTimeLabel()
{
    if (m_timeLabel != nullptr) {
        m_timeLabel->setText(timeText());
    }
}

void VideoPlayerWindow::applyModelState()
{
    if (m_playback == nullptr) {
        return;
    }
    const bool current = m_playback->currentId() == m_path;
    const media_playback::MediaPlaybackModel model = m_playback->snapshot();

    updatePlayButton();

    // 只在用户没按着滑块时跟着走：按着的时候是用户在定位置，回调不该把滑块拽回去。
    if (m_progress != nullptr && !m_progress->isSliderDown()) {
        const QSignalBlocker blocker(m_progress);
        m_progress->setRange(0, int(qMax<qint64>(0, current ? model.duration : -1)));
        m_progress->setValue(int(current ? qBound<qint64>(0, model.position,
                                                          qMax<qint64>(0, model.duration))
                                        : 0));
    }
    updateTimeLabel();

    if (current && !model.error.isEmpty()) {
        m_statusLabel->setText(model.error);
    } else if (current && model.state != media_playback::MediaPlaybackState::NoMedia) {
        m_statusLabel->clear();
    }
}

void VideoPlayerWindow::seekTo(int positionMs)
{
    // 拖动进度的那一段：**同一个函数**服务用户拖动（`sliderMoved`）与探针
    // （探针直接调它——`sliderMoved` 是受保护的信号，外面发不出来）。
    if (m_playback == nullptr || m_playback->currentId() != m_path) {
        return;
    }
    m_playback->seek(m_path, qint64(positionMs));
    updateTimeLabel();
}

void VideoPlayerWindow::openContainingFolder()
{
    const QString target = m_path;
    m_lastAction = QStringLiteral("openFolder:%1").arg(target);
    if (m_suppressOpenFolder) {
        return; // 探针路径：走到这里就说明按钮接对了，别在桌面上弹出资源管理器
    }
    // "存在就选中它 / 目录还在就打开目录 / 都不在"这条判定只有一份（见 windows/file_reveal.h）
    switch (file_reveal::revealInExplorer(target)) {
    case file_reveal::RevealOutcome::Selected:
        break;
    case file_reveal::RevealOutcome::OpenedFolder: {
        const QString folder = QFileInfo(target).absolutePath();
        m_lastAction = QStringLiteral("openFolderMissing:%1").arg(folder);
        MessageBoxWindow::information(this, QStringLiteral("提示"),
                                      QStringLiteral("文件找不到了：%1").arg(folder));
        break;
    }
    case file_reveal::RevealOutcome::NothingFound:
        MessageBoxWindow::information(this, QStringLiteral("提示"),
                                      QStringLiteral("文件与所在目录都不在了"));
        break;
    }
}

void VideoPlayerWindow::debugClickPlayPause(int clicks)
{
    for (int i = 0; i < qAbs(clicks); ++i) {
        if (clicks > 0) {
            m_playButton->click();
        } else {
            // n<0 = 关窗：走**用户按 Esc 那条路**（控件条上那颗"关闭"已经删了，
            // 关窗只剩标题栏 ✕ 与 Esc 两条；探针走得到的那一条是 Esc）。
            QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(this, &escape);
        }
    }
}

void VideoPlayerWindow::debugToggleFullscreen()
{
    if (m_fullscreenButton != nullptr) {
        m_fullscreenButton->click();
    }
}

void VideoPlayerWindow::debugExerciseControls(const QString &file)
{
    // 控件条上那几样逐个**真的点一遍**（走各自的 `clicked` 槽，不另写一份动作），把每一步的
    // 结果写下来。判据是"点了之后状态真的变了"，不是"按钮存在"。
    m_suppressOpenFolder = true;
    // 窗口状态与播放状态都是**异步**生效的（`showFullScreen()` / `play()` 只发起请求），
    // 所以每一步之后要让事件循环跑一拍再读——同拍读回来的是上一步的值。
    const auto settle = [](int ms) {
        QEventLoop wait;
        QTimer::singleShot(ms, &wait, &QEventLoop::quit);
        wait.exec();
    };
    const auto playing = [this]() {
        return m_playback != nullptr && m_playback->isPlaying(m_path);
    };
    QStringList lines;
    lines << QStringLiteral("path=%1").arg(m_path);
    lines << QStringLiteral("exists=%1").arg(QFileInfo::exists(m_path) ? 1 : 0);

    // 等媒体加载完（离屏时解码器仍会加载元数据：时长与帧率都在这时可得）
    settle(1200);

    lines << QStringLiteral("durationMs=%1")
                 .arg(m_playback != nullptr ? m_playback->duration() : -1);
    lines << QStringLiteral("progressRange=%1..%2").arg(m_progress->minimum()).arg(m_progress->maximum());

    // 1. 播放/暂停：先确保在播，再点一次暂停、再点一次恢复
    if (!playing()) {
        m_playButton->click();
        QEventLoop wait;
        QTimer::singleShot(600, &wait, &QEventLoop::quit);
        wait.exec();
    }
    lines << QStringLiteral("afterPlay=playing:%1").arg(playing() ? 1 : 0);
    m_playButton->click();
    lines << QStringLiteral("afterPause=playing:%1").arg(playing() ? 1 : 0);
    m_playButton->click();
    lines << QStringLiteral("afterResume=playing:%1").arg(playing() ? 1 : 0);

    // 2a. 进度：**点一下轨道**（新能力：以前 QSlider 把点击当翻页，点了不跳）
    const int halfX = qMax(1, m_progress->width() / 2);
    const QString hoverText = m_progress->readoutTextForX(halfX);
    m_progress->debugClickAt(halfX);
    settle(400);
    lines << QStringLiteral("seekClickX=%1 seekClickTarget=%2 positionAfterClick=%3 hoverReadout=%4")
                 .arg(halfX)
                 .arg(m_progress->value())
                 .arg(m_playback != nullptr ? m_playback->position() : 0)
                 .arg(hoverText);
    // 悬停读数是**自绘在控件本体里**的（不是 QToolTip，那截不到图），所以这里把控件条抓一张：
    // "悬停真的看得到那一点的时间"这件事只有图说得清（`grab()` 会真的走一遍绘制）。
    const QString seekShot = file + QStringLiteral(".seek.png");
    lines << QStringLiteral("seekShot=%1 saved=%2")
                 .arg(seekShot)
                 .arg(m_controlBar->grab().save(seekShot) ? 1 : 0);

    // 2b. 进度：**拖到某处松手**（与点一下同一条控件、同一个信号）
    const int quarter = qMax(1, m_progress->maximum() / 4);
    m_progress->debugSeekToValue(quarter);
    settle(400);
    lines << QStringLiteral("seekDragTarget=%1 positionAfterDrag=%2")
                 .arg(quarter)
                 .arg(m_playback != nullptr ? m_playback->position() : 0);

    // 3. 音量：滑到 30 并回读（模型上的真实音量）+ 屏幕上那颗数值小字
    m_volume->setValue(30);
    lines << QStringLiteral("volumeSlider=%1 audioVolume=%2 volumeText=%3")
                 .arg(m_volume->value())
                 .arg(m_playback != nullptr ? m_playback->volume() : 0.0, 0, 'f', 2)
                 .arg(m_volumeLabel != nullptr ? m_volumeLabel->text() : QString());

    // 4. 打开所在目录（不真的拉起资源管理器，但走的是同一个槽）
    m_openFolderButton->click();
    lines << QStringLiteral("openFolderAction=%1").arg(m_lastAction);

    // 5. 全屏：点一次进、点一次出（`settle` 的必要性见上面那段说明）
    m_fullscreenButton->click();
    settle(250);
    lines << QStringLiteral("afterFullscreen=%1").arg(isFullScreen() ? 1 : 0);
    m_fullscreenButton->click();
    settle(250);
    lines << QStringLiteral("afterFullscreenOff=%1").arg(isFullScreen() ? 1 : 0);

    // 6. 关窗：控件条上没有"关闭"了（系统标题栏已有 ✕），探针走**用户按 Esc 那条路**
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(this, &escape);
    lines << QStringLiteral("afterEsc=visible:%1 action=%2")
                 .arg(isVisible() ? 1 : 0)
                 .arg(m_lastAction);

    QFile out(file);
    if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.write("\n");
    }
    QApplication::quit();
}

void VideoPlayerWindow::dumpGeometry(const QString &file)
{
    QFile out(file);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return;
    }
    grab().save(file + QStringLiteral(".png"));
    QTextStream stream(&out);
    stream << "window=" << width() << "x" << height() << " dpr=" << devicePixelRatioF() << "\n";
    const auto report = [&](const char *name, const QWidget *widget) {
        if (widget == nullptr) {
            return;
        }
        const QPoint pos = widget->mapTo(this, QPoint(0, 0));
        stream << name << "=" << pos.x() << "," << pos.y() << " " << widget->width() << "x"
               << widget->height() << "\n";
    };
    report("video", m_video);
    report("controlBar", m_controlBar);
    // 控件条上那几样（规格第 17 条）：播放/暂停、可定位的进度、音量、全屏、打开所在目录。
    // **没有"关闭"**：系统标题栏已有 ✕（与图片查看窗同一条）。
    report("playButton", m_playButton);
    report("progress", m_progress);
    report("volume", m_volume);
    report("volumeLabel", m_volumeLabel);
    report("fullscreenButton", m_fullscreenButton);
    report("openFolderButton", m_openFolderButton);
    report("timeLabel", m_timeLabel);
    stream << "durationMs=" << (m_playback != nullptr ? m_playback->duration() : -1)
           << " time=" << timeText()
           << " playing="
           << (m_playback != nullptr && m_playback->isPlaying(m_path) ? 1 : 0)
           << " volume=" << m_volume->value()
           << " volumeText=" << (m_volumeLabel != nullptr ? m_volumeLabel->text() : QString())
           << " fullscreen=" << (isFullScreen() ? 1 : 0)
           << " controlBarVisible=" << (m_controlBar != nullptr && !m_controlsHidden ? 1 : 0)
           << "\n";
    stream << "status=" << m_statusLabel->text() << "\n";
    stream.flush();
    out.close();
}

} // namespace jiwei
