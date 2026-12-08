// 视频播放窗（票 05 / 规格第 17 条）：应用内看视频，不必先去找系统播放器。
//
// 控件条上就是规格点名的几样：**播放/暂停、可定位的进度、音量、全屏、打开所在目录**。
// **"关闭"不在里面**：系统标题栏已有 ✕，而图片查看窗早就因为同一条理由删过它自己那颗
// （"红色按钮既重复又抢眼"）；关窗走标题栏 ✕ 与 Esc（Esc 在全屏时先退全屏，再按一次关窗）。
// **可定位的进度**是"拖 + 点一下跳过去 + 悬停读出那一点的时间"三件事，与语音的内联播放条
// 共用同一颗控件（`controls/SeekSlider.h`）——不是两处各接一个 QSlider。
// **刻意不做**的（规格同样点名）：倍速、逐帧、截图，以及图片查看器那套缩放——它们会让这个窗
// 从"看视频"长成一个编辑器，而票里的场景只是"确认录的是哪一段"。
//
// **全屏就是真的全屏**：控件条平时待在窗底；进全屏后，没操作 2.8 秒或鼠标离开控件条就收起，
// 视频区因此拿到整个屏幕（画面按比例居中，黑边由视频区自己补）；鼠标一动再亮出来，同时
// 恢复指针。窗口态则一直留着控件条——那时它是操作入口，不是遮挡。
//
// 与 `ImageViewerWindow` 的三条同款约定（两者都是"从时间线点开的独立窗"）：
//   1. `setWindowFlags(Qt::Window)`，且**不以打开它的窗口为 Qt 父对象**：调用方传进来的
//      owner 只用于打开时居中。关掉时间线/板窗/快速记录窗不会把这个播放窗一起带走，
//      与图片查看窗、分析板同一条生命周期（只由用户关它或应用退出结束）；
//   2. `showEvent` 里按 `SM_CXSIZEFRAME` 等系统度量折算客户区（宽/高是整窗），
//      并且用 `resize` 而不是 `setFixedSize`（固定尺寸会让最大化失效）；
//   3. `Theme::registerThemeWindow`（暗色标题栏）。
#pragma once

#include "windows/MediaPlayback.h"

#include <QPointer>
#include <QWidget>

class QLabel;
class QPushButton;
class QSlider;
class QTimer;
class QVBoxLayout;
class QVideoWidget;

namespace jiwei
{

class SeekSlider;

class VideoPlayerWindow : public QWidget
{
    Q_OBJECT

public:
    /// `absolutePath` 是磁盘上的原路径（视频是引用型附件，见 ADR-0032）。
    ///
    /// `owner` **只是居中参考，不是 Qt 父对象**：播放窗只由用户关它或应用退出结束，
    /// 打开它的时间线/板窗先关掉不会把它一起带走。
    ///
    /// `playback` 是**应用级唯一**那个播放模型（决定票 04：独立视频窗不再持有自己的
    /// `QMediaPlayer`，改成同一个模型的画面宿主）。为空 = 只画空壳（主题测试等无播放器场合）。
    explicit VideoPlayerWindow(const QString &absolutePath, QWidget *owner = nullptr,
                               media_playback::MediaPlayback *playback = nullptr);
    ~VideoPlayerWindow() override;

    /// 调试（--debug-dump-video <file>）：把控件条上那几样与视频区的几何、时长、播放状态写进
    /// 文本，并把整窗离屏截图存到同名的 `.png`（版式核对用）。
    void dumpGeometry(const QString &file);
    /// 调试（--video-clicks <n>）：点 n 次播放/暂停（n<0 时改为**关窗**——Esc 那条路）。
    void debugClickPlayPause(int clicks);
    /// 调试（--video-fullscreen）：点一次全屏按钮（与用户点它走同一条路），用来核对
    /// 全屏版式、控件条自动收起与画面是否按比例居中。
    void debugToggleFullscreen();
    /// 调试：把控件条上那几样**逐个真的点一遍**并把结果写进文本（"都在且工作"的判据）。
    ///
    /// 打开目录那一步默认**不真的拉起资源管理器**（探针会把用户桌面上弹出一个窗口），
    /// 但要走到与真实点击完全相同的那段代码、并记下目标路径（`lastAction`）。
    void debugExerciseControls(const QString &file);

protected:
    void showEvent(QShowEvent *event) override;
    /// 关窗 = 关 **owner** 窗（决定票 07）：停播清 source、摘掉画面宿主；
    /// 别的窗正在放的同一个模型不受影响（`stopIfOwner` 只停自己起的）。
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    /// 窗口状态被系统改掉（F11 / 任务栏）时把"我们想不想要全屏"对齐回来，
    /// 否则下一次点全屏按钮的方向会是反的。
    void changeEvent(QEvent *event) override;
    /// 全屏时控件条是**浮在画面上**的：窗口尺寸变了要把它重新贴到底边。
    void resizeEvent(QResizeEvent *event) override;
    /// 全屏时的"鼠标一动就亮出控件条 / 离开控件条就收起"。鼠标事件不冒泡给父窗，
    /// 所以本窗、视频区、控件条以及控件条上的每个子控件都装了同一个过滤器。
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void buildUi();
    /// 进/出全屏。**方向由成员 `m_wantFullscreen` 决定**，不读 `isFullScreen()`：
    /// 窗口状态切换是异步的（`showFullScreen()` 只发起请求），连续两次点击时读回来的
    /// 还是上一步的值——探针里实测就是"点两次都发的是进全屏"。
    void setFullScreen(bool on);
    void toggleFullScreen();
    /// 全屏时亮出控件条并重新计时（窗口态则只保证它可见）。
    void showControls();
    /// 收起控件条（只有全屏才做）。`byLeavingBar` 时留一小段"别马上又亮回来"的宽限，
    /// 否则从控件条移向画面的那一下会先收起、随后被 MouseMove 立刻亮回来（闪一下）。
    void hideControls(bool byLeavingBar);
    void restartControlsTimer();
    /// 窗口态：控件条占底部一行（视频让出高度）。全屏：控件条浮在画面上，
    /// 视频区铺满整屏——画面因此相对**整屏**居中，不会因为底部多出 68px 而显得偏上。
    void updateControlBarPlacement();
    void updatePlayButton();
    void updateTimeLabel();
    /// 模型变了：按钮 / 进度 / 时间 / 状态一次性对齐。
    void applyModelState();
    /// 打开这一扇窗就播（与从前 `LoadedMedia` 那一拍同一个意图）。
    void startPlayback();
    /// 拖进度：用户（拖动松手 / 点一下 / 键盘定位都经 `SeekSlider::seekRequested`）与探针
    /// 走同一个函数。
    void seekTo(int positionMs);
    /// 打开所在目录：定位到文件（对应图片查看窗的同名动作）。
    void openContainingFolder();
    QString timeText() const;

    QString m_path;
    /// 打开它的那一扇窗（只用来把播放窗居中摆过去；不构成所有权）。
    QPointer<QWidget> m_owner;
    media_playback::MediaPlayback *m_playback = nullptr;
    /// 这一扇窗的起播身份（模型只记指针；关窗只停自己起的那一条）。
    media_playback::MediaPlaybackOwner m_playbackOwner;
    QVideoWidget *m_video = nullptr;
    QVBoxLayout *m_layout = nullptr;
    QWidget *m_controlBar = nullptr;
    QPushButton *m_playButton = nullptr;
    SeekSlider *m_progress = nullptr;
    QSlider *m_volume = nullptr;
    QPushButton *m_fullscreenButton = nullptr;
    QPushButton *m_openFolderButton = nullptr;
    QLabel *m_timeLabel = nullptr;
    /// 音量滑条右边那颗常驻小字（`80%`）——音量设了多少要看得到（用户报过"没有数值显示"）。
    QLabel *m_volumeLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    /// 全屏无操作后收起控件条（窗口态不走它）
    QTimer *m_controlsTimer = nullptr;
    /// 控件条收起后盯着鼠标位置：视频画面可能由原生子窗承载，MouseMove 到不了本窗的过滤器，
    /// 这里用 100ms 的轮询兜底（只在"全屏且已收起"时跑）。
    QTimer *m_cursorWatch = nullptr;
    QPoint m_lastCursorPos;
    bool m_controlsHidden = false;
    /// 宽限期截止时刻（`QDateTime::currentMSecsSinceEpoch` 口径）
    qint64 m_showControlsAfterMs = 0;
    bool m_suppressOpenFolder = false; // 只给探针：不真的拉起资源管理器
    bool m_wantFullscreen = false;  // 用户按下全屏按钮的意图（见 setFullScreen 的说明）
    QString m_lastAction;           // 探针用：最近一次"打开目录/关闭"要做什么
    bool m_frameAdjusted = false;
};

} // namespace jiwei
