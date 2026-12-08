#include "windows/BoardVideoOverlay.h"

#include "controls/MenuPanel.h"
#include "controls/SeekSlider.h"
#include "controls/SessionIcons.h"
#include "controls/VectorIcon.h"
#include "durationtext.h"
#include "theme/Theme.h"
#include "windows/BoardView.h"

#include <QApplication>
#include <QEnterEvent>
#include <QEvent>
#include <QCursor>
#include <QAction>
#include <QSignalBlocker>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QRegion>
#include <QScreen>
#include <QTimer>
#include <QToolButton>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
#include <QWidget>

#include <functional>

namespace jiwei
{
namespace
{

/// 播放时间按「等宽数字槽」逐字画。
///
/// 两个前提缺一不可：
/// 1. 字体必须是**确定的**（在 `paint` 里显式取场景字体，别继承上一个 item 留下的
///    font）：卡片的字体与场景字体同字号、不同 family 时，斜杠/空格的步进会差半像素，
///    整串字就跟着卡片自刷新（110 ms 一拍）一起左右抽；
/// 2. 数字占固定槽宽（取最宽数字、向上取整），且**不按自身宽度居中**——否则秒数一变，
///    正在跳的那一位会在槽里挪半像素，看着仍是抖。
/// 原生控制条（覆盖在 QVideoWidget 底部）：一条简洁的深色条——播放/暂停、
/// 细进度、时间、更多菜单。音量与全屏收进“更多”，小卡片上也不会挤。
class BoardVideoControlsWidget : public QWidget
{
public:
    explicit BoardVideoControlsWidget(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("boardVideoControls"));
        setAttribute(Qt::WA_NativeWindow, true);
        setMouseTracking(true);
        setAutoFillBackground(false);
        setStyleSheet(QStringLiteral(
            "QWidget#boardVideoControls { background-color: #111827; }"
            "QToolButton { background: transparent; border: none; color: #F9FAFB;"
            "  font-size: 15px; padding: 0; }"
            "QToolButton:hover { background: rgba(255,255,255,28); border-radius: 4px; }"
            "QLabel { color: #F9FAFB; background: transparent; border: none; font-size: 10px; }"));

        auto *bar = new QHBoxLayout(this);
        bar->setContentsMargins(4, 1, 4, 1);
        bar->setSpacing(4);

        m_play = new QToolButton(this);
        m_play->setFixedSize(22, 22);
        m_play->setCursor(Qt::PointingHandCursor);
        m_play->setIconSize(QSize(14, 14));
        bar->addWidget(m_play);

        m_seek = new SeekSlider(this);
        m_seek->setFixedHeight(seek_slider::kCompactHeight);
        m_seek->setStyleSheet(seek_slider::styleSheet());
        m_seek->setRange(0, 0);
        m_seek->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_seek->setTimeFormatter([](qint64 ms) { return formatMediaTime(ms); });
        bar->addWidget(m_seek, 1);

        m_time = new QLabel(this);
        m_time->setFixedWidth(68);
        m_time->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        bar->addWidget(m_time);

        m_menu = new QToolButton(this);
        m_menu->setFixedSize(22, 22);
        m_menu->setCursor(Qt::PointingHandCursor);
        m_menu->setText(QStringLiteral("⋯"));
        m_menu->setToolTip(QStringLiteral("更多"));
        bar->addWidget(m_menu);

        connect(m_play, &QToolButton::clicked, this, [this]() {
            if (onToggle) {
                onToggle();
            }
        });
        connect(m_menu, &QToolButton::clicked, this, [this]() {
            if (onMenu) {
                onMenu();
            }
        });
        connect(m_seek, &SeekSlider::seekRequested, this, [this](int value) {
            if (onSeek) {
                onSeek(value);
            }
        });
        connect(m_seek, &SeekSlider::previewed, this, [this](int value) {
            if (!onHoverReadout) {
                return;
            }
            if (value < 0) {
                onHoverReadout(-1, 0);
                return;
            }
            onHoverReadout(value, mapFromGlobal(QCursor::pos()).x());
        });
        setState(0, -1, false);
    }

    void setState(qint64 position, qint64 duration, bool playing)
    {
        const qint64 safePosition = qMax<qint64>(0, position);
        const bool playingChanged = m_playing != playing;
        m_playing = playing;
        m_duration = duration;
        if (playingChanged) {
            setThemedIcon(m_play,
                          QString::fromUtf8(playing ? session_icons::kPauseIcon
                                                    : session_icons::kPlayIcon),
                          ThemeColor::None, 14, QColor(Qt::white));
            m_play->setToolTip(playing ? QStringLiteral("暂停") : QStringLiteral("播放"));
        }
        m_time->setText(media_playback::positionText(safePosition, duration));
        if (!m_seek->isSliderDown()) {
            const QSignalBlocker blocker(m_seek);
            m_seek->setRange(0, int(qMax<qint64>(0, duration)));
            m_seek->setValue(int(qBound<qint64>(0, safePosition, qMax<qint64>(0, duration))));
        }
    }

    void setMuted(bool muted) { m_muted = muted; Q_UNUSED(m_muted); }

    void debugSetHoverValue(qint64 value)
    {
        if (!onHoverReadout) {
            return;
        }
        if (value < 0 || m_duration <= 0 || m_seek->width() <= 0) {
            onHoverReadout(-1, 0);
            return;
        }
        const int x = m_seek->geometry().left()
            + int(qBound<qreal>(0.0, qreal(value) / qreal(m_duration), 1.0) * m_seek->width());
        onHoverReadout(value, x);
    }

    std::function<void()> onToggle;
    std::function<void()> onVolume;
    std::function<void()> onFullscreen;
    std::function<void()> onMenu;
    std::function<void(qint64)> onSeek;
    std::function<void(qint64, int)> onHoverReadout;
    std::function<void()> onHoverEnter;
    std::function<void()> onHoverLeave;

protected:
    void enterEvent(QEnterEvent *event) override
    {
        if (onHoverEnter) {
            onHoverEnter();
        }
        QWidget::enterEvent(event);
    }
    void leaveEvent(QEvent *event) override
    {
        if (onHoverLeave) {
            onHoverLeave();
        }
        QWidget::leaveEvent(event);
    }

private:
    QToolButton *m_play = nullptr;
    SeekSlider *m_seek = nullptr;
    QLabel *m_time = nullptr;
    QToolButton *m_menu = nullptr;
    bool m_playing = false;
    bool m_muted = false;
    qint64 m_duration = -1;
};

/// 原生视频的四角**抗锯齿遮罩**：用一层透明的顶层工具窗，把媒体矩形四角
/// 填成卡片底色、中间挖一个圆角透明洞。原生 QVideoWidget 自己的窗口区域只能
/// 硬裁，这层顶层窗负责把台阶盖掉。
class BoardVideoFrameWidget : public QWidget
{
public:
    explicit BoardVideoFrameWidget(QWidget *parent)
        : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint
                             | Qt::WindowDoesNotAcceptFocus)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAutoFillBackground(false);
    }

    void setFrameRadius(int radius)
    {
        if (m_radius == radius) {
            return;
        }
        m_radius = radius;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF holeRect = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.fillRect(rect(), Theme::color(ThemeColor::CardBackground));

        QPainterPath hole;
        hole.addRoundedRect(holeRect, m_radius, m_radius);
        painter.setCompositionMode(QPainter::CompositionMode_Clear);
        painter.fillPath(hole, Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setPen(QPen(Theme::color(ThemeColor::BorderColor), 1.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(holeRect, m_radius, m_radius);
    }

private:
    int m_radius = 8;
};

/// 进度 hover/拖动读数：不依赖视频底色，也不依赖 QSS 的半透明背景。
/// 自己画一块不透明深色圆角底 + 1px 浅色描边 + 白字，白视频/黑视频上都读得清。
class BoardVideoReadoutWidget : public QWidget
{
public:
    BoardVideoReadoutWidget()
        : QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint
                              | Qt::WindowDoesNotAcceptFocus)
    {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        QFont f = font();
        f.setPixelSize(12);
        setFont(f);
    }

    void setText(const QString &text)
    {
        m_text = text;
        const QFontMetrics metrics(font());
        resize(metrics.horizontalAdvance(text) + 18, metrics.height() + 8);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const QRectF panel = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(QColor(255, 255, 255, 90), 1.0));
        painter.setBrush(QColor(17, 24, 39)); // 不透明深色底：任何视频上都够对比
        painter.drawRoundedRect(panel, 5.0, 5.0);
        painter.setPen(QColor(249, 250, 251));
        painter.drawText(rect(), Qt::AlignCenter, m_text);
    }

private:
    QString m_text;
};

} // namespace

BoardVideoOverlay::BoardVideoOverlay(BoardView *view,
                                     media_playback::MediaPlayback *playback,
                                     media_playback::MediaPlaybackOwner *owner, QObject *parent)
    : QObject(parent)
    , m_view(view)
    , m_playback(playback)
    , m_owner(owner)
{
    if (m_playback != nullptr) {
        connect(m_playback, &media_playback::MediaPlayback::changed, this,
                [this]() { applyModelState(); });
    }
    // 四角遮罩是顶层工具窗：板窗移动/缩放/最小化时它不会自己跟过去，要在这里补。
    if (m_view != nullptr && m_view->window() != nullptr) {
        m_windowActive = m_view->window()->isActiveWindow();
        m_view->window()->installEventFilter(this);
    }
}

BoardVideoOverlay::~BoardVideoOverlay()
{
    releaseResources();
}

void BoardVideoOverlay::buildItems()
{
    if (m_view == nullptr || m_view->scene() == nullptr || m_host != nullptr) {
        return;
    }
    // 原生画面出口：与时间线视频窗同一个 QVideoWidget（RHI/D3D11 直采纹理），
    // 不再经过 `QGraphicsVideoItem` 的逐帧 CPU 回读。
    m_host = new QVideoWidget(m_view->viewport());
    m_host->setObjectName(QStringLiteral("boardVideoHost"));
    m_host->setAspectRatioMode(Qt::KeepAspectRatio);
    m_host->setStyleSheet(QStringLiteral("background-color: #000000;"));
    m_host->setMouseTracking(true);
    m_host->installEventFilter(this);
    m_host->hide();
    m_frame = new BoardVideoFrameWidget(m_view->window());
    m_frame->hide();
    if (QVideoSink *sink = m_host->videoSink()) {
        connect(sink, &QVideoSink::videoFrameChanged, this,
                [this](const QVideoFrame &frame) {
                    if (frame.isValid()) {
                        // 复用同一个 shared_ptr：每帧 make_shared 会给 30–60fps 的播放
                        // 每秒再加几十次堆分配。
                        if (m_latestFrame == nullptr) {
                            m_latestFrame = std::make_shared<QVideoFrame>();
                        }
                        *m_latestFrame = frame;
                    }
                });
    }

    auto *controls = new BoardVideoControlsWidget(m_view->viewport());
    controls->onToggle = [this]() { toggleCurrent(); };
    controls->onSeek = [this](qint64 value) {
        if (m_playback != nullptr && active()) {
            m_playback->seek(m_playback->currentId(), value);
        }
    };
    controls->onVolume = [this]() {
        if (m_playback == nullptr) {
            return;
        }
        const double current = m_playback->volume();
        if (current > 0.001) {
            m_lastVolume = current;
            m_playback->setVolume(0.0);
        } else {
            m_playback->setVolume(m_lastVolume > 0.001 ? m_lastVolume : 0.8);
        }
        applyModelState();
    };
    controls->onFullscreen = [this]() {
        if (m_fullscreenHandler && !m_cardId.isEmpty()) {
            m_fullscreenHandler(m_cardId);
        }
    };
    controls->onMenu = [this]() {
        MenuPanel menu(m_view, 12);
        const bool muted = m_playback != nullptr && m_playback->volume() <= 0.001;
        QAction *mute = menu.addAction(muted ? QStringLiteral("取消静音") : QStringLiteral("静音"));
        QAction *full = menu.addAction(QStringLiteral("在独立窗口打开"));
        menu.addSeparator();
        QAction *close = menu.addAction(QStringLiteral("关闭播放"));
        QAction *chosen = menu.exec(QCursor::pos());
        if (chosen == mute && m_playback != nullptr) {
            if (muted) {
                m_playback->setVolume(m_lastVolume > 0.001 ? m_lastVolume : 0.8);
            } else {
                m_lastVolume = m_playback->volume();
                m_playback->setVolume(0.0);
            }
            applyModelState();
        } else if (chosen == close) {
            stop();
        } else if (chosen == full && m_fullscreenHandler && !m_cardId.isEmpty()) {
            m_fullscreenHandler(m_cardId);
        }
    };
    controls->onHoverReadout = [this](qint64 positionMs, int xInControls) {
        if (positionMs < 0) {
            hideReadout();
        } else {
            showReadout(positionMs, xInControls);
        }
    };
    controls->onHoverEnter = [this]() {
        m_hoverInside = true;
        m_controlsHidden = false;
        // 可见性统一由 placement 落；这里只改意图，别先 setVisible 到旧几何。
        // 暂停时控制条跟着鼠标进出，不做“几秒后自己收起”——用户可能正停在画面上看。
        if (m_hideTimer != nullptr) {
            if (active() && m_lastPlaying) {
                m_hideTimer->start();
            } else {
                m_hideTimer->stop();
            }
        }
        updateGeometry();
    };
    controls->onHoverLeave = [this]() {
        // 从控制条移到原生画面：不是离开播放器，别把控制条收掉。
        if (m_host != nullptr && m_view != nullptr) {
            const QPoint at = m_view->viewport()->mapFromGlobal(QCursor::pos());
            if (m_host->geometry().contains(at)) {
                return;
            }
        }
        m_hoverInside = false;
        hideReadout();
        if (m_hideTimer != nullptr) {
            m_hideTimer->stop();
        }
        m_controlsHidden = true;
        updateGeometry();
    };
    m_controls = controls;
    m_controls->hide();
    // 新控件没有上一份 placement；第一拍按实际矩形完整落一次。
    m_placementValid = false;
    m_placement = Placement{};

    m_hideTimer = new QTimer(this);
    m_hideTimer->setSingleShot(true);
    m_hideTimer->setInterval(2600);
    connect(m_hideTimer, &QTimer::timeout, this, [this]() {
        // 播放中、鼠标仍停在画面上：静了几秒就把控制条收掉，别一直盖着视频。
        // 暂停时这条定时器本来就被停掉（见 `applyModelState`）。
        if (!active() || !m_lastPlaying || m_controls == nullptr) {
            return;
        }
        m_controlsHidden = true;
        hideReadout();
        updateGeometry();
    });
}

void BoardVideoOverlay::clearVideoFrame()
{
    if (m_host == nullptr) {
        return;
    }
    // 停播后 host 还留着复用；清掉 sink 的最后一帧，别让一个隐藏的原生子窗
    // 继续攥着整帧/纹理。
    if (QVideoSink *sink = m_host->videoSink()) {
        sink->setVideoFrame(QVideoFrame());
    }
}

void BoardVideoOverlay::releaseResources()
{
    if (m_view != nullptr && m_view->window() != nullptr) {
        m_view->window()->removeEventFilter(this);
    }
    // 先留 poster（若还在播），再摘画面出口；顺序与 `stop()` 一致。
    captureLastFrame();
    if (m_playback != nullptr && m_host != nullptr) {
        m_playback->detachVideoHost(m_host);
    }
    if (m_host != nullptr) {
        m_host->hide();
        m_host->removeEventFilter(this);
        delete m_host;
        m_host = nullptr;
    }
    if (m_frame != nullptr) {
        m_frame->hide();
        delete m_frame;
        m_frame = nullptr;
    }
    if (m_controls != nullptr) {
        m_controls->hide();
        delete m_controls;
        m_controls = nullptr;
    }
    if (m_readout != nullptr) {
        m_readout->hide();
        delete m_readout;
        m_readout = nullptr;
    }
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop();
        delete m_hideTimer;
        m_hideTimer = nullptr;
    }
    m_latestFrame.reset();
    m_frameCaptured = true; // 没有再播了：不要再从已清掉的 sink 里抓 poster
    m_hostVisible = false;
    m_hoverInside = false;
    m_controlsHidden = true;
    m_pictureSuspended = false;
    m_cardHidden = false;
    m_lastPlaying = false;
    m_placementValid = false;
    m_placement = Placement{};
}

void BoardVideoOverlay::setPictureSuspended(bool suspended)
{
    if (m_pictureSuspended == suspended) {
        return;
    }
    m_pictureSuspended = suspended;
    if (!suspended) {
        // 手势结束：模型没变也照当前快照贴回；几何由板窗随后再喂一次。
        if (belongsToThisBoard()) {
            applyModelState();
        } else {
            updateGeometry();
        }
        return;
    }
    // 手势中：只收画面，不动播放模型（声音继续）。隐藏也走 placement 的差集，
    // 不在这里逐控件 hide。
    hideReadout();
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop();
    }
    m_hoverInside = false;
    m_controlsHidden = true;
    applyPlacement(Placement{});
}

void BoardVideoOverlay::toggleCard(const QString &cardId, const QString &path,
                                   qint64 durationHintMs)
{
    if (m_playback == nullptr || path.isEmpty()) {
        return;
    }
    // 换到另一张卡之前，先把**当前这张**停在的画面交出去；新卡接管同一个播放器后，
    // 旧卡的 sink 就会跟着换源，晚一步就只剩抽帧缩略图了。
    // 板窗的正常路径会先 `setCardGeometry(新卡)` 再进这里，所以真正可靠的换卡捕获在
    // `BoardMediaRuntime::playVideo()`；这里只兜住“直接调 overlay”的调用。
    const bool switching = !m_cardId.isEmpty() && m_cardId != cardId;
    const bool newSource = m_path != path;
    if (switching) {
        captureLastFrame();
    }
    m_cardId = cardId;
    m_path = path;
    m_pictureSuspended = false;
    m_cardHidden = false;
    if (switching || newSource) {
        // 旧源最后一帧已经交给卡片；item 自己的 sink 也要放掉，否则换源失败时
        // 它会一直把旧视频的整帧（甚至硬件表面）攥在手里。
        clearVideoFrame();
        m_latestFrame.reset();
    }
    m_frameCaptured = false;
    // 起播这一下鼠标就在卡上（点的是卡上的播放钮）：先把控制条亮出来，
    // 之后播放中静置几秒再收、移出立即收。
    m_hoverInside = true;
    m_controlsHidden = false;
    buildItems();
    if (m_host == nullptr) {
        return;
    }
    m_playback->attachVideoHost(m_host);
    updateGeometry();
    m_playback->toggle(m_owner, path, path, media_playback::MediaKind::Video, durationHintMs);
    applyModelState();
}

void BoardVideoOverlay::toggleCurrent()
{
    if (m_playback == nullptr || !active()) {
        return;
    }
    const QString path = m_playback->currentId();
    m_playback->toggle(m_owner, path, path, media_playback::MediaKind::Video,
                       m_playback->duration());
    applyModelState();
}

void BoardVideoOverlay::stop()
{
    captureLastFrame();
    if (m_playback != nullptr) {
        m_playback->stopIfOwner(m_owner);
    }
    if (m_host != nullptr) {
        if (m_playback != nullptr) {
            m_playback->detachVideoHost(m_host);
        }
        clearVideoFrame();
    }
    hideReadout();
    m_hoverInside = false;
    m_controlsHidden = true;
    m_pictureSuspended = false;
    m_cardHidden = false;
    applyPlacement(Placement{});
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop();
    }
    m_latestFrame.reset();
}

void BoardVideoOverlay::captureLastFrame()
{
    if (m_host == nullptr || m_cardId.isEmpty() || m_frameCaptured) {
        return;
    }
    // 先读 sink；切源的一瞬间它可能已经空了，就回落到最近解码到的那一帧。
    QVideoFrame frame = m_host->videoSink() != nullptr ? m_host->videoSink()->videoFrame()
                                                       : QVideoFrame();
    if (!frame.isValid() && m_latestFrame != nullptr) {
        frame = *m_latestFrame;
    }
    if (!frame.isValid()) {
        return;
    }
    QImage image = frame.toImage();
    if (image.isNull()) {
        return;
    }
    // 卡面只需要一张几百像素宽的 poster；1080p 原帧由卡片那边再按卡宽缩。
    if (image.width() > 560) {
        image = image.scaled(560, 10000, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    m_frameCaptured = true;
    emit lastFrameCaptured(m_cardId, image, qMax<qint64>(0, m_lastPositionMs));
}

void BoardVideoOverlay::setCardGeometry(const QString &cardId, const QRectF &mediaSceneRect,
                                        bool topmost)
{
    m_cardId = cardId;
    m_mediaSceneRect = mediaSceneRect;
    m_topmost = topmost;
    // 这张卡重新出现在筛选结果里：清掉 hideCardPicture 的闸，再贴回宿主。
    m_cardHidden = false;
    // 筛选隐藏只收 placement（`hideCardPicture`），但同类路径仍可能把出口摘掉：停播后重建、
    // 播放器被别的窗口接手再回到这张卡。这里只补"仍在播 / 暂停中、但宿主为空"这一档；
    // 已经挂着的不会重复 `setVideoOutput`（位置 tick 不经过这里，另由 `m_geometryDirty` 挡住）。
    if (m_playback != nullptr && m_host != nullptr && belongsToThisBoard()
        && m_playback->videoHost() != m_host) {
        m_playback->attachVideoHost(m_host);
    }
    updateGeometry();
}

void BoardVideoOverlay::hideCardPicture()
{
    // 搜索 / 类型筛选只是把卡从画面上藏起来，播放模型还在走：保留 m_cardId / m_path /
    // 宿主附着与 sink 里的最后一帧，只把原生宿主、遮罩与控制条从 placement 上收掉。
    // 卡回来时 `setCardGeometry()` + `updateGeometry()` 会把同一块宿主重新摆回去。
    if (m_host == nullptr) {
        return;
    }
    m_cardHidden = true;
    hideReadout();
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop();
    }
    m_hoverInside = false;
    m_controlsHidden = true;
    applyPlacement(Placement{});
}

void BoardVideoOverlay::clearCard()
{
    captureLastFrame();
    m_cardId.clear();
    m_mediaSceneRect = QRectF();
    if (m_host != nullptr) {
        if (m_playback != nullptr) {
            m_playback->detachVideoHost(m_host);
        }
        clearVideoFrame();
    }
    hideReadout();
    m_hoverInside = false;
    m_controlsHidden = true;
    m_pictureSuspended = false;
    m_cardHidden = false;
    applyPlacement(Placement{});
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop();
    }
    m_latestFrame.reset();
}

bool BoardVideoOverlay::belongsToThisBoard() const
{
    if (m_playback == nullptr || m_owner == nullptr || m_path.isEmpty()
        || m_cardId.isEmpty()) {
        return false;
    }
    const media_playback::MediaPlaybackModel model = m_playback->snapshot();
    return m_playback->owner() == m_owner && model.kind == media_playback::MediaKind::Video
        && !model.currentId.isEmpty() && model.currentId == m_path
        && model.state != media_playback::MediaPlaybackState::NoMedia
        && model.state != media_playback::MediaPlaybackState::Stopped;
}

bool BoardVideoOverlay::active() const
{
    return belongsToThisBoard();
}

QString BoardVideoOverlay::activePath() const
{
    return belongsToThisBoard() ? m_playback->currentId() : QString();
}

QString BoardVideoOverlay::activeCardId() const
{
    return belongsToThisBoard() ? m_cardId : QString();
}

bool BoardVideoOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (m_view != nullptr && watched == m_view->window()) {
        switch (event->type()) {
        case QEvent::Move:
        case QEvent::Resize:
            updateGeometry();
            break;
        case QEvent::Show:
            m_windowActive = m_view->window()->isActiveWindow();
            updateGeometry();
            break;
        case QEvent::WindowActivate:
            m_windowActive = true;
            updateGeometry();
            break;
        case QEvent::Hide:
            m_windowActive = false;
            hideReadout();
            updateGeometry();
            break;
        case QEvent::WindowStateChange:
            if (m_view->window()->isMinimized() || !m_view->window()->isVisible()) {
                m_windowActive = false;
                hideReadout();
            } else {
                m_windowActive = m_view->window()->isActiveWindow();
            }
            // 最小化/恢复都走同一份 placement：它自己判窗口可不可用。
            updateGeometry();
            break;
        case QEvent::WindowDeactivate:
            // 顶层遮罩会浮在别的程序上：失活先收遮罩；host 是板窗子控件，留在窗里。
            m_windowActive = false;
            hideReadout();
            updateGeometry();
            break;
        default:
            break;
        }
    }
    if (watched == m_host && m_host != nullptr) {
        switch (event->type()) {
        case QEvent::Enter:
        case QEvent::MouseMove:
            m_hoverInside = true;
            if (!belongsToThisBoard()) {
                break;
            }
            if (m_controlsHidden) {
                m_controlsHidden = false;
                updateGeometry();
            }
            if (m_hideTimer != nullptr && m_lastPlaying) {
                m_hideTimer->start();
            }
            break;
        case QEvent::Leave: {
            // 从画面移到控制条：这是要操作控件，不是离开播放器。控制条自己是场景 item，
            // 若这时先把整条收掉，鼠标落下去时它已经没了。
            if (m_view != nullptr && m_controls != nullptr && m_controls->isVisible()) {
                const QPoint at = m_view->viewport()->mapFromGlobal(QCursor::pos());
                if (m_controls->geometry().contains(at)) {
                    break;
                }
            }
            m_hoverInside = false;
            hideReadout();
            if (m_hideTimer != nullptr) {
                m_hideTimer->stop();
            }
            m_controlsHidden = true;
            updateGeometry();
            break;
        }
        case QEvent::MouseButtonPress:
            // 原生画面接不到场景 item 的鼠标路径：点画面播放/暂停，接手这里。
            if (active()) {
                toggleCurrent();
                return true;
            }
            break;
        case QEvent::MouseButtonDblClick:
            // 与卡片原来的双击同一条：视频双击 = 打开来源（独立视频窗）。
            if (active() && m_fullscreenHandler && !m_cardId.isEmpty()) {
                m_fullscreenHandler(m_cardId);
                return true;
            }
            break;
        case QEvent::ContextMenu: {
            // 画面盖住了卡片的右键菜单：这里至少保留播放器自己那两项。
            MenuPanel menu(m_view, 12);
            QAction *close = menu.addAction(QStringLiteral("关闭播放"));
            QAction *full = menu.addAction(QStringLiteral("在独立窗口打开"));
            QAction *chosen = menu.exec(QCursor::pos());
            if (chosen == close) {
                stop();
            } else if (chosen == full && m_fullscreenHandler && !m_cardId.isEmpty()) {
                m_fullscreenHandler(m_cardId);
            }
            return true;
        }
        case QEvent::Resize:
            updateGeometry();
            break;
        default:
            break;
        }
    }
    return QObject::eventFilter(watched, event);
}

void BoardVideoOverlay::applyModelState()
{
    if (m_host == nullptr || m_controls == nullptr) {
        return;
    }
    // 板窗隐藏/最小化时播放模型仍会按位置推进；这里不追 UI，回到前台由板窗补一拍。
    const QWidget *window = m_view != nullptr ? m_view->window() : nullptr;
    if (window != nullptr && (!window->isVisible() || window->isMinimized())) {
        return;
    }
    const bool current = belongsToThisBoard();
    if (!current) {
        // 别的窗口起播 / 自然放完 / 切去语音：在画面出口收起来之前留下最后那一帧。
        captureLastFrame();
        if (m_playback != nullptr) {
            m_playback->detachVideoHost(m_host);
        }
        clearVideoFrame();
        m_frameCaptured = true;
        m_hoverInside = false;
        m_controlsHidden = true;
        m_pictureSuspended = false;
        m_cardHidden = false;
        applyPlacement(Placement{});
        hideReadout();
        if (m_hideTimer != nullptr) {
            m_hideTimer->stop();
        }
        return;
    }

    const media_playback::MediaPlaybackModel model = m_playback->snapshot();
    m_lastPositionMs = qMax<qint64>(0, model.position);
    const bool playing = model.state == media_playback::MediaPlaybackState::Playing;
    // 手势中只记状态，不 show、不重绘；停手后板窗会再走一次本函数把画面贴回。
    if (m_pictureSuspended) {
        m_lastPlaying = playing;
        return;
    }
    m_frameCaptured = false;
    auto *controls = static_cast<BoardVideoControlsWidget *>(m_controls);
    controls->setState(model.position, model.duration, playing);
    controls->setMuted(m_playback->volume() <= 0.001);
    if (playing) {
        if (!m_lastPlaying) {
            // 起播（或从暂停继续）：鼠标在画面上就亮控制条，并开始“播放中静置几秒收起”。
            if (m_hoverInside) {
                m_controlsHidden = false;
                if (m_hideTimer != nullptr) {
                    m_hideTimer->start();
                }
            } else {
                m_controlsHidden = true;
            }
        }
    } else {
        // 暂停：不再按时间收起；鼠标还在画面上就保持可见，移出由 hoverLeave 收。
        if (m_hideTimer != nullptr) {
            m_hideTimer->stop();
        }
        if (m_hoverInside) {
            m_controlsHidden = false;
        }
    }
    updateGeometry();
    m_lastPlaying = playing;
}

BoardVideoOverlay::Placement BoardVideoOverlay::computePlacement() const
{
    Placement placement;
    if (m_host == nullptr || m_controls == nullptr || m_view == nullptr
        || m_mediaSceneRect.isNull()) {
        return placement;
    }
    // 板窗隐藏 / 最小化：连原生宿主也不该跟着上屏。窗口失活只收四角遮罩
    // （它是顶层工具窗，会浮在别的程序上），画面本身留在板窗里。
    const QWidget *window = m_view->window();
    if (window != nullptr && (!window->isVisible() || window->isMinimized())) {
        return placement;
    }
    if (!belongsToThisBoard() || m_pictureSuspended || m_cardHidden || !m_topmost) {
        return placement;
    }

    const QRect mediaRect = m_view->mapFromScene(m_mediaSceneRect).boundingRect();
    if (mediaRect.isEmpty()) {
        return placement;
    }
    const qreal scale = qMax<qreal>(0.01, m_view->transform().m11());
    const int radius = qBound(2, qRound(8.0 * scale),
                              qMin(mediaRect.width(), mediaRect.height()) / 2);

    placement.hostVisible = true;
    placement.hostRect = mediaRect;
    placement.radius = radius;

    // 四角遮罩是顶层工具窗：失活时先收起来，回来由 activate 补。只收遮罩，
    // host 是板窗的子控件，仍会被父窗口裁剪，不会浮到别的程序上。
    placement.frameVisible = window == nullptr || m_windowActive;
    placement.frameRect = QRect(m_view->viewport()->mapToGlobal(mediaRect.topLeft()),
                                mediaRect.size());

    // 缩放很小时，30px 的控制条会显得比视频还大：直接收起，等放大到可读档
    // 再由鼠标移入/播放重新带出来。
    placement.controlsFit =
        scale >= 0.75 && mediaRect.width() > 120 && mediaRect.height() >= 64;
    if (!m_controlsHidden && placement.controlsFit) {
        const int barPx = qBound(30, qRound(30.0 * scale), 34);
        const int inset = qMax(4, qRound(6.0 * scale));
        placement.controlsVisible = true;
        placement.controlsRect = QRect(mediaRect.left() + inset,
                                       mediaRect.bottom() - barPx - inset,
                                       mediaRect.width() - 2 * inset, barPx);
    }
    return placement;
}

void BoardVideoOverlay::applyPlacement(const Placement &next)
{
    if (m_host == nullptr || m_controls == nullptr || m_frame == nullptr) {
        m_placementValid = false;
        if (m_hostVisible) {
            m_hostVisible = false;
            emit pictureVisibilityChanged();
        }
        return;
    }

    const bool hadPlacement = m_placementValid;
    const Placement previous = m_placement;
    m_placement = next;
    m_placementValid = true;
    // 控制条被判定“放不下”时保持收起；放大后要等鼠标移入/播放再带出来。
    if (!next.controlsFit) {
        m_controlsHidden = true;
    }

    const bool hostVisibilityChanged = !hadPlacement || next.hostVisible != previous.hostVisible;
    const bool frameVisibilityChanged = !hadPlacement || next.frameVisible != previous.frameVisible;
    const bool controlsVisibilityChanged =
        !hadPlacement || next.controlsVisible != previous.controlsVisible;
    const bool hostBecameVisible =
        next.hostVisible && (!hadPlacement || !previous.hostVisible);
    const bool frameBecameVisible =
        next.frameVisible && (!hadPlacement || !previous.frameVisible);
    const bool controlsBecameVisible =
        next.controlsVisible && (!hadPlacement || !previous.controlsVisible);

    // 几何只在矩形真的变了才碰原生窗口。位置 tick 的常态是三项都不变；
    // 收起时只 hide，不把几何改到 (0,0,0,0)——那会白做一次 setMask。
    if (next.hostVisible
        && (!hadPlacement || !previous.hostVisible
            || next.hostRect != previous.hostRect || next.radius != previous.radius)) {
        m_host->setGeometry(next.hostRect);
        // 原生子窗没有圆角裁剪，用窗口区域把四角切掉；半径与卡片媒体本体
        // 的 8px 同一档（随缩放）。硬边由下面那圈描边盖住。
        QPainterPath clip;
        clip.addRoundedRect(QRectF(QPointF(0, 0), QSizeF(next.hostRect.size())),
                            next.radius, next.radius);
        m_host->setMask(QRegion(clip.toFillPolygon().toPolygon()));
        ++m_nativeOpCount;
    }
    if (next.frameVisible
        && (!hadPlacement || !previous.frameVisible
            || next.frameRect != previous.frameRect || next.radius != previous.radius)) {
        m_frame->setGeometry(next.frameRect);
        static_cast<BoardVideoFrameWidget *>(m_frame)->setFrameRadius(next.radius);
        ++m_nativeOpCount;
    }
    if (next.controlsVisible
        && (!hadPlacement || !previous.controlsVisible
            || next.controlsRect != previous.controlsRect)) {
        m_controls->setGeometry(next.controlsRect);
        m_controls->clearMask();
        ++m_nativeOpCount;
    }

    // 可见性也只走差集。show()/raise() 都在这一档，不跟位置 tick 每拍调。
    if (hostVisibilityChanged) {
        if (next.hostVisible) {
            m_host->show();
            m_host->raise();
            m_nativeOpCount += 2;
        } else {
            m_host->hide();
            ++m_nativeOpCount;
        }
    }
    if (frameVisibilityChanged) {
        if (next.frameVisible) {
            m_frame->show();
        } else {
            m_frame->hide();
        }
    }
    if (controlsVisibilityChanged) {
        if (next.controlsVisible) {
            m_controls->show();
        } else {
            m_controls->hide();
        }
    }
    // 宿主刚上屏时，遮罩与控制条要重新压到它上面；已经在屏上时不再每拍 raise。
    if (hostBecameVisible || frameBecameVisible) {
        if (next.frameVisible) {
            m_frame->raise();
            ++m_nativeOpCount;
        }
    }
    if (hostBecameVisible || controlsBecameVisible) {
        if (next.controlsVisible) {
            m_controls->raise();
            ++m_nativeOpCount;
        }
    }
    if (!next.controlsVisible) {
        hideReadout();
    }

    if (m_hostVisible != next.hostVisible) {
        m_hostVisible = next.hostVisible;
        emit pictureVisibilityChanged();
    }
}

bool BoardVideoOverlay::updateGeometry()
{
    const Placement next = computePlacement();
    applyPlacement(next);
    return next.hostVisible;
}

bool BoardVideoOverlay::hostVisible() const
{
    return m_hostVisible && m_host != nullptr && m_host->isVisible();
}

qreal BoardVideoOverlay::controlBarHeight(const QSizeF &mediaSize) const
{
    // 与场景控制条的 `rowHeight` 同一份口径（场景单位）。
    return qMin<qreal>(30.0, mediaSize.height() * 0.42);
}

void BoardVideoOverlay::showReadout(qint64 positionMs, int xInControls)
{
    if (m_controls == nullptr || positionMs < 0) {
        hideReadout();
        return;
    }
    if (m_readout == nullptr) {
        m_readout = new BoardVideoReadoutWidget;
    }
    auto *readout = static_cast<BoardVideoReadoutWidget *>(m_readout);
    readout->setText(formatMediaTime(positionMs));
    const QPoint barTop = m_controls->mapToGlobal(QPoint(0, 0));
    const QPoint anchor = m_controls->mapToGlobal(QPoint(xInControls, 0));
    QRect screen(0, 0, 100000, 100000);
    if (const QScreen *s = m_controls->screen()) {
        screen = s->availableGeometry();
    }
    const int x = qBound(screen.left() + 4, anchor.x() - m_readout->width() / 2,
                         screen.right() - m_readout->width() - 4);
    int y = barTop.y() - m_readout->height() - 7;
    if (y < screen.top() + 4) {
        y = barTop.y() + m_controls->height() + 7;
    }
    m_readout->move(x, y);
    m_readout->show();
    m_readout->raise();
}

void BoardVideoOverlay::hideReadout()
{
    if (m_readout != nullptr) {
        m_readout->hide();
    }
}

QRect BoardVideoOverlay::hostRect() const
{
    return m_host != nullptr ? m_host->geometry() : QRect();
}

QRect BoardVideoOverlay::controlRect() const
{
    if (m_view == nullptr || m_mediaSceneRect.isNull()) {
        return QRect();
    }
    const QRect media = m_view->mapFromScene(m_mediaSceneRect).boundingRect();
    if (media.isEmpty()) {
        return QRect();
    }
    return QRect(media.left(), media.bottom() - 3, media.width(), 4);
}

QString BoardVideoOverlay::probeFields() const
{
    return QStringLiteral("hostVisible=%1 active=%2 hiddenReason=%3 hostRect=%4 controlRect=%5 nativeOps=%6")
        .arg(hostVisible() ? 1 : 0)
        .arg(active() ? 1 : 0)
        .arg(active() ? QStringLiteral("none") : QStringLiteral("inactive"))
        .arg(QStringLiteral("%1,%2 %3x%4")
                 .arg(hostRect().x())
                 .arg(hostRect().y())
                 .arg(hostRect().width())
                 .arg(hostRect().height()))
        .arg(QStringLiteral("%1,%2 %3x%4")
                 .arg(controlRect().x())
                 .arg(controlRect().y())
                 .arg(controlRect().width())
                 .arg(controlRect().height()))
        .arg(m_nativeOpCount);
}

QVideoSink *BoardVideoOverlay::videoSink() const
{
    return m_host != nullptr ? m_host->videoSink() : nullptr;
}

void BoardVideoOverlay::debugHoverProgress(qint64 positionMs)
{
    if (m_controls == nullptr) {
        return;
    }
    m_hoverInside = true;
    m_controlsHidden = false;
    if (m_hideTimer != nullptr) {
        m_hideTimer->stop(); // 探针要的是“悬停那一刻”的截图，不让静置定时器抢在截图前收掉
    }
    updateGeometry(); // 先把控制条摆到当前媒体矩形，再给悬停读数定位
    auto *controls = static_cast<BoardVideoControlsWidget *>(m_controls);
    controls->debugSetHoverValue(positionMs);
}

void BoardVideoOverlay::debugClickPlayPause()
{
    if (m_controls == nullptr || !active()) {
        return;
    }
    toggleCurrent();
}

} // namespace jiwei
