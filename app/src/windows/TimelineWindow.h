// 时间线窗口。
//
// 版式按现行设计逐项还原（数值取自版式与实机截图实测，逻辑像素）：
//   整窗 550x660（含边框，客户区约 537x631）→ 外层留白 20 → 单个滚动区承载全部内容
//   （标题行 / 添加面板 / 筛选区 / 时间线条目一起滚动，按当前设计）→ 内容列最大宽=500。
//   竖直骨架：标题行 40..72（高 32），下留白 28；筛选行 0 100..132（按钮 32）；+10 后
//   日期行 142..182（选择器 40）；下留白 20 → 首条卡片顶部 202。
//   水平骨架：内容列左 20；左侧时间轴列 24（圆点在列内居中 12，竖线在列内 x=17.5，
//   "宽=1 + 外边距=11.5 + 居中" 的实际落点）；卡片本体左边 53、右边 495。
//
// 卡片阴影：时间线条目卡片有阴影（常态 4%、悬停 8% 并上浮 2px），
// 特效不占布局。Qt 侧用 HoverCardFrame（kShadowMargin=6 的绘制余量，见 HoverEffects.h），
// 余量会占布局，因此凡卡片边缘处都按 6px 反向补偿（行间距 16→4、列右缘 495→内容列 501 等），
// 使卡片本体的位置与尺寸与完全一致。
#pragma once

#include <QDate>
#include <QHash>
#include <QPointer>
#include <QSet>
#include <QSpacerItem>
#include <QTextCursor>
#include <QWidget>

#include <functional>
#include <memory>

#include "appcontext.h"
#include "controls/AttachmentFeedback.h" // "有些文件没能挂上"那句话（与快速记录窗共用）
#include "controls/AttachmentPreviewArea.h" // 待存附件的排布（与快速记录窗共用一套，票 12）
#include "controls/RowHost.h"
#include "windows/AttachmentDrop.h" // 拖/挑进来的文件挂不挂得上（票 07）
#include "windows/AttachmentImageLoader.h" // 磁盘图片的小图在工作线程解（批量拖入不卡 UI）
#include "windows/AttachmentSaveJob.h" // 保存前的解原图 / 写 PNG 也搬进工作线程
#include "windows/AttachmentFileFacts.h" // 一轮事实表：同路径一轮只量一次（ADR-0052）
#include "windows/AttachmentFileRow.h" // 编辑卡探针数"其它文件那一行"用（票 06/08）
#include "windows/AttachmentGeometry.h" // 缩略图几何的计划态：窗口外只占位，可见才解析（P1-5）
#include "windows/AttachmentKinds.h"
#include "windows/AttachmentPipeline.h" // 待存管道：归类 / 拦截 / 落盘 / 空条目判定（票 12）
#include "windows/AttachmentRows.h" // 哪些附件成为行：估高与卡片组装共用的唯一结果（候选 03）
#include "windows/MediaCaches.h"        // 应用级共享缓存（P1-6）：窗口只拿租约与引用
#include "windows/ImageThumbnailMemo.h" // 图片缩略图的会话内备忘 + 尺寸来源（架构审查候选 1）
#include "windows/MediaFactsMemo.h" // 容器头的会话内备忘（语音那一行的时长，候选 4）
#include "windows/MissingAttachment.h" // 丢失附件的呈现口径（票 08）
#include "windows/EditSession.h" // 行内编辑会话：对象、附件、草稿与四种结束理由（架构审查候选 01）
#include "windows/TimelineRows.h"
#include "windows/VideoThumbnailMemo.h" // 会话内的抽帧备忘（票 12 从本窗口提到共用）
#include "windows/MediaPlayback.h" // 应用级播放模型：**唯一那一处**"谁在响"（票 04/07）
#include "windows/VoicePlayerRow.h"    // 卡片上的内联播放条（票 10）
#include "windows/VoiceRecordSession.h" // 录音：录音器 + 谁在录 + 时长 + 失败反馈（票 12）
#include "windows/VoiceRecording.h" // 录音的纯口径与"哪一个入口在录"（票 09）
#include "controls/TimelineTextEdit.h"
#include "windows/video_thumbs.h"

class QCloseEvent;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QTextEdit;
class QTimer;
class QVBoxLayout;

namespace jiwei
{

class DictationController;

namespace probes
{
class TimelineProbes; // 时间线窗的探针面（架构深化第八轮 / ADR-0038，见 probes/TimelineProbes.h）
} // namespace probes

class CalendarDatePicker;
class FloatingHint;
class HoverCardFrame;
class ImageStrip;
class SaveProgressOverlay;

class TimelineWindow : public QWidget
{
    Q_OBJECT

    /// 探针面是 friend（**一条声明换整册搬家**，见 ADR-0038）：它要读本窗口的行、待存列表、
    /// 编辑器、播放模型……那些都不必为探针新开公共接口。
    friend class probes::TimelineProbes;

public:
    TimelineWindow(const AppContext &context, const QString &goalId, const QString &goalTitle,
                   QWidget *parent = nullptr);
    /// 窗口关掉时把**还没落盘的录音**收拾掉（取消那一档的同一件事）：数据目录里不该多出
    /// 没人引用的录音。正在录的那一段由 `VoiceRecorder` 的析构负责收尾并删除。
    ~TimelineWindow() override;

    /// 切换正序/倒序（排序按钮与 `--debug-timeline-order` 走同一条路径）。
    void toggleSort();

    /// 调试（`--debug-dictation-timeline <报告> <wav|click> [add|edit]`，票 08）：
    /// **不开麦克风**（`wav`）或**真的点那颗按钮**（`click`）走一遍添加面板 / 编辑卡的听写，
    /// 报告按钮状态、模型状态、落进去的文字与失败档。它自己 `quit`。
    void debugDictationTimeline(const QString &source, const QString &reportPath, bool edit);

protected:
    void showEvent(QShowEvent *event) override;
    /// 窗口尺寸一变，"一行多高"就变（正文换行、缩略图排一行几张都跟着宽度）——窗口要重算。
    void resizeEvent(QResizeEvent *event) override;
    /// 保存的后台准备 / 写记录还没完时**不许关窗**：先记下"关"，等写记录那一拍回来再关。
    /// 否则用户点了保存又点关闭，会静默丢掉刚保存的那一条。
    void closeEvent(QCloseEvent *event) override;


    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;

private:
    void buildUi();
    QWidget *buildHeaderRow(QWidget *parent);
    QWidget *buildInputPanel(QWidget *parent);
    QWidget *buildFilterPanel(QWidget *parent);
    /// `rowKey` = 这一刻池子里该用的键（编辑行是**预览键**）；`storedKey` = 这一行在
    /// `m_rows` 里的**存储态键**（右键菜单 / 移除 / 重定位按它查）；`digest` = 便宜估高摘要
    /// （展开态按它查，候选 11）。三样都由 `buildRows()` 的计划算好传进来，这里**不再重算**
    /// （架构审查候选 05 / 11）。
    QWidget *buildEntryRow(const TimelineRow &row, bool editing, const QString &rowKey,
                           const QString &storedKey, quint64 digest,
                           const attachment_rows::Plan &attachmentLayout);
    QWidget *buildCardBody(const TimelineRow &row, bool editing, HoverCardFrame *card,
                           quint64 digest, const QString &storedKey,
                           const attachment_rows::Plan &attachmentLayout);
    /// 行内**编辑卡**的卡体：编辑器 + 附件区（缩略图排 + 行区）
    /// + 按钮行。
    ///
    /// 从 `buildCardBody` 里分出来（架构审查候选 3）：那一支有三百多行，与普通卡片是两件不同
    /// 的事——卡片读的是快照里那份附件，编辑卡摆的是**两种出处混排**的一批（已存 + 待存，
    /// 见 ADR-0042）；混在一个函数里，改哪一边都要穿过另一边的细节。普通卡片的正文与附件区
    /// 仍留在 `buildCardBody`。
    QWidget *buildEditCardBody(const TimelineRow &row, HoverCardFrame *card);
    /// 编辑卡的**附件区**（缩略图排 + 行区，两块都由 `AttachmentAreaView` 摆好）：已存（还留着的
    /// 那些）+ 本次新加（待存）按输入顺序混排，各包上"最多 3 行、超出的在它自己那块里滚"的容器、
    /// 按原次序挂进卡片布局（编辑卡是"干活"的一面，溢出是滚而不是收起——与卡片那一处的方言不同）。
    void appendEditAttachmentAreas(QVBoxLayout *cardLayout, QWidget *card);
    /// 按这一轮的结果重排**可见行**：把它们的 `QLayoutItem` 在布局内部换位，
    /// 全程不碰控件（不 reparent、不 hide/show、不 addWidget）——否则每行都会重绘一次，
    /// 那正是"展开方向会闪、收窄方向不闪"的来源。
    void reorderVisibleRows(const QVector<QWidget *> &orderedRows);    /// "第 n 个可见行"应当待的布局下标（从 0 数；可见行不够时返回 count()）。
    /// 重排时用它算目标位置——**隐藏行不算、也不用躲开**。
    int targetIndexForVisible(int visibleIndex) const;
    /// 布局里**可见**行的数量（隐藏的筛选掉的行不算）。
    int visibleRowCount() const;

    /// 卡片收起时**能显示几项缩略图**：一行放得下几张 × 三行（纯算式，只读容器宽度）。
    /// **探针问的是同一份**（`--card-attachments-probe` 的期望值），所以它是 static 成员而不是
    /// 文件局部函数——两处各写一份算式，改一处另一处会静默分家。
    static int collapsedThumbnailLimit(const QWidget *rowContainer);

    /// 按**存储态主键**查当前行；已不存在时返回的 `index` 为 -1。
    /// 动作回调用它取"此刻的"行，而不是建控件时捕获的那份（那些 `index` 会随增删失效）。
    ///
    /// 先查 `m_storedKeyIndex`（O(1)）；**查不到才回退**逐行扫描 `m_rows`。回退的四种情形：
    /// 这一行被当前筛选筛掉了、编辑中的行被筛掉了（它不在计划里）、这一行还没算过键
    /// （窗口外 / 计划还没建出来）、计划与索引不一致。回退是有意的正确性兜底——
    /// "查不到"不能直接当成"这一行已经不在了"。
    TimelineRow rowForKey(const QString &key) const;

    /// 这一行**此刻在池子里的身份**（`RowHost` 的键）。
    ///
    /// 与 `timelineRowKey(row)` 的区别只在**编辑中的那一行**：编辑卡渲染的是"已存附件 + 刚加
    /// 进来还没落盘的那些"，而 `m_rows` 里那一行还是编辑之前的样子——附件进不了身份，
    /// "插一张图 / 加一个视频 / 点 ✕ 删一项"就改不动键，编辑卡被当成"还是原来那一张"复用，
    /// 界面不更新。所以编辑中那一行交给纯口径 `previewRowKey()` 算（键的形与判据都在
    /// TimelineRows.h）。
    ///
    /// 与编辑会话（`EditSession`）的区别：那个是"我在编辑哪一条记录"（**存储态**身份，用来在
    /// `m_rows` 里重新定位），这个是"这一刻该用哪个控件"（含预览）。
    QString currentRowKey(const TimelineRow &row) const;

    /// 把池里**编辑形态**的行换成普通卡片（退出编辑时调）。
    ///
    /// 存在的理由：身份键说的是"哪一条数据"，**不含呈现形态**——同一条记录在编辑前后各有一张
    /// 卡，**进编辑态那一刻两者的键完全相同**（预览就是现状：一张新图都还没加、一张旧图也没删），
    /// 形态切换必须显式换控件，否则 `claim()` 会按身份把旧形态交回来。
    void retireEditingPooledRow();
    /// 同上，但**留下 `keepKey` 那一张**。
    ///
    /// 编辑卡的身份一变（插/删一张图）就会换一个新键，而宿主对"没被取用的行"只隐藏不销毁
    /// （`hideUnclaimed`）——来回插删攒下的编辑卡会各带一份缩略图一直挂到窗口关掉。
    /// 编辑卡同一时刻只该有一张，所以换键时把上一张**真的退役**掉。
    /// `keepKey` 为空 = 一张都不留（`retireEditingPooledRow()` 就是它）。
    void retireEditingPooledRowExcept(const QString &keepKey);
    /// 键对应的池内行若不是指定形态，就退役掉（进编辑时调）。
    void retirePooledRowWithShape(const QString &key, bool editingShape);

    /// 重新取数并重建列表。私有槽：接 `AppContext::watcher` 的 `dataChanged()`
    /// （构造时连一次；变更判据不在本窗口里）。
    void reload();
    /// `reload()` 的前半段：只取数、装配 `m_rows`，不碰控件。返回行数。
    /// 拆出来是为了让性能探针能分别量"取数"与"建控件"（见 `debugPerfProbe`）。
    int loadRows();
    void rebuildList();
    /// `buildRows()` 的主体：决定每一行用哪张卡（复用或新建）→ 换掉用不上的 → 挂载 → 重排。
    ///
    /// 单独拆出来的理由：这几步的**次序**是不变式的一部分（先换旧的再挂新的、先挂再重排），
    /// 而"编辑保存/取消后多出一张卡"这类缺陷全靠这条次序成立。拆开之后每一段都能单独读、
    /// 也能被探针逐段核对（`--debug-timeline-edit-probe`）。
    void buildRows();
    /// `m_editTextEdit` 指向的那张编辑卡是否仍在布局里（决定重建时要不要清掉这个指针）。
    bool layoutHoldsEditCard() const;
    void toggleInputPanel();
    void saveNewEntry();
    void startEdit(int timelineIndex);
    void saveEdit();
    void cancelEdit();
    void updateFilterStyles();
    void updateSortIcon();
    void showEntryMenu(const QPoint &globalPos, const TimelineRow &row);
    /// 把一条附件**从记录里摘掉**（右键菜单"从条目移除"那条路，票 06）。
    ///
    /// 普通卡片上的附件行没有"编辑态"可依托，所以这一步是真的写盘：按**身份键**定位那一条记录
    /// （编辑期数据可能被别处改过，位置下标会移位），用纯口径 `keptAttachmentsAfterRemoval`
    /// 算"留下来的那些"（自产的会先问一句、引用型不问），再走与保存同一个核心调用；
    /// 核心交回的自产文件照旧删掉（ADR-0032）。
    ///
    /// 票 08：附件**已经丢了**时那一项不再问确认（没有文件可删，问"文件会一起删掉"是假话），
    /// 而且这一步**不碰磁盘上的任何文件**——见 `deleteAttachmentFiles`。
    void removeAttachmentFromEntry(const QString &rowKey, const TimelineAttachment &attachment);
    /// 把一条附件**重新定位**到新位置（右键"重新定位"那条路，票 08）：走的是与保存同一个核心
    /// 调用（内容原样带回去、只把这一项的路径换掉），**一个文件都不删**——丢了的附件本来就没有
    /// 文件可删，而"移除/重定位丢失附件不碰磁盘"是这一票的验收。
    ///
    /// 编辑卡里调用时还要把编辑对象的两样跟着换（`EditSession` 的存储态身份与"还留着的"）：
    /// 附件是**行的身份**的一部分，不跟着换的话下一次"保存"按旧身份找不到这一行，
    /// 用户写的内容会连同刚修好的附件一起悄悄丢掉。
    void relocateAttachment(const QString &rowKey, const TimelineAttachment &attachment);
    /// "重新定位"要指到的新位置。正常路径是**文件对话框**（阻塞模态）；探针给了
    /// `--relocate-to` 时直接用它（离屏探针点不了对话框，判定与写盘照跑）。
    QString pickRelocatedFile(const TimelineAttachment &attachment);
    /// 这个附件的文件此刻的**事实**（在不在 + 多大；`attachmentFullPath` 解析出来的真实位置）。
    /// **唯一**碰磁盘的那一步，判定与呈现都只读它（架构审查候选 05）：
    ///   - 一轮 `updateRowWindow()` 里第一次问到时量一次，收进 `m_fileFactsRound`；
    ///   - 行控件不再自己 `new QFileInfo`——建行时把这份值传下去。
    attachment_file_facts::Facts attachmentFileFacts(const TimelineAttachment &attachment) const;
    /// 这个附件的文件此刻在不在。存在性事实的另一半，给纯口径 `missing_attachment` 用。
    bool attachmentFileExists(const TimelineAttachment &attachment) const;
    /// 上面那一条的**函数形态**：纯口径 `missing_attachment` 要的正是这个"文件在不在"的事实。
    /// 三个调用点（卡片分流、丢失指纹、探针）共用它，免得各写一个同样的 lambda。
    missing_attachment::FileExists fileExistsFact() const;
    /// 这一行此刻**画在卡片上的**附件：编辑中那一行是"留着的 + 正在预览的"，其余就是快照里那份。
    /// 呈现分流（缩略图 / 行）与丢失指纹都按它算，所以两处不会各说一套。
    QList<TimelineAttachment> displayedAttachments(const TimelineRow &row, bool editing) const;
    /// 这一行**呈现形态**里"丢了哪些附件"的那一份指纹（`jiweiRowMissing`）。
    ///
    /// 它不是数据身份（`timelineRowKey` 里没有"文件在不在"）：它的用途是让 `buildRows()` 看出
    /// "文件刚被删掉 / 刚被重新定位"，把那一行的控件换掉重建。少了它，按主键复用会把这种变化
    /// 整个吞掉——界面上什么都不发生。
    QString missingShapeOf(const TimelineRow &row, bool editing) const;

    /// 拖进来（或挑进来）的一批文件 → 挂到"添加"面板的待存列表（**拖放与按钮共用这一条尾**）。
    /// 归类、拦截与反馈走共用的待存管道（`windows/AttachmentPipeline.h`，票 12）。
    void addPendingFiles(const QStringList &files);
    /// 同上，落点是**行内编辑卡**的待存列表。
    void addEditFiles(const QStringList &files);
    /// 待存项 → 挂到 `target` 末尾、重建一次、把编辑卡的光标交还给新的编辑器。
    ///
    /// **四个入口共用这一段**（拖文件 / 挑文件 / 粘贴位图 × 添加面板 / 行内编辑卡）：
    /// "接在末尾 → 重建 → 交还光标"各写一份就会漂移，而那些漂移都是静默的。
    /// `restoreEditorFocus` = 落点是编辑卡：附件进了行的身份，这一轮会把编辑卡换成新的一张，
    /// 而用户的光标与焦点在旧那个编辑器上（不会自己跟过去）。
    void attachToList(const QList<PendingAttachment> &pending, QList<PendingAttachment> &target,
                      bool restoreEditorFocus);

    /// 保存前的**后台准备**（解原图 + 写 PNG）：完成后回到 UI 线程写记录。
    /// 忙碌位 `m_savingAttachments` 期间禁用输入卡 / 编辑卡并拦住重复保存、删除与拖入。
    void beginSavePending(const QList<PendingAttachment> &pending,
                          std::function<void(const attachment_pipeline::ResolveResult &)> done);
    void setSavingAttachments(bool saving);
    bool isSavingAttachments() const { return m_savingAttachments; }

    /// 待存图片的**后台小图**：只对"磁盘来源、还没解出小图"的项起任务。
    /// 结果回到 `applyPendingPreview()`，按 token 找当前那一项（用户可能已经删了前面的）。
    void loadPendingPreviews(const QList<PendingAttachment> &pending);
    /// 小图回来：更新**手上那份列表**里对应项，再只换预览里的那一格（不整排重建）。
    void applyPendingPreview(quint64 token, const QImage &preview);
    /// 小图解不开（头过了、像素失败）：把那一项撤掉并走"被拒"那句反馈——不留下坏占位。
    void rejectPendingPreview(quint64 token, const QString &path);

    /// 从待存列表里**删掉一项**（点 ✕ / 右键"从条目移除"都走它）——只改手上那份列表，
    /// 重建由调用方做（与"改完再 `rebuildList()`"这条既有写法一致）。
    ///
    /// 判定与"自产且已落盘的先问一句、随后把文件删掉"都在共用的待存管道里
    /// （`attachment_pipeline::removePendingFromList`，票 12）；这里只把"弹一次确认框"作为
    /// `confirm` 传进去——探针抑制模态框时按"点了确认"走（它点不了框，但那条判定与随后的
    /// 删文件照跑）。
    bool removePendingAttachment(QList<PendingAttachment> &target, int index);
    /// 添加面板缩略图的 ✕：`key` 是**待存项的稳定键**（`pendingAttachmentKey`，候选 05b）。
    /// 现场换算下标 → 走上面那条删除规矩 → 只让预览拆掉那一格（`removePending`），
    /// 不再整排 `setPending()`。返回"真的删了"（用户取消 = false）。
    bool removePendingFromPanel(const QString &key);
    /// 编辑卡里**移除一项已存附件**（四个落点共用：缩略图的 ✕、丢了的行、播放条、其它文件行）。
    ///
    /// 自产且文件还在的先问一句（它的文件会跟着没），引用型与**已经丢了**的不问（ADR-0032 /
    /// 票 08：没有文件可删，问那句话是假话）——判定在纯口径 `keptAttachmentsAfterRemoval` 里。
    ///
    /// **这一步先不动盘上那条记录**：真正落盘在"保存"那一步（`saveEdit` 交回的"要清哪些文件"），
    /// 用户点"取消"退出编辑时条目与文件都该是原样。改完手上那份列表就重建一次——附件是行的
    /// 身份，下一轮 `buildRows()` 会换一张编辑卡（与缩略图 ✕ 的既有语义一致）。
    void removeKeptAttachment(const TimelineAttachment &attachment);

    // ---- 语音内联播放（票 10 / 票 04 收成应用级）：**唯一那一处**"谁在响" ----
    //
    // 为什么不在窗口上建模型：卡片会被复用、被退役（RowHost 按身份键换行、行那一块清场时
    // 把行 `deleteLater`），播放状态住在行里就随行一起没了；而"同一时刻只有一条在响"若散在
    // N 个行里就要两两对账。决定票 07 又把模型提到 `AppContext`：窗口只订阅同一个指针，
    // 关**起播窗**才停（`m_playbackOwner`）。详见 `windows/MediaPlayback.h` 的文件头。

    /// 应用级播放模型（`AppContext` 持有；窗口只拿指针）。
    media_playback::MediaPlayback &playback() const { return *m_context.playback; }
    /// 这一扇窗的起播身份：关窗时只停自己起的那一条（决定票 07 第 4 条）。
    media_playback::MediaPlaybackOwner *playbackOwner() { return &m_playbackOwner; }

    /// 现在在响的那一条**还在数据里吗**：不在了就停下（删掉那条记录之后不该还听得见）。
    /// 每次 `reload()` 之后调一次。
    void keepPlayingOnlyIfStillReferenced();

    // ---- 录音（票 09 / 票 12 收成 `VoiceRecordSession`）：两个入口共用**一个**录音器 ----
    //
    // 窗口只负责"录完的那一项落到哪一份待存列表上"（`attachRecordedVoice`）；录音器、谁在录、
    // 已录时长、失败那句话与那次反馈、"点了保存但还在录"的补跑都在 `windows/VoiceRecordSession.h`
    // 那一处（快速记录窗用的是同一个类，所以两个窗口的录音行为不可能分家）。

    /// 录完的那一项语音附件落到**按下录音的那一处**（添加面板 / 编辑卡的待存列表）。
    ///
    /// `point` 由会话**显式**传进来（不是读"现在谁在录"）：收尾是异步的，而收尾处理器一进来就把
    /// 那个状态清掉了——读它的话会走到 `None` 那一支，把刚录好的文件当成"没有主人的孤儿"删掉
    /// （实测：`afterStop files=0`、待存列表里一项都没有）。
    void attachRecordedVoice(voice_recording::EntryPoint point, const QString &relativePath);

    // ---- 听写（票 03 / C4）：窗口级编排 + 两个入口（添加面板 / 行内编辑卡）----
    void wireDictation(TimelineTextEdit *edit);
    void startDictation(TimelineTextEdit *edit);
    void stopDictation();
    void refreshDictationButtons();
    /// 听写提示的就地落点：编辑卡挪到底排（框内操作带已收回），其余仍写在输入框里。
    void showDictationHint(TimelineTextEdit *edit, const QString &text);

    /// 被拒的文件 → 记下"最近一次"并给可见反馈（**唯一落点**：拖放与文件对话框两条路都走它）。
    ///
    /// 反馈文案由纯口径 `attachment_drop::rejectionText` 给（"哪个文件、为什么"），
    /// 这里只负责把它弹出来——探针抑制模态框时那句话仍然记在 `m_lastRejectionText` 里。
    void reportRejectedFiles(const QVector<attachment_drop::RejectedFile> &rejected);
    /// 打开文件对话框挑附件（图片 / 视频 / 其它文件，**可多选、可混合格式**）。取消返回空列表。
    QStringList pickAttachmentFiles();
    /// 把写会话交回的"要清哪些文件"（`MutationResult::removedAttachments`，**只含自产**）逐个删掉。
    /// 交回的清单已经过核心的两条判据（自产 + 整棵树里没人再指着），所以这里不判来源。
    ///
    /// 票 08：**文件不在就跳过**——"移除一个已经丢了的附件不碰磁盘上的任何文件"是这一票的
    /// 验收，而这句话在这里落成一条显式判据（`QFile::remove` 对不存在的路径本来就是空操作，
    /// 写出来是为了让"什么都不删"看得见）。
    void deleteAttachmentFiles(const QList<TimelineAttachment> &cleanable);

    const AppContext &m_context;
    QString m_goalId;
    QString m_goalTitle;

    QList<TimelineRow> m_rows;
    bool m_descending = true;
    int m_filterType = kAllKinds; // kAllKinds=全部，否则是 TimelineKind 的编号
    QString m_search;
    QDate m_startDate;
    QDate m_endDate;
    QPushButton *m_resetButton = nullptr; // 时间段"重置"（--debug-reset-probe 复现闪窗用）

    // 添加面板状态（_pendingImages / 时间线输入框）
    TimelineTextEdit *m_inputEdit = nullptr;
    /// 待存附件的**排布**（缩略图排 + 语音播放条 + 其它文件行）：与快速记录窗**同一个控件**
    /// （`controls/AttachmentPreviewArea.h`，票 12）——"排布与时间线添加面板一致"因此不是靠自觉，
    /// 而是靠只有这一份实现。
    AttachmentPreviewArea *m_inputPreview = nullptr;
    /// 待存附件（**顺序 = 添加顺序**，规格第 15 条）：图片带位图（还没落盘），
    /// 视频/其它文件是引用型（只记原路径，规格第 3 条 / ADR-0032）。
    /// 合成一个列表而不是"图片表 + 视频表"：两个列表会丢掉"一次挑进来的顺序"。
    QList<PendingAttachment> m_pendingAttachments;
    /// 磁盘图片的后台小图解码（添加面板与编辑卡共用一个：同一个窗口同一时间只开一个入口）。
    AttachmentImageLoader *m_imageLoader = nullptr;
    /// 保存前的后台准备（解原图 + 写 PNG）；`m_savingAttachments` 期间界面只读。
    AttachmentSaveJob *m_saveJob = nullptr;
    /// 保存期间的圆环进度（替代等待光标；按图片数推进，不是无限转圈）。
    SaveProgressOverlay *m_saveOverlay = nullptr;
    /// 首屏取数那一小段（标题/筛选已上屏、行还没建）：列表区中央一句"正在加载时间线…"。
    QLabel *m_loadingLabel = nullptr;
    bool m_savingAttachments = false;
    bool m_closeAfterSave = false;
    /// 首次 `reload()` 还没跑：窗口先上屏（标题 / 筛选 / 背景），再取数建行，
    /// 数据多时不会出现"整窗空白一直到首帧画完"。
    bool m_initialLoadPending = false;
    /// **展开全文**的那些行（按**便宜估高摘要** `RowPlan::cheapDigest` 记）：正文超过 4 行时
    /// 收起，用户点「展开全文」就把这一条记进来（卡片重建 / 切筛选 / 搜索之后仍展开）。
    ///
    /// **不按 `timelineRowKey` 记**（架构审查候选 11）：只要展开过一张卡，那个 QString 集合就
    /// 逼着 `ensureRowTops()` 为整份计划（20k 行）各造一把"正文 + 附件路径"的键，仅为查
    /// "这一行展开没有"。摘要本来就是每行已有的一份 `quint64`（ADR-0149），QSet<quint64>
    /// 的查找是 O(1)，窗口外的行因此不必造字符串。
    ///
    /// **等价口径**：摘要相同 = 行内容 + 时间戳 + 分类 + 附件（顺序与路径）相同，与
    /// `m_cheapHeightCache` 完全一致。两条内容完全相同的记录因此共享展开态；64 位摘要碰巧
    /// 相同的两行也一样（概率可以忽略，后果只是"另一条也展开"）。这不是新的身份口径——
    /// `timelineRowKey` 同样不含 id / 行下标。需要**真正的存储态身份**的地方（右键 / 编辑 /
    /// 移除 / 菜单）仍按需 `ensurePlanKeys()`，与本集合无关。
    QSet<quint64> m_expandedCards;
    /// **展开附件**的那些行（与上面同一份摘要键）：附件区收起时缩略图区与行区**各最多 3 行**，
    /// 超出的收起来，末尾给一行「展开更多（还有 N 项）」；用户点一次就把这一条记进来
    /// （卡片重建之后仍展开）。与 `m_expandedCards` 分成两份：两处开关各管各的。
    QSet<quint64> m_expandedAttachments;
    /// 最近一次"被拒"反馈的**那批文件**与**那段话**（票 07）。
    ///
    /// 界面只把那段话弹出来；探针读这两样：模态框在离屏探针里点不了（抑制了），
    /// 而"哪个文件、哪一档理由、会说什么"必须能被机器核对（`--debug-timeline-drop`）。
    QVector<attachment_drop::RejectedFile> m_lastRejected;
    QString m_lastRejectionText;
    /// 探针专用：抑制模态框——"有些文件没能挂上"那一次，以及"重新定位没写成"那一次。
    /// **判定与文案照跑**（与 `AttachmentFileRow::debugSetSuppressSystemActions` 同一手法：
    /// 抑制的是动作，不是判定）；离屏探针点不了模态框，弹出来会把进程挂住。
    bool m_suppressModals = false;
    /// 探针专用（`--relocate-to <路径>`）："重新定位"要指到的新位置。非空时 `pickRelocatedFile`
    /// 直接用它、不弹文件对话框（阻塞模态在离屏探针里点不了），用完即清。
    QString m_probeRelocatePath;
    QComboBox *m_typeCombo = nullptr;

    // 编辑状态（_editingEntry / _editingNewImages）：对象 / 存储态身份 / 留下的已存附件 /
    // 本次待存项 / 编辑器守卫都归它（见 `windows/EditSession.h`，架构审查候选 01）。
    EditSession m_edit;
    /// 编辑卡上**此刻那一个**编辑器（重建时由 `buildEditCardBody` 重新赋值）。
    /// 草稿的守卫副本归 `m_edit` 所有：换卡时它还在（保住用户已输入的文字），会话结束时才清。
    TimelineTextEdit *m_editTextEdit = nullptr;
    /// **应用级媒体缓存的租约**（P1-6）：窗口活着就拿着；最后一个窗口关掉时 `MediaCaches`
    /// 析构，图片/视频/容器头缓存真的释放。下面是三份备忘的引用，读写点与从前逐字相同。
    std::shared_ptr<MediaCaches> m_mediaCacheLease;
    /// 视频抽帧的**会话内备忘**（`windows/VideoThumbnailMemo.h`，票 12 把它提到共用）：
    /// 绝对路径 →（**缩略图那一档的**一帧 + 时长），同一个视频在一次会话里只解一次。
    /// 真解码器在构造时注入（`grabVideoThumbnail`）——备忘本身不绑 QtMultimedia，所以它可单测。
    /// **文件不见了不走这里**（票 08）：它根本不会走到抽帧——`missing_attachment` 已经把它画成
    /// 一行"文件找不到了"（缩略图那一支只收文件还在的视频）。
    VideoThumbnailMemo &m_videoThumbs;
    /// 图片缩略图的**会话内备忘 + 尺寸来源**（`windows/ImageThumbnailMemo.h`，架构审查候选 1）：
    /// 绝对路径 →（原图尺寸 / 解出来的缩略图）。卡片是**同步构建**的，要用尺寸当场定下几何；
    /// 尺寸只读文件头，于是"摆"不再需要像素——**收起时藏起来的那些图片因此一次都不解码**
    /// （像素等到第一次绘制才要，见 `EntryImageThumb` 的懒解档）。
    ImageThumbnailMemo &m_imageThumbs;
    /// 媒体事实（容器头）的**会话内备忘**（`windows/MediaFactsMemo.h`，架构审查候选 4）：
    /// 绝对路径 →（时长 / 显示尺寸）。语音那一行建出来时要时长、播放模型换到一条时又要一次
    /// ——两处都问它，所以同一段音频在一次会话里只读一次容器头。窗口级（与上面那两份一致）。
    media_facts::MediaFactsMemo &m_mediaFacts;
    /// **本轮"文件事实"**（`exists` + `size`；ADR-0052 的一轮表，架构审查候选 05 把大小也收进来）：
    /// 一轮 `updateRowWindow()` 里，"丢失指纹"（每个池行、每个建出来的行）、"建行"与附件行
    /// 各会问同一批附件一遍——同一份事实一轮收在这里、所有读法共用，**包括行控件**。
    /// **作用域是一轮，不是会话**：出轮即清（文件刚被删 / 刚被重新定位，下一轮就该看见；跨轮缓存
    /// 会把"丢失"拖旧，而那正是这一层要消灭的静默——与缩略图那几份备忘的取舍刻意不同）。
    /// `mutable`：读它的 `attachmentFileFacts` / `attachmentFileExists` / `missingShapeOf` 都是 const。
    mutable attachment_file_facts::RoundFacts m_fileFactsRound;
    /// 现在在某一轮里吗（不在轮里就不缓存——那几处调用是单发的一次判定）。

    // ---- 录音（票 09 / 票 12 收成一处）----
    /// **窗口级的录音会话**：唯一的录音器（两个入口共用：系统默认麦克风只有一个）、"谁在录"、
    /// 已录时长、"点了保存但还在录"的补跑、失败那句话与那次反馈——全在
    /// `windows/VoiceRecordSession.h` 那一处（快速记录窗用的是同一个类，行为因此不会分家）。
    ///
    /// 它是成员但 **QObject 的 parent 是空**：parent 设成窗口的话，窗口的 `~QObject` 会在成员
    /// 已经析构之后再去 delete 它（见那个文件头）。
    VoiceRecordSession m_voice;

    // ---- 语音内联播放（票 10 / 票 04）----
    /// 这一扇窗的起播身份（模型只记指针；关窗时 `stopIfOwner(&m_playbackOwner)`）。
    media_playback::MediaPlaybackOwner m_playbackOwner;

    // ---- 听写（票 03）：窗口级会话（麦克风由 microphone::Registry 跨窗口仲裁）----
    /// 听写：窗口级编排（采集 + 会话 + 锚点/插入 + 提示回调；C4）。
    std::unique_ptr<DictationController> m_dictation;
    /// 添加面板底排那颗听写按钮 / 它上方 4 秒消失的提示（框内那颗已让位）。
    QPointer<DictationButton> m_inputDictationButton;
    QPointer<FloatingHint> m_inputHint;
    /// 编辑卡底排那颗听写按钮 / 它上方 4 秒消失的提示（框内那颗已让位）。
    QPointer<DictationButton> m_editDictationButton;
    QPointer<FloatingHint> m_editHint;

    /// 编辑态的两颗按钮：探针点它们（与用户点击完全同一条路径），不在探针里另写保存逻辑。
    QPushButton *m_editCancelButton = nullptr;
    QPushButton *m_editSaveButton = nullptr;

    QWidget *m_titleLabel = nullptr; // TimelineTitle（自绘：24px 粗体 + 省略号）
    QPushButton *m_sortButton = nullptr;
    QPushButton *m_addButton = nullptr;
    QWidget *m_inputPanel = nullptr;
    QLineEdit *m_searchEdit = nullptr;
    /// 筛选按钮：全部 + 四类（定义在 .cpp 的 kFilterButtonCount）。
    QPushButton *m_filterButtons[5] = {};
    CalendarDatePicker *m_startPicker = nullptr;
    CalendarDatePicker *m_endPicker = nullptr;
    QScrollArea *m_scroll = nullptr;
    QWidget *m_listContainer = nullptr;
    QVBoxLayout *m_listLayout = nullptr;
    /// 条目行的宿主：清场/停绘/滚动位置恢复都在它里面（controls/RowHost.h）。
    /// 键 = `currentRowKey(row)`（时间戳+分类+内容+附件），所以**加/删一条只动那一条**。
    RowHost m_rowHost;

    // ---- 只建屏幕上的行（架构审查候选 2；纯口径见 windows/RowWindow.h）----
    //
    // `buildRows()` 从前把**整条**时间线的行一次性建出来（400 行约 291 ms，而屏幕只看得见六行）。
    // 现在：一轮的**计划**（筛选/排序之后、每行的身份 / 形态 / 高度）一次定下来，然后只建
    // **与视口相交的那几行**（上下各留一段余量），窗口外的行**不建控件**、由上下两个空档占住
    // 那部分高度——总高因此逐像素不变（`row_window::compute` 的算术，有测试）。
    //
    // **行高**由 `windows/RowHeight.h` 的口径算：正文（纯，精确）+ 缩略图（按最大项估，
    // **保守**：只会把行估得更高，于是滚动范围偏长一点，绝不会短到"滚不到内容"）+
    // 附件行（44/行）。**已经建出来的行直接量它的真实高度**，所以滚过去的那些是精确的；
    // 只有"从没建过"的行是估的。
    //
    // 三条边界：
    //   - **读不出几何的视频/丢失视频不再强制整条时间线都建**（P1-5）：计划阶段只记
    //     "这一项还没解析"，估高按固定占位；真正可见时卡片照旧抽帧/校正，下一轮用控件真实
    //     高度补齐。窗口外因此不再留几百个隐藏行控件；
    //   - **行数少于阈值时整列照旧全建**（`kWindowFromRowCount`）：小列表（包括所有夹具）走的是
    //     与从前**逐字相同**的那条路，所以既有探针与脚本的数字一个都不动；
    //   - **编辑中那一行不参与窗口**：它是"就地改一条"，把它藏起来用户就没法编辑了。
    struct RowPlan
    {
        /// 这一行在 `m_rows` 里的**位置**（不是 `TimelineRow::index`：那个是核心的存储下标，
        /// 增删后与界面列表位置不是同一回事）。
        ///
        /// 计划不再复制整行（正文 + 附件列表）：20k 行时那份副本是每轮重建里最大的一笔
        /// 分配与拷贝。行数据只留在 `m_rows` 一处，计划只记位置；增删时 `applyMutationResult`
        /// 会把受影响的位置一起挪。`rowOf()` 是唯一的读法。
        int rowPosition = -1;
        bool editing = false;
        /// **存储态身份**（`timelineRowKey(row)`）：这一行在 `m_rows` 里的键。右键菜单、
        /// 移除/重定位附件、编辑会话的存储态身份定位都按它查；编辑卡的预览不改变它。
        ///
        /// 键**按需算一次**（`ensurePlanKeys()`）：窗口外的行这一轮根本不建控件，也就不必为
        /// 它造一个 20k 行的 QString（那是候选 05 的量里的大头）。算过之后 `keysReady` 为真，
        /// 同一份计划里不会再算第二遍。
        QString storedKey;
        /// 这一刻池子里该用的身份（`currentRowKey(row)`）：**非编辑行与 `storedKey` 是同一份**
        /// （同一把 QString，只算一次）；编辑行是"正在预览的附件"那份 `previewRowKey()`。
        ///
        /// 两把键**不能混用**：拿预览键去 `m_rows` 里查会查不到（那些附件还没落盘），
        /// 拿存储态键去 RowHost 里查则看不出编辑卡附件的变化。展开态不在这两把键里
        /// （见 `m_expandedCards`：它按 `cheapDigest` 记）。
        QString key;
        /// 这一行的两把键已经算过了（`ensurePlanKeys()` 的幂等标记）。
        bool keysReady = false;
        /// **附件里哪些成为行**的唯一结果（架构审查候选 03，`windows/AttachmentRows.h`）：
        /// 缩略图排（含几何状态 / 本体尺寸）与附件行下标都在这里。
        ///
        /// 计划阶段只按类别占位（`deferred`），窗口外的行不读盘；进入窗口后才按本轮文件事实
        /// 重算（`resolved`：丢了的、图片头 / 视频容器头读不出的一律成行）。估高与卡片组装
        /// 都只读这一份，不再各自推导。
        attachment_rows::Plan attachmentLayout;
        /// 这一行的缩略图是否已经解析过（窗口外保持 false；同一份计划只解析一次）。
        bool attachmentsResolved = false;
        /// 缩略图几何的指纹（状态 + 本体尺寸）：精确行高缓存靠它判断"尺寸变没变"。
        quint64 geometrySignature = 0;
        /// 这一行的**便宜估高**（不跑 `QTextLayout`；见 `cheapRowHeight`）。计划重建时回到 -1；
        /// 滚动时直接复用它，所以滚动仍然是 O(窗口里的行数)。
        int stableHeight = -1;
        /// 便宜估高的**跨计划缓存键**：行内容 + 时间戳 + 分类 + 附件（顺序与路径）的 64 位摘要。
        /// 只用来复用"窗口外那一档"的估高；不含行下标（增删会让下标整批移位），也不含展开态
        /// （那两档单独比对）。见 `m_cheapHeightCache`。
        quint64 cheapDigest = 0;
    };
    /// 每行（按 `m_rows` 位置）的**便宜估高摘要**，`0` = 还没算过（惰性填）。
    ///
    /// 摘要只由行内容 + 时间戳 + 分类 + 附件决定，搜索/切筛选/改排序都不变；把它从
    /// `makePlanForRow()` 里挪出来缓存，20k 行每次重建少算一遍 `qHash(正文)`（实测约
    /// 1.7ms）。`reload()` 重置、单行补丁只把动过的那一格清回 0。
    QVector<quint64> m_rowCheapDigests;
    /// 本轮计划（顺序 = 显示顺序）。窗口每次变化都读它，不重新筛/排。
    QList<RowPlan> m_rowPlan;
    /// 这一份计划是否**轻到可以整列全建**（ADR-0080）：每次 `buildRows()` 重算一次，
    /// 之后 `windowsRows()` 只读它——滚动路径上不再扫计划数附件。
    bool m_planFitsFullBuild = false;
    /// **行下标（`TimelineRow::index`）→ 计划下标**：退役窗口外的池行时只遍历池子
    /// （约一屏），按控件上记的行下标找回它在计划里的位置。**不依赖身份键**——所以窗口外
    /// 那些还没算键的行也能正确退役（候选 05 把键改成按需计算之后，这一条必须成立）。
    ///
    /// `TimelineRow::index` 在增删之后会整批移位，所以控件上的那份可能过期；退役循环会拿
    /// 它在计划里的键与池里的键对一次，**对不上就这一轮回退全量算键**（见 `updateRowWindow`）。
    /// **按 `TimelineRow::index` 直接寻址**（核心给的是 0..N-1 的存储下标）：`-1` = 不在
    /// 当前计划里。以前是 `QHash<int,int>`，每轮重建要插 N 个节点；改成数组后 20k 行的
    /// 建表从约 0.5ms 降到几十微秒，滚动退役那一侧也少一次哈希查找。
    QVector<int> m_planIndexByRow;
    /// **存储态键 → 计划下标**（架构审查候选 05）：右键 / 移除 / 重定位按身份查行时是 O(1)
    /// 的哈希查找，不再扫 `m_rows` 为每一行重算键。
    ///
    /// 它只收**键已经算过的行**（这一轮真的建过/要建的那些）。查不到时 `rowForKey()`
    /// **回退**到线性扫描：键被筛掉 / 编辑行被筛掉 / 这一行还没算过键 / 计划还没建出来——
    /// 这几种情形下宁可多花一次 O(n)，也不能把"这一行已经不在了"误判成"还在"。
    QHash<QString, int> m_storedKeyIndex;
    /// 每行的**顶**（前缀和，含行距）。每份计划/宽度算一次，滚动时用二分找窗口——
    /// 这是 P1-4（ADR-0058）把滚动从 O(N) 降到 O(log N) 的那份账。
    QVector<int> m_rowTops;
    int m_rowTopsGeneration = -1;
    int m_rowTopsWidth = -1;
    /// **编辑中的行**：它即使不在窗口里也要建出来（否则"就地改一条"被藏起来就没法编辑）。
    /// 这是现在唯一必须建在窗口外的行；坏视频已不再进这里（P1-5）。单独记下标，避免为它们
    /// 再扫全表。
    QVector<int> m_alwaysBuildRows;
    /// 计划的总高（= 最后一行底 + 行距们），空档与探针都用它。
    int m_rowPlanTotalHeight = 0;
    /// **本计划的稳定总高**：第一次摆窗口时按"便宜估计"算一次，之后滚动只在这里面挪空档。
    /// 可见行实际比便宜估计高/矮的差额由下空档吸收——否则滚动时滚动范围会一路缩短，
    /// 用户看到的是内容跳。换宽度/换计划时重置（见 `m_rowTopsWidth`）。
    int m_rowPlanStableHeight = -1;
    /// 窗口外的行**不建控件**：它们的高度由这两个空档占住（0 = 不摆）。
    QSpacerItem *m_topSpacer = nullptr;
    QSpacerItem *m_bottomSpacer = nullptr;
    /// 窗口重算期间不重入（滚动位置一变**合并到下一帧**再重算，见 `scheduleScrollUpdate`）。
    bool m_updatingWindow = false;
    /// 探针：这一轮**建出来了几行**（"只建屏幕上的行"的判据：它应当远小于 `rows=`）。
    int m_lastBuiltRowCount = 0;
    /// 探针：这一轮计划里有几行。
    int m_lastPlannedRowCount = 0;
    /// 探针：`updateRowWindow()` 真跑了几次——滚动合并的判据（一串滚动事件只该让它 +1，
    /// 见 ADR-0079）。
    int m_rowWindowUpdates = 0;
    /// 探针：`estimatedRowHeight` **真算**了几次（没命中缓存；架构审查候选 2 的判据）。
    /// 从窗口构造起就数，所以**第一次铺开**那一刻的数也看得到——探针那册（ADR-0038 的仪表）是
    /// 挂上窗口之后才建的，而窗口在 show 时就铺过一次了；计数住在这里才不会漏掉那一次。
    /// 滚动一格格走时它不该再涨——涨了就是又为窗口外的行重排了一遍正文。
    int m_estimatedHeightComputes = 0;
    /// 探针：文件事实（`QFileInfo` 的存在性 + 大小）真问了几次盘（本轮表未命中 + 轮外直问；
    /// 架构审查候选 4 / 05）。判据：一轮里同一个位置只该问一次，与它挂在几行 / 几个附件上、
    /// 以及附件行有没有被建出来无关。字段名保留 `fileExistsStats`（探针报告与脚本读它）。
    mutable int m_fileExistsStats = 0;
    /// 探针（架构审查候选 05）：`rowForKey()` 为定位一行**重算**了几把身份键。
    /// 索引命中 = **0**（一次哈希查找）；走到回退扫描时每个候选一把——所以这个数直接钉住
    /// "一次右键不随行数增长"。探针在每轮重建后合成一次存储态查找，把这两个数写进报告。
    mutable int m_rowForKeyKeyComputes = 0;
    /// 探针：`rowForKey()` 走到回退扫描的次数（0 = 全部命中索引）。
    mutable int m_rowForKeyFallbacks = 0;

    // ---- 探针：一次重建的分段耗时（`--debug-timeline-perf`；ADR-0046/0050 的后续）----
    //
    // 为什么要有：`widgetsMicrosPerRound` 在行窗口落地之后**已经不再主要是"建控件"**——
    // 第二轮起 `builtRows=0`，但 20k 行仍要几百毫秒。那笔钱花在计划（筛/排、身份键、附件尺寸）
    // 与估高（每行两次 `QTextLayout`）上；不拆开就只能靠猜。
    //
    // **只在探针把 `active` 打开时累加**：生产路径里每个分段只有一次 `if (active)`。
    struct PerfPhases
    {
        bool active = false;
        // ---- 取数（loadRows）的四段：打开时间线/重载时付一次 ----
        qint64 loadGoalsNs = 0;     // openForWrite(): goals.json 整份解析
        qint64 timelineQueryNs = 0; // jiwei_timeline_query（借用视图，O(1)）
        qint64 timelineRowsNs = 0;  // 行批次 + 附件列批次（FFI）
        qint64 qtRowsNs = 0;        // 借用视图 → TimelineRow / QString
        qint64 planNs = 0;       // buildRows() 的整个计划阶段（含下面的筛/排、键、附件）
        qint64 filterSortNs = 0; // visibleTimelineRows()
        qint64 keyNs = 0;        // 每行的身份键（存储态 + 编辑行预览键）
        /// 这一轮**按需算了几把键**（架构审查候选 05）：非编辑行 1 把、编辑行 2 把
        /// （存储态 + 预览）。窗口外的行不算；展开态**不会**再让它退化成整份计划
        /// （候选 11：展开集合按 `cheapDigest` 查），只有行下标移位的兜底才会。
        int keyComputes = 0;
        /// 这一轮展开态集合命中了几次（候选 11）。展开一张卡后应当只有那几行命中，
        /// 而不是为整份计划造键；探针用它确认查找的是 `QSet<quint64>`。
        /// `mutable`：查展开态的 `rowExpandedForEstimate()` / `rowTextExpandedForEstimate()`
        /// 都是 const（估高那一侧要读计划），但计数器仍要在其中累加。
        mutable int expandedSetHits = 0;
        qint64 attachmentNs = 0; // 每行附件的计划分类（只放占位；读盘在可见时）
        qint64 planDigestNs = 0; // 便宜估高的跨计划缓存键
        qint64 planIndexNs = 0;  // 行下标 → 计划下标
        qint64 estimateNs = 0;   // estimatedRowHeight() 的**真算**那几次（两次 QTextLayout）
        qint64 cheapEstimateNs = 0; // cheapRowHeight()（窗口外的行，不跑 QTextLayout）
        qint64 rowWindowNs = 0;  // row_window::compute()
        qint64 claimNs = 0;      // 这一轮取用/新建行（含 retire / stale / build）
        qint64 retireNs = 0;     // 其中窗口外旧行的 retireNow（P1-7 拆 claim）
        qint64 staleNs = 0;      // 其中形态/丢失指纹判断与换卡（P1-7 拆 claim）
        qint64 buildNs = 0;      // 其中真正新建控件的 buildEntryRow()（P1-7 拆卡片成本）
        qint64 showNs = 0;       // 其中把行 display()（首次上屏会触发布局）
        qint64 mountNs = 0;      // hideUnclaimed + reorderVisibleRows
        qint64 previewNs = 0;    // 待存预览刷新
        qint64 windowNs = 0;     // updateRowWindow() 整个函数
    };
    PerfPhases m_perf;

    /// 重算窗口并建那几行（`buildRows()` 与滚动/尺寸变化都走它）。
    void updateRowWindow();

    // ---- 写完只补一行（架构审查候选 03）----
    //
    // 写会话已经把"受影响的那一行"交回来了（`MutationResult::timelineChange` /
    // `timelineIndex` / `timelineEntry`），并且核对过调用点给的基线指纹
    // （`timelineBaseMatched`）。对得上就只改 `m_rows` 的这一条、只补计划里的这一项，
    // 不读盘、不重排整份计划；对不上（别处写过、或调用点没给基线）返回 false，
    // 调用方回落到整份 `reload()`——正确性优先。
    bool applyMutationResult(const MutationResult &result);
    /// 当前的筛选条件（`buildRows()` 与单行补丁共用这一份）。
    TimelineFilter currentFilter() const;
    /// `m_rows` 里的一行 → RowPlan（含附件分类；与 `buildRows()` 里那一份同源）。
    /// 参数是**位置**（`m_rows` 的下标），不是 `TimelineRow::index`。
    RowPlan makePlanForRow(int rowPosition);
    /// 计划读行数据的唯一入口（计划只记 `rowPosition`，不持有整行副本）。
    const TimelineRow &rowOf(const RowPlan &plan) const;
    /// 计划里 `TimelineRow::index` 对应的下标；没有返回 -1。
    int planIndexForRow(int rowIndex) const;
    /// 把 `m_rows` 里第 `rowPosition` 行按当前排序插进计划的位置
    /// （稳定排序：时间戳相同按存储下标）。
    int insertionPlanIndexFor(int rowPosition) const;
    /// 补丁之后重建三张派生表（行下标 → 计划下标 / 存储键索引 / 必须建的行）。
    void rebuildPlanIndexes();
    /// 滚动条动了一下：**只记待办并启合并表**，真正那一遍由 `updateRowWindow()` 跑
    /// （拖动时一秒上百个 `valueChanged`，逐次同步重算会把滚动条本身拖住，见 ADR-0079）。
    void scheduleScrollUpdate();
    /// 立刻落定挂起的那一次滚动更新（探针要在同一拍里量它，不能干等 16ms）。
    void flushScrollUpdate();
    /// **正文那一列的宽度**：估高与它的缓存键共用这一份（`m_listContainer` 的宽度折算——容器
    /// 宽度为 0 时按设计宽度，与 `collapsedThumbnailLimit` 同一条）。
    int estimatedContentWidth() const;
    /// 按口径**精确**估一行的高度（两次 `QTextLayout`）。现在只给"这一轮要建出来的行"与小列表用；
    /// 窗口外的行走 `cheapRowHeight()`。
    ///
    /// `contentWidth` 与 `expanded` 由调用方算好传进来，缓存键里还有正文展开态与附件形状——
    /// 它自己不再回头去读窗口状态，两处各读一次就会分家（缓存说"没变"、算式却按另一个值算）。
    int estimatedRowHeight(const RowPlan &plan, int contentWidth, bool expanded) const;
    /// **便宜的**行高：正文那一段不跑 `QTextLayout`（见 `row_height::approximateTextHeight`），
    /// 只给窗口外那些行用。精确值在它们进入窗口/被建出来时再补上。
    int cheapRowHeight(const RowPlan &plan, int contentWidth, bool expanded) const;
    /// 正文高度之外的那一块（缩略图排 + 附件行 + 展开链接）——精确与便宜两档共用，避免
    /// 两处加法漂移。
    int rowHeightFromText(const RowPlan &plan, int textHeight, int contentWidth, bool expanded) const;
    /// **可见行的附件分类**（P1-5 / 候选 03）：只对进入窗口的行读图片文件头 / 视频
    /// 容器头，调 `attachment_rows::resolved()` 一次算出缩略图排与附件行——文件不在、
    /// 坏图片（头读不出）成行；坏视频仍留在缩略图排，用固定 16:9 兜底（ADR-0059）。
    /// 同一份计划只解析一次（`attachmentsResolved`），会话内备忘保证重新解析不产生新的
    /// 文件 I/O。
    void resolvePlanAttachments(RowPlan &plan);
    /// 一项附件的缩略图事实（存在性 + 是否读得出几何 + 本体尺寸）：`resolvePlanAttachments()`
    /// 与编辑卡建行前共用。**只在可见行 / 编辑卡这一档调用**（窗口外不读盘）。
    ///
    /// `file` 是调用方已经量好的本轮文件事实——存在性不重复问盘（ADR-0052），大小也顺手带着。
    attachment_rows::Facts attachmentGeometryFacts(const TimelineAttachment &attachment,
                                                   const attachment_file_facts::Facts &file,
                                                   const QSize &box) const;
    /// 这一行的**正文**展开没有（`m_expandedCards`；与附件展开是两份状态）。按
    /// `plan.cheapDigest` 查，**不建身份键**。
    bool rowTextExpandedForEstimate(const RowPlan &plan) const;
    /// 按当前计划/宽度建 `m_rowTops` 与 `m_rowPlanStableHeight`。计划或宽度没变就直接复用；
    /// 滚动时只读它，不再为整列重算一次高度。
    void ensureRowTops(int contentWidth);

    /// **按需算这一行的两把身份键**（候选 05）：`storedKey` + 编辑行的预览 `key`，算一次后
    /// `keysReady` 置真。窗口外的行不建控件，也就不为它造 QString——20k 行时"存 20k 把键"
    /// 才是那条线性成本的大头。键算出来时顺便记进 `m_storedKeyIndex`（右键 O(1) 的来源）。
    void ensurePlanKeys(int index);
    /// 整份计划都算键。只有"池里的键与计划对不上（增删让行下标移位）"这条兜底才需要
    /// （见 `updateRowWindow` 的退役循环）——**展开态不再触发它**（候选 11）。
    void ensureAllPlanKeys();

    /// 跨 plan 的**精确行高**缓存：同一行（身份键）在切筛选/搜索/数据变更之后不必重排正文。
    /// 只存精确值（精确估高或池子里的真实高度）——便宜估计每份计划算一次，不值得占一条键。
    struct HeightCacheEntry
    {
        int width = 0;
        bool expanded = false;
        bool textExpanded = false;
        int attachmentRows = 0;
        int thumbnailCount = 0;
        int totalAttachments = 0;
        /// 缩略图几何指纹（P1-5）：延迟解析会改变本体尺寸，只看张数会把旧尺寸的高度当成新的。
        quint64 geometrySignature = 0;
        int height = 0;
        quint64 generation = 0;
    };
    QHash<QString, HeightCacheEntry> m_heightCache;
    /// 跨计划的**便宜估高**缓存（ADR-0149）：键 = `RowPlan::cheapDigest`，只覆盖窗口外
    /// （`attachmentsResolved == false`）那一档。它**不建身份键**，所以不会把候选 05 的
    /// "20k 行不造 20k 把 QString"重新带回来。
    struct CheapHeightEntry
    {
        int width = 0;
        bool expanded = false;
        bool textExpanded = false;
        /// `collapsedThumbnailLimit(m_listContainer)`：一行放得下几张缩略图。它虽然几乎总跟着
        /// 宽度走，但读的是**容器**宽度；单独比对一次，免得滚动条/容器变化时用旧高度。
        int thumbnailLimit = 0;
        int height = 0;
    };
    QHash<quint64, CheapHeightEntry> m_cheapHeightCache;
    /// 探针：便宜估高命中/未命中跨计划缓存的次数。
    int m_cheapHeightCacheHits = 0;
    quint64 m_heightGeneration = 0;
    /// 探针：便宜估高真算了几次（与 `m_estimatedHeightComputes` 分开报）。
    int m_cheapHeightComputes = 0;
    /// 这一行的计划元数据是否还配得上缓存里那一条（宽度/展开态/附件形状任一变了都要重算）。
    bool heightCacheMatches(const RowPlan &plan, const HeightCacheEntry &entry, int contentWidth,
                            bool expanded, bool textExpanded) const;
    void rememberHeight(const RowPlan &plan, int contentWidth, bool expanded, bool textExpanded,
                        int height);
    /// 一轮计划结束后丢掉不再出现在计划里的缓存条目（否则改内容/切筛选会越攒越多）。
    void pruneHeightCache();
    /// 估这一行时"附件展开没有"。**不重建身份键**：展开态按**便宜估高摘要**记
    /// （`m_expandedAttachments` 的键就是 `RowPlan::cheapDigest`），窗口外的行因此不必造
    /// `timelineRowKey`（架构审查候选 11）。编辑行的摘要仍是存储态那一行，但编辑卡本来
    /// 就只走 `buildCardBody` 的另一支、不显示"展开更多"。
    bool rowExpandedForEstimate(const RowPlan &plan) const;
    /// 这一份计划是否轻到可以整列全建（行数 / 附件 / 正文三个预算，见实现处的注释）。
    bool planFitsFullBuild() const;
    /// 这一轮要不要走窗口（行数与"轻量计划"两条边界，见 ADR-0046 / ADR-0080）。
    bool windowsRows() const;
    /// 摆 / 收上下两个空档（0 = 不摆）。
    void applyRowSpacers(int top, int bottom);
    /// 内容列的历史最高高度：切换筛选时把高度下限钉在这里，可见行数变化就不再引起
    /// 滚动区重排（目标页的内容高度是恒定的，见 ADR-0013 第 6 节）。
    int m_maxContentHeight = 0;
    /// 上面那个下限是给哪个数据目录算的（换目录要重新起算）。
    QString m_pinnedForDataPath;
    /// `rebuildList()` 的嵌套层数（>0 就是"重建里又触发重建"——判据与补跑都在生产这一侧）。
    int m_rebuildDepth = 0;
    /// 重入时挂起的待办重建（0ms 单次定时器负责补跑，见 `rebuildList` 的注释）。
    bool m_rebuildPending = false;
    /// 数据变更去抖：`watcher->dataChangedPaths` 里只有 goals.json 才触发；连续 tick 合成一次。
    QTimer *m_reloadTimer = nullptr;
    /// 窗口不可见时只记脏，`showEvent` 再补跑（后台时间线不必每秒重取）。
    bool m_reloadPending = false;
    /// 搜索去抖：`textChanged` 每敲一个字符都重建一次，20k 行时代价明显。
    QTimer *m_searchTimer = nullptr;
    /// 滚动更新的合并表（ADR-0079）：`valueChanged` 只启它，回调读**最新**滚动位置、
    /// 只跑一遍 `updateRowWindow()`。单次、16ms（一帧），不是"停下来才跑"的防抖。
    QTimer *m_scrollTimer = nullptr;
    /// 这一拍里滚动条动过、还没落定。`updateRowWindow()` 正在跑时只记这个，
    /// 等这一轮退出再补一次——不在里面递归。
    bool m_scrollUpdatePending = false;
    // ---- 探针仪表挂载点（架构深化第八轮 / ADR-0038）----
    //
    // 探针**不**住在这个类里：流程与仪表都在 `probes/TimelineProbes`（friend）。这里只留一个
    // 指针 + 几行 `if (m_probes)`——它们标的是"事实发生"的位置（重建、重载、建行、布局落定），
    // 那些时刻只有生产代码看得见。非探针运行里这些分支只有一次指针判断。
    probes::TimelineProbes *m_probes = nullptr;
    QWidget *m_ownerWindow = nullptr; // 居中于父窗口
    bool m_frameAdjusted = false;
};

} // namespace jiwei
