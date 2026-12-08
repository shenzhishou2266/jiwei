// 设置页：设置页。时钟/声音/其它三分类，修改即自动保存。
#pragma once

#include <QColor>
#include <QPixmap>
#include <QSlider>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>
#include <optional>

#include "appcontext.h"
#include "audio/AudioService.h"
#include "controls/HoverEffects.h"
#include "data/SettingsForm.h"
#include "update/UpdatePolicy.h"

class QLabel;
class QLineEdit;
class QTextBrowser;
class QTimer;
class QVBoxLayout;
class QPushButton;
class QProgressBar;
class QBoxLayout;
class QScrollArea;
class QResizeEvent;
class QShowEvent;

namespace jiwei
{

class UpdateService;

// 音量滑杆：忽略滚轮事件。
// Qt 的 QAbstractSlider 默认把滚轮当调节——鼠标划过音量条时会莫名改音量，而且事件被吃掉、
// 页面滚不动；这里不处理并向上传递，交给设置页的滚动区。
class VolumeSlider : public QSlider
{
    Q_OBJECT

public:
    explicit VolumeSlider(QWidget *parent = nullptr);

protected:
    void wheelEvent(QWheelEvent *event) override;
};

// 开关控件（48x26 圆角滑轨 + 22 圆形滑块，
// 悬停时整体放大 1.05）。控件矩形比本体四周各大 2px——本体放大后不会被裁掉
// （变换不裁剪，Qt 的绘制只能落在自己的矩形内）。
class SwitchToggle : public QWidget
{
    Q_OBJECT

public:
    explicit SwitchToggle(QWidget *parent = nullptr);
    bool isChecked() const { return m_checked; }
    void setChecked(bool checked);

signals:
    void toggled(bool checked);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    bool m_checked = false;
    bool m_hovered = false;
};

// 白噪音瓦片（白噪音条目列表的项模板）：
// 封面铺满整个瓦片，未启用时盖一层 CardBackground（80% 不透明）并在左下角显示名称，
// 悬停时遮罩淡出露出封面；右下角叠一个 110 宽的音量滑杆。
// 此处是普通边框 + 阴影，没有卡片上浮，故关掉悬停位移。
class NoiseTile : public HoverCardFrame
{
    Q_OBJECT

public:
    NoiseTile(const AudioService::NoiseDefinition &definition, int index, QWidget *parent = nullptr);

    void setNoiseEnabled(bool enabled);
    bool noiseEnabled() const { return m_enabled; }
    // 注意：不要叫 volumeSlider()——会遮蔽文件内的同名工厂函数，导致构造时自赋值空指针
    QSlider *slider() const { return m_slider; }

signals:
    void activated(int index);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    int m_index = 0;
    QString m_name;
    QPixmap m_cover;
    QColor m_placeholder;
    bool m_enabled = false;
    bool m_hovered = false;
    QSlider *m_slider = nullptr;
};

class SettingsPage : public QWidget
{
    Q_OBJECT

public:
    explicit SettingsPage(const AppContext &context, int initialTab = 0,
                          UpdateService *updates = nullptr, QWidget *parent = nullptr);
    ~SettingsPage() override;

    // 离屏渲染完整页面内容（含滚动区未显示部分），供截图脚本使用。
    QPixmap grabFull() const;

    // 当前分类（页面若被重建，主窗口据此恢复到原来的 tab；换主题不重建）
    int currentTab() const { return m_currentTab; }

    /// 调试（`--debug-page-timing`）：最近一次 showEvent 里 `loadFromSettings()` 的耗时（µs）。
    qint64 lastShowLoadMicros() const { return m_lastShowLoadMicros; }

    /// 启动后的空闲预热：把滚动内容挂进滚动区（构造期刻意不挂，避免首帧等 emoji 字体回退），
    /// 同时复用 ADR-0072 的“一步一让”队列。返回这次挂载耗时（µs）。
    qint64 prewarm();
    /// 调试（`--debug-page-timing`）：最近一次 `prewarm()` 的耗时（µs）。
    qint64 lastPrewarmMicros() const { return m_lastPrewarmMicros; }

    /// 调试（`--debug-settings-dictation <报告> [png]`）：切到「通用」→「语音听写」卡片，
    /// 导出模型状态/路径/按钮/进度，可顺带截整页。只读盘，不触发下载。
    void debugDictationCard(const QString &reportPath, const QString &imagePath = QString());

    /// 调试（`--debug-settings-nav <报告>`）：4 个 tab 的几何、通用页卡片顺序、
    /// 关于红点与自启警告是否存在。会把四个分类都建出来再报（只服务探针）。
    QStringList debugNavReport();
    /// 调试（`--debug-about-state <idle|...>`）：强制关于页状态供截图；不写 settings。
    void debugAboutState(const QString &state);

    /// 更新红点变化时由 MainWindow 调用（设置一级导航与关于 tab 一起亮 / 灭）。
    void refreshUpdateIndicators();
    /// 后台信号到达时只记脏；页面/分类真的可见了再补刷一次（调度同 ADR-0065/0077）。
    void flushDeferredRefreshes();
    bool aboutSectionVisible() const;
    bool dictationSectionVisible() const;
    void queueDictationMessage(const QString &text, bool error);

signals:
    // 主题按钮点击（已落盘；主窗口负责 Theme::apply，只换颜色不重建页面）。
    void themeChangeRequested(bool dark);
    // 设置保存（主窗口按需重建空闲计时器句柄）。
    void settingsSaved();

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void buildUi();
    /// 首次显示 / 空闲预热时把 `m_content` 挂进滚动区（`setWidget` 会 show 内容）。
    void ensureContentAttached();
    /// 按需建第 index 个分类（0 计时 / 1 声音 / 2 通用 / 3 关于）。
    /// 构造期只建当前分类；其余在第一次点开时补建，并立刻把当前设置装进去。
    void ensureTab(int index);
    /// 四个分类全部建出来（只服务探针：几何与卡片顺序要全量）。
    void ensureAllTabs();
    void loadTabFromSettings(int index);
    QWidget *buildClockPage();
    QWidget *buildSoundPage();
    QWidget *buildGeneralPage();
    QWidget *buildAboutPage();
    /// 「其它」页里的「语音听写」卡片（模型列表 + 下载/取消 + 镜像）。
    QWidget *buildDictationCard();
    /// 重新看盘并刷新卡片：每行的对勾/目录/按钮、进度行、镜像框可用性。
    void refreshDictationModel();
    void startDictationDownload(const QString &modelId);
    /// 把某一条就绪的模型设为听写当前模型（写 settings.json 后让引擎换模型）。
    void selectDictationModel(const QString &modelId);
    void updateDictationProgress(qint64 received, qint64 total);
    void showDictationMessage(const QString &text, bool error);
    void loadFromSettings();
    /// 从 `Settings` 拼一份表单快照（值 + 修订号）。
    SettingsFormSnapshot formSnapshot() const;
    /// 按分类把 `m_form` 的值写进控件。每个只碰自己那一页，分类没建就早退——
    /// 四个分类不再各自维护"当前已保存值"。
    void syncClockWidgets();
    void syncSoundWidgets();
    void syncGeneralWidgets();
    void syncAboutWidgets();
    void syncStoragePathEdit();
    /// 统一的保存出口：`m_form.commit()` 只把该组脏字段交给 writer；失败时
    /// 把控件退回已保存值并保留脏标记，**不再发 settingsSaved**。
    SettingsForm::CommitResult commitGroup(SettingsGroup group, const SettingsForm::Writer &writer,
                                           bool notifySaved, bool reportFailure = true);
    void saveDurations();
    void saveCountdownDefaults();
    void saveNotification();
    void saveWhiteNoiseStates();
    /// 拖动中的一格：只改表单里的值并重启 250ms 单次定时器；真正落盘在
    /// `saveNotification()` / `saveWhiteNoiseStates()` 里（一次拖动只写一次）。
    void scheduleNotificationSave();
    void scheduleWhiteNoiseSave();
    /// 当前 10 个白噪音状态拼成的持久化文本（表单字段与控件同步共用一份）。
    QString whiteNoiseStatesText() const;
    /// 把控件里的白噪音启用/音量写回表单的 `WhiteNoiseStates` 字段。
    void collectWhiteNoiseStates();
    void saveWidgetOptions();
    void saveCloseBehavior(CloseBehavior behavior);
    void saveAutostart(bool enabled);
    void saveAutoCheck(bool enabled);
    void refreshAutostartState();
    void setAutostartWarning(const QString &text, const QString &actionText,
                             const std::function<void()> &action);
    void renderAbout();
    void openReleasePage();
    /// 数据路径：文本框只改「编辑中」的值；`editingFinished` 与「浏览…」都走
    /// `commitStoragePath()`（选择/确认之后才提交）。
    void browseStoragePath();
    void commitStoragePath();
    bool validateStoragePath(const QString &path);
    void reportSaveResult(bool ok); // 自动保存失败时告知用户（此前返回值被丢弃）
    void flushPendingSaves();       // 切页/退出前把滑杆的待提交值落盘（失败不弹框）
    void toggleNoiseTile(int index);
    SwitchToggle *makeRowToggle(QBoxLayout *layout, const QString &title, const QString &subtitle);

    const AppContext &m_context;

    // 分类页容器：用显隐切换而不是 QStackedWidget——后者按最大页撑高，
    // 会让时钟 tab 也留出声音 tab 那么长的空白（不可见时不占位）
    QWidget *m_subPages = nullptr;
    QWidget *m_navWrap = nullptr;
    QWidget *m_subPageWidgets[4] = {};
    QPushButton *m_navButtons[4] = {};
    QLabel *m_aboutNavDot = nullptr;
    int m_currentTab = 0;
    QWidget *m_content = nullptr;
    /// 滚动区与“内容是否已挂上”：构造期先不挂（见 prewarm() 的说明）。
    QScrollArea *m_scroll = nullptr;
    bool m_contentAttached = false;
    bool m_initialTabApplied = false;
    /// 构造期的 `loadFromSettings()` 跑完之前，按需建出来的分类不装值（统一由那一次装）。
    bool m_uiReady = false;
    /// 表单模型：每格的编辑值 / 已保存值 / 脏标记都在这里。修订号也在它手上。
    SettingsForm m_form;
    /// 「浏览…」打开期间不让输入框的 `editingFinished` 提交半截路径。
    bool m_storageBrowseInProgress = false;
    QString m_lastAutostartError; // 自启写失败的原因（只用于那一行警告）
    qint64 m_lastShowLoadMicros = 0; // --debug-page-timing：showEvent 里装设置值那一段
    qint64 m_lastPrewarmMicros = 0;  // --debug-page-timing：空闲挂载那一段

    // 时钟
    QLineEdit *m_workEdit = nullptr;
    QLineEdit *m_breakEdit = nullptr;
    QLineEdit *m_longBreakEdit = nullptr;
    QLineEdit *m_sessionsEdit = nullptr;
    QLineEdit *m_countdownEdits[4] = {};

    // 声音
    SwitchToggle *m_notificationToggle = nullptr;
    /// 计时槽的预设名在 `m_form` 的 `NotificationPreset` 字段里（归一后；老数据的
    /// "音效四"由 formSnapshot 回落成"音效一"，ADR-0019 第 6 节）。
    /// 预设按钮（音效一/二/三，条数由 `notificationSoundNames()` 决定）。选中态就是"当前用哪个"的
    /// **唯一**表达——不再另起一行"当前：音效X"的文字（两处说同一件事就会不一致）。
    QVector<QPushButton *> m_soundButtons;
    QSlider *m_notificationVolume = nullptr;
    QLabel *m_notificationVolumeValue = nullptr;
    /// 拖动结束的判据：停 250ms 的单次定时器（键盘 / 点轨道 / 程序改值没有可靠的
    /// `sliderReleased`，定时器对三条入口都成立）。一次拖动只触发一次提交。
    QTimer *m_notificationSaveTimer = nullptr;
    QTimer *m_whiteNoiseSaveTimer = nullptr;
    SwitchToggle *m_whiteNoiseToggle = nullptr;
    QPushButton *m_whiteNoisePlayButton = nullptr;
    QVector<NoiseTile *> m_noiseTiles;
    QVector<QSlider *> m_noiseSliders;
    QVector<bool> m_noiseEnabled;
    QVector<int> m_noiseVolumes;
    bool m_whiteNoisePreviewPlaying = false;

    // 其它
    SwitchToggle *m_widgetEnabledToggle = nullptr;
    SwitchToggle *m_widgetAutoShowToggle = nullptr;
    SwitchToggle *m_widgetTopmostToggle = nullptr;
    QPushButton *m_themeButtons[2] = {};
    QLineEdit *m_storagePathEdit = nullptr;

    // 通用 → 窗口与启动（ADR-0144 / ADR-0145）
    QPushButton *m_closeTrayButton = nullptr;
    QPushButton *m_closeExitButton = nullptr;
    SwitchToggle *m_autostartToggle = nullptr;
    QVBoxLayout *m_autostartWarningHost = nullptr;
    QWidget *m_autostartWarningRow = nullptr;

    // 关于（ADR-0142）
    UpdateService *m_updates = nullptr;
    QLabel *m_aboutVersionLabel = nullptr;
    SwitchToggle *m_aboutAutoToggle = nullptr;
    QPushButton *m_aboutCheckButton = nullptr;
    QPushButton *m_aboutReleaseLink = nullptr;
    QWidget *m_aboutUpdateBox = nullptr;
    QLabel *m_aboutStateLabel = nullptr;
    QLabel *m_aboutStateDetail = nullptr;
    QLabel *m_aboutNotesSummary = nullptr;
    QTextBrowser *m_aboutNotesFull = nullptr;
    QPushButton *m_aboutNotesToggle = nullptr;
    QPushButton *m_aboutDownloadButton = nullptr;
    QPushButton *m_aboutSkipButton = nullptr;
    QLabel *m_aboutErrorLabel = nullptr;
    bool m_aboutNotesExpanded = false;
    bool m_aboutSuppressAutoToggle = false;
    std::optional<update::UpdateState> m_forcedAboutState;
    QStringList m_generalCardOrder;
    /// 关于页 / 语音听写卡片不可见时收到后台信号：只记脏，可见时补刷。
    bool m_aboutDirty = false;
    bool m_dictationDirty = false;
    bool m_dictationMessagePending = false;
    QString m_dictationPendingText;
    bool m_dictationPendingError = false;

    // 其它 → 语音听写（票 02）：一行一个模型，名称 + 对勾状态 + 下载/取消；
    // 模型目录与下载镜像收在折叠区里。
    struct DictationModelRow
    {
        QString modelId;
        QLabel *status = nullptr;
        QPushButton *use = nullptr;    // 就绪的非当前模型：「使用」
        QPushButton *action = nullptr; // 下载 / 取消
    };
    QVector<DictationModelRow> m_dictationRows;
    QLabel *m_dictationRootPathLabel = nullptr;
    QLabel *m_dictationStageLabel = nullptr;
    QLabel *m_dictationMessageLabel = nullptr;
    QWidget *m_dictationProgressRow = nullptr;
    QProgressBar *m_dictationProgress = nullptr;
    QLineEdit *m_dictationMirrorEdit = nullptr;
};

} // namespace jiwei
