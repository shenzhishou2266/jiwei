// 快速记录窗（版式与逻辑）。
//
// 版式逐项照版式还原（逻辑像素，数值取自版式，实机截图核对）：
//   整窗 500 宽、无边框、AllowsTransparency、不可缩放、启动时屏幕居中；
//   外框圆角 12 + 1px 边框色描边（占满整窗），网格四行：
//     行 0 标题栏 Auto（Padding 16,8；"快速记录" 14px SemiBold + 右侧 24x24 ✕ 按钮圆角 12）
//     行 1 输入框 *（MinHeight 60、Padding 16,0、14px、自动换行、无滚动条）
//     行 2 附件预览 Auto（与时间线"添加"面板**同一个控件**，见下）
//     行 3 底部行 Auto（Margin 16,0,16,16：70x40 类型下拉 + 8 + 40x40 添加附件 + 8 + 录音栏；
//                          正中间：听写（麦克风图标，与录音的波形互换）；
//                          右侧：60x36 取消 + 8 间距 + 60x36 保存）
//   标题栏与底部行之间的输入框吃掉剩余高度（行 1 是 *）。
//
// **票 12 起这个窗口与时间线"添加"面板共用同一条附件管道与同一套排布**：
//   - 归类 / 拦截 / 落盘 / 空条目判定 / 移除一项 → `windows/AttachmentPipeline.h`（纯口径，有单测）；
//   - 排布（缩略图排 + 语音播放条 + 其它文件行）→ `controls/AttachmentPreviewArea.h`；
//   - 录音（录音器 / 谁在录 / 已录时长 / 失败反馈）→ `windows/VoiceRecordSession.h`；
//   - 抽帧备忘 → `windows/VideoThumbnailMemo.h`；
//   - "有些文件没能挂上"那句话与时机 → `controls/AttachmentFeedback.h`。
// 所以四类附件（挑 / 拖 / 录音 / 粘贴图片）在这里都能挂上，而且**没有第二份归类或存储实现**。
//
// 有一处主动偏离：**窗口高度随附件长高**（最小仍是 280）。早期实现只有一个 120 高的
// 图片预览（MaxHeight），而这一版语音是播放条、其它文件是行，都不能被裁掉——裁掉就是"挂上了
// 却看不见"，正是这一票要消灭的那类静默。
//
// 交互照当前逻辑：
//   Enter（非 Shift）保存、Esc 关闭；窗口内任意处按下并拖动可移动窗口（子控件
//   不处理鼠标按下时冒泡到窗口）；粘贴图片（剪贴板位图或图片文件）进预览；
//   文件拖进来按扩展名归类挂成附件（与时间线同一套）；
//   **内容为空且一个附件也没有**时保存等同关闭（那句"内容与图片都为空"里的"图片"换成"附件"）。
#pragma once

#include <QPointer>
#include <QWidget>

#include <memory>

#include "appcontext.h"
#include "windows/AttachmentImageLoader.h" // 磁盘图片的小图在工作线程解（与时间线同一个类）
#include "windows/AttachmentSaveJob.h" // 保存前的解原图 / 写 PNG 也在工作线程
#include "windows/AttachmentPipeline.h" // 待存项 / 空条目判定 / 落盘（与时间线共用）
#include "windows/MediaCaches.h"        // 应用级共享缓存（P1-6）
#include "windows/TimelineRows.h"
#include "windows/VideoThumbnailMemo.h" // 会话内抽帧备忘（与时间线共用）
#include "windows/MediaPlayback.h"       // 语音内联播放：应用级唯一的模型（票 04/07）
#include "windows/VoiceRecordSession.h" // 录音会话（与时间线窗同一个类）
#include "controls/TimelineTextEdit.h"

class QLabel;
class QPushButton;
class QTimer;

namespace jiwei
{
class AttachmentPreviewArea;
class CustomComboBox;
class DictationController;
class FloatingHint;
class SaveProgressOverlay;

class QuickTimelineInputWindow : public QWidget
{
    Q_OBJECT

public:
    // goalId 为写入时间线的目标（计时页无目标时传 global-goal）。
    QuickTimelineInputWindow(const AppContext &context, const QString &goalId,
                             QWidget *parent = nullptr);
    /// 关掉窗口时把**还没落盘的录音**收拾掉（与"取消这一条"同一件事）：数据目录里不该多出
    /// 没人引用的 m4a。**保存成功那条路先把待存列表清空了**，所以已存下来的那一段不会被误删。
    ~QuickTimelineInputWindow() override;

    /// 调试（--debug-dump-quick）：把关键控件几何写进文本，用于数值核对。
    void dumpGeometry(const QString &file) const;
    /// 调试（--quick-combo）：展开类型下拉，便于截图核对（点开下拉的形态）。
    void debugOpenTypeCombo();
    /// 调试（--debug-quick-attachments <报告> [文件…]，票 12）：把**四类附件**在这个窗口里
    /// 走一遍真的——真的拖、真的粘贴一张图、真的按录音/停止，再点**保存**那颗按钮。
    ///
    /// 报告里写：待存项（类别 + 名字 + 位图尺寸）、被拒的（类别 + 理由 + 那句反馈）、
    /// 预览区的排布（缩略图几项 / 语音播放条几行 / 其它文件几行 + 几何 + 窗口高度）、
    /// 以及"空条目那一次"（新开一个同样的窗口什么都不填点保存 → 关掉了没有、写盘没有）
    /// 与"保存后这一条记录里真的有几个附件"（回读核心的时间线）。
    ///
    /// **会写盘**（`goals.json` 与数据目录里的图片、录音），务必配隔离的 APPDATA。
    void debugAttachments(const QStringList &files, const QString &file);

    /// 调试（--debug-dictation <报告> <wav>，票 08）：**不开麦克风**，把一段 16k WAV 喂进
    /// 快速记录窗的听写会话，走完切段 → 真模型 → 文本 → 锚点插入，再把结果写进报告。
    /// 模型不在时 `modelState` 不是 ready，探针照跑并报 failed。
    void debugDictation(const QString &wavPath, const QString &reportPath);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    void buildUi();
    /// 保存前的后台准备（解原图 + 写 PNG）：完成后才在 UI 线程写记录。
    void setSavingAttachments(bool saving);
    bool isSavingAttachments() const { return m_savingAttachments; }

    /// 拖进来（或挑进来）的一批文件 → 挂成待存附件（**拖放与按钮共用这一条尾**）。
    void addFiles(const QStringList &files);
    /// 粘贴 / 拖进来的一张张位图 → 待存附件（图片这一类还没落盘，位图在内存里）。
    void addImages(const QList<QImage> &images);
    /// 新收下的一批 → 接在末尾（顺序 = 添加顺序）、增量摆预览、把窗口长到够高。
    void attachPending(const QList<PendingAttachment> &pending);
    /// 磁盘图片的小图：后台解，回来后只换那一格；解不开就撤项并报"这张图打不开"。
    void loadPendingPreviews(const QList<PendingAttachment> &pending);
    void applyPendingPreview(quint64 token, const QImage &preview);
    void rejectPendingPreview(quint64 token, const QString &path);
    /// 点了某一项右上角的 ×：删一项（自产且已落盘的先问一句，规矩在管道里）。
    void removePending(int index);
    /// 被拒的文件 → 记下"最近一次"并给可见反馈（与时间线窗同一句、同一个时机）。
    void reportRejectedFiles(const QVector<attachment_drop::RejectedFile> &rejected);
    /// 待存列表 → 排布控件 + 窗口高度。
    void refreshPreview();
    /// 让窗口装得下内容（宽度固定 500，高度取"最小 280"与"布局要多少"里的大的那个）。
    void syncWindowHeight();
    void save();
    void focusInput();
    /// 听写（票 03）：按钮接进来、落字、状态刷新。
    void wireDictation();
    void startDictation();
    void stopDictation();
    void refreshDictationButton();
    /// 听写提示：快速记录窗的框内操作带已收回，提示写在底排那颗按钮右边（4 秒消失）。
    void showDictationHint(const QString &text);
    /// 探针专用：抑制模态框（离屏探针点不了框）。**判定与文案照跑**。
    void setSuppressModals(bool suppress);

    const AppContext &m_context;
    QString m_goalId;
    /// 待存附件（**顺序 = 添加顺序**）：图片带位图（还没落盘），视频/其它文件是引用型，
    /// 录音是自产但按下"停止"就已经落在数据目录里了（与时间线窗同一份形状）。
    QList<PendingAttachment> m_pending;
    /// 磁盘图片的后台小图解码（窗口级；关窗时取消，不等线程）。
    AttachmentImageLoader *m_imageLoader = nullptr;
    /// 保存前的后台准备；`m_savingAttachments` 期间整窗控件只读。
    AttachmentSaveJob *m_saveJob = nullptr;
    SaveProgressOverlay *m_saveOverlay = nullptr;
    bool m_savingAttachments = false;
    /// **应用级媒体缓存的租约**（P1-6）：与当前打开的时间线窗共用图片/视频/容器头备忘；
    /// 本窗口关掉只是放掉自己那份租约，别的窗口还在就继续共享，最后一个关掉才释放。
    std::shared_ptr<MediaCaches> m_mediaCacheLease;
    /// 真解码器在构造时注入（与时间线窗那份同一条）：备忘本身不绑 QtMultimedia、可单测。
    VideoThumbnailMemo &m_videoThumbs;
    /// 媒体事实（容器头）的会话内备忘（候选 4）：与时间线窗共用同一份；待存区里那几条语音
    /// 播放条与本窗口的播放模型也命中它。
    media_facts::MediaFactsMemo &m_mediaFacts;
    /// 这个窗口的录音会话（一个窗口一个录音器：系统默认麦克风只有一个）。
    VoiceRecordSession m_voice;
    /// 这个窗口的起播身份：模型只记指针，关窗时只停自己起的那一条（决定票 07）。
    media_playback::MediaPlaybackOwner m_playbackOwner;
    /// 听写：窗口级编排（采集 + 会话 + 锚点/插入 + 提示回调；C4）。
    std::unique_ptr<DictationController> m_dictation;
    /// 底排正中的听写按钮 / 它上方 4 秒消失的覆盖提示（框内那颗已让位）。
    DictationButton *m_dictationButton = nullptr;
    QPointer<FloatingHint> m_hint;

    TimelineTextEdit *m_input = nullptr;
    /// 行 2：待存附件的排布——**与时间线"添加"面板同一个控件**（票 12）。
    AttachmentPreviewArea *m_preview = nullptr;
    CustomComboBox *m_typeCombo = nullptr;
    QPushButton *m_addAttachmentButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QPushButton *m_saveButton = nullptr;
    /// 最近一次"被拒"反馈的**那批文件**与**那段话**（与时间线窗同一形状：探针读它们）。
    QVector<attachment_drop::RejectedFile> m_lastRejected;
    QString m_lastRejectionText;
    /// 探针专用：抑制模态框（"有些文件没能挂上"与"录音失败"两处）。
    bool m_suppressModals = false;
    QPoint m_dragOffset;
    bool m_dragging = false;
};

} // namespace jiwei
