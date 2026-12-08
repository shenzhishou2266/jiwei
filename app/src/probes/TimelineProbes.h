// 时间线窗的**探针面**（架构深化第八轮 / 见 ADR-0038）：原来长在 `TimelineWindow` 上的
// 一整册 `--debug-*` 流程——录音、语音播放、拖放、编辑卡、丢失附件、卡片展开、几何导出……
//
// 为什么单独一册：这些流程约 2600 行，占到 `TimelineWindow.cpp` 的一半；它们平时不被用户
// 走到，却和真正的那一半（卡片怎么建、条目怎么写）挤在同一个类、同一个头文件里——改卡片
// 要先穿过一屏探针方法。ADR-0006 把"收编窗口 debug 面（friend 探针友元 + 生产布线分离）"
// 记成了"后续独立一步"，这一步就是它。
//
// 接缝怎么走：
//   - `TimelineProbes` 是 `TimelineWindow` 的 **friend**（一条声明换整册搬家）：流程要读
//     窗口的行、待存列表、编辑器、播放模型……这些都不必为探针新开公共接口；
//   - **生产代码里只留挂载点**：仪表（重绘计数、这一轮建了几行、min 布局……）由本册持有，
//     窗口在"事实发生"的几处各调一行 `if (m_probes)`（见 `TimelineWindow.cpp` 的"探针
//     仪表挂载点"那段）。窗口自己不再计数——`paintEvent` / `eventFilter` 两个探针专用的
//     重写因此整段删掉；
//   - **报告逐字不变**：流程体是从窗口里原样搬来的，字段名、取样点、阈值一个没动——脚本
//     与端到端按稳定名字断言（见 README 各节），搬家不该让它们变红。
//
// 生命周期：`forWindow()` 每个窗口一个——流程里挂定时器、把 `this` 当连接上下文，对象
// **必须活过函数返回**；探针进程做完就退，对象故意不回收（与流程里那些 `new QStringList`
// 同一条做法）。
#pragma once

#include "windows/TimelineWindow.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVector>

#include <climits>

namespace jiwei
{
namespace probes
{

class TimelineProbes : public QObject
{
    // 生产代码（`TimelineWindow`）在"事实发生"的几处调下面那几个 `note*` 挂载点——
    // 方向是"窗口 → 探针"，所以窗口也是本类的 friend（另一方向见 `TimelineWindow` 里的声明）。
    friend class TimelineWindow;

public:
    /// 挂到窗口上（只由 `forWindow` 建）：接管仪表、装重绘过滤器。
    explicit TimelineProbes(TimelineWindow &window);
    ~TimelineProbes() override;

    // ---- ProbeRunner 驱动的流程（原来的 `TimelineWindow::debug*`）----

    /// 调试（--debug-timeline-perf <文件>）：把"刷新一次列表"拆成**取数**、**计划**与
    /// **摆窗口**三段；计划内部再给筛排/身份键/附件/估高的分解（**精确**与**便宜**两档分开）。
    /// 这个比例是"要不要做增量/延迟估高"的判据（ADR-0011/0013/0046/0050/0055）。
    void debugPerfProbe(const QString &file);

    /// 调试（--debug-timeline-mem <文件>）：当前进程 + 本窗口缓存/池子的一行快照
    /// （`tag wsMB=… privateMB=… plannedRows=… imageBytes=…`）。
    ///
    /// 进程内存与窗口内缓存分开报：任务管理器那一列是 Working Set，而"窗口关掉到底释放了
    /// 什么"要看 Private Usage 与这几张备忘/池子的条目数（见 `probes/ProcessMemory.h`）。
    QStringList debugMemorySnapshot(const QString &tag);

    /// `--debug-timeline-mem` 的 `afterStop` 一拍：真的播第一条视频附件（走 `AppContext`
    /// 的唯一播放模型；板/视频窗不在，只有解码器），之后再停播清 source。
    /// 返回媒体的绝对路径（空 = 夹具里没有能放的文件）。
    QString debugPlayFirstVideoForMemory();
    void debugStopPlaybackForMemory();

    /// 调试（--debug-timeline-search <文件>）：快速连续改搜索框，报"几次输入触发了几次重建"。
    /// 判据：200ms 去抖之后只重建 **1** 次，而不是每个字符一次。
    void debugSearchDebounce(const QString &file);

    /// 调试（--debug-timeline-filter <文件>）：依次点一遍类型筛选按钮，记录**每次切换过程中
    /// 布局里的行数最小值**与"控件是否被重建"。
    ///
    /// 判据来自与目标页的对比：目标页切状态 tab 时卡片**始终留在布局里**（不匹配的只 `hide()`），
    /// 所以不会有空窗；时间线若每轮清空布局再挂回，就会有一瞬间布局是空的。
    ///
    /// 但"布局空"不等于"闪"——宿主重建期间把重绘关掉了，那一瞬间**不该真的画出来**。
    /// 所以这个方法还会记录 `m_renderCount`（每次真实重绘 +1）：它必须**递增 0 次**，
    /// 否则就说明用户确实会看到一帧空白（那才是闪）。
    void debugFilterProbe(const QString &file);

    /// 调试（--timeline-add）：展开"添加"面板，便于截图核对。
    void debugOpenInputPanel();

    /// 调试（--timeline-filter-index <i>）：把类型筛选切到第 i 档（0=全部 … 4=系统）并重绘，
    /// 用来**逐档截图核对选中色**——五档的选中色是各自的分类色，只有真的切过去才看得出对错。
    void debugSelectFilter(int index);

    /// 调试（--timeline-image / --timeline-images <n>）：往添加面板塞 n 张占位图
    /// （默认 1 张），核对图片预览版式与**换行**（走"粘贴图片"的同一段代码：
    /// `m_pendingAttachments` + `rebuildList`）。
    void debugAddPendingImage(int count = 1);

    /// 调试（--timeline-video <视频路径>）：往添加面板塞一个视频，核对预览版式与时长角标。
    /// 走的是"挑一个视频"那条路的后半段（`pendingFromFiles` → 预览 → 重建），
    /// 文件对话框本身点不了（阻塞模态），前半段由端到端脚本用真实路径喂进来。
    void debugAddPendingVideo(const QString &absolutePath);

    /// 调试（--timeline-file <文件路径>）：往添加面板塞一个**其它文件**（票 06），
    /// 走的是与 `--timeline-video` 同一条后半段（`pendingFromFiles` → 文件行 → 重建）。
    void debugAddPendingFile(const QString &absolutePath);

    /// 调试（--debug-timeline-drop <报告> <文件…>）：把一批真实文件**真的拖进输入框**。
    ///
    /// 合成一个带本地文件 URL 的 `QDropEvent` 投给"正在编辑的那个输入框"的**视口**——那正是
    /// 用户拖放走的那条事件路径（滚动区的拖放落在视口上，`QTextEdit::dropEvent` →
    /// `insertFromMimeData`）。随后再往剪贴板塞一张图按一次粘贴：粘贴这条老路**不许退化**
    /// （票 07 清单最后一条）。
    ///
    /// `onCard = true`（探针 flag `--drop-on-card`）时改投**整张卡**：那是接收面扩张之后
    /// 新长出来的那一片（预览区、按钮行、留白），走 `controls/AttachmentDropTarget.h`
    /// 那个事件过滤器——两条路必须落进同一份待存列表（用户报过"拖放区域太窄"）。
    ///
    /// 报告里写：收下的待存附件（类别 + 路径 / 有没有位图）、被拒的（路径 + 理由）、
    /// **会弹出来的那段话**、预览区的几何与行数。模态框被抑制（离屏探针里点不了），
    /// 判定与文案都是真的。
    ///
    /// **行内编辑态时还会点一次"保存"**（编辑卡上那颗按钮，与用户点击同一条路）：拖进来的附件
    /// 真的存得下来、图片照旧复制进数据目录、引用型不复制。所以配 `--timeline-edit` 跑它
    /// **会写盘**，务必配隔离的 APPDATA；配 `--timeline-add`（或不配）则只读。
    void debugDropFiles(const QStringList &files, const QString &file, bool onCard = false);

    /// 调试（--debug-pending-preview <报告> <张数>）：往添加面板**一张一张**粘贴 N 张图，
    /// 每次走 `TimelineTextEdit::paste()`（与用户 Ctrl+V 同一条路），报告每一拍的耗时、预览
    /// 重建次数、**原图缩放 / 小图复用**与**新建缩略图控件数**，最后再删一项验增量删除
    /// （候选 05 / 05b 的判据）。
    ///
    /// 为什么一张一张：改前每加一张都会整份 `rebuildList()`，而预览重装时每一张又把原图整张
    /// 转 `QPixmap` 再缩——第 N 张的代价随 N 增长（O(N²)）。一次拖 12 张看不到这个形状。
    /// 候选 05b 之后每拍应只新建 **1** 个缩略图控件（`thumbWidgetsCreated=1`）。
    void debugPendingPreview(const QString &file, int count);

    /// 调试（--timeline-edit）：进入第一条记录的行内编辑态（走右键菜单"编辑"的同一条路径），
    /// 截图核对"编辑卡片真的画出来了"。曾经整张卡片都不显示——`rebuildList()` 里
    /// "行顺序没变就 return" 把编辑态的重建整个跳过了。
    void debugStartEdit();

    /// 调试（--debug-timeline-edit-probe <action> <file> [png]）：进入**还没有附件缩略图**的
    /// 第一条可见记录的编辑态，按 `action` 驱动一次真实交互，等事件循环跑过两拍之后把内容列的
    /// 控件树（含隐藏控件与脱离布局的孤儿）与编辑卡缩略图区的几何逐行写进文本。
    ///
    /// `action` 的形式是 `<save|cancel>[-edit][-image][-video][-file][-remove]`，后缀可以叠加：
    ///   `-edit`  先把内容改成"探针改写的内容 &lt;毫秒&gt;"（不这样就分不出"写没写进去"）；
    ///   `-image` 往待存列表里加一张占位图并重建（与点"添加附件"同一条路径）；
    ///   `-video` 往待存列表里加一个**引用型视频**（路径由 `--video-file` 给，走
    ///            `pendingFromFiles`——与"挑一个视频"同一条路），用来验"挂了视频存得下来、
    ///            而且**不复制进数据目录**"；
    ///   `-file`  同上，但加的是一个**其它文件**（路径由 `--file-attachment` 给）：
    ///            "挂上一个 docx / Freeplane 导图也存得下来、也不复制进数据目录"这条验收；
    ///   `-remove` 再把刚加的那些（以及一项已存附件）删掉并重建。
    /// `-image`/`-remove` 是唯一能自动化验"图加得上、删得掉"的手段：文件对话框是阻塞模态，
    /// 探针点不了；判据看 `thumbs geom=` 与 `imageArea geom=`（`thumbs=0 h=0` 就是没渲染）。
    ///
    /// "两拍"很要紧：第一拍是按钮的槽（`cancelEdit`/`saveEdit` → `reload`），第二拍是数据
    /// 变更监视器 tick 触发的那次 `reload`——**退出编辑后的画面往往只在这第二拍才定型**。
    ///
    /// 传了 `png` 就在点击前后各抓一张（`<png>` 与其 `-before` 兄弟文件）。**只用于探针**：
    /// `save` 会真的写 goals.json，务必配隔离的 APPDATA。
    ///
    /// `videoPath` 只给 `-video` 用、`filePath` 只给 `-file` 用（探针分别从 `--video-file` 与
    /// `--file-attachment` 拿；没给就跳过那一段）。
    void debugEditProbe(const QString &action, const QString &file, const QString &pngFile = QString(),
                        const QString &videoPath = QString(), const QString &filePath = QString());

    /// 调试（--debug-timeline-grow <行数> <文件>）：展开"添加"面板，往输入框里灌 n 行，
    /// 记录输入框高度与外层滚动位置，核对"输入框随内容长高 + 滚动条跟着光标走"。
    void debugGrowInput(int lineCount, const QString &file);

    /// 调试（--debug-timeline-kind-tabs <file>）：依次点一遍五档类型筛选，每一步把
    /// "这一档的筛选编号 + 当前可见行的分类与内容"写进文本。
    ///
    /// 与 `--debug-timeline-filter` 的分工：那条量的是**性能与重绘**（重建行数、画了几帧），
    /// 这条量的是**分类对不对**（某个 tab 下到底显示了哪些行）——两件事都会出错，判据不同。
    void debugDumpKindTabs(const QString &file);

    /// 调试（--debug-timeline-order <文件>）：把**控件实际挂载的顺序**逐行写进文本。
    /// 增量更新之后"排序对不对"不能靠看截图——第一行是不是真的换了，只有控件序说得清。
    void debugDumpRowOrder(const QString &file);

    /// 调试（--debug-reset-probe <file>）：预设两个日期后点"重置"，并以 2ms 间隔连拍
    /// 100ms，记录两个日期选择器的月历弹窗有没有被拉起、拉了多久。
    void debugResetProbe(const QString &file);

    /// 调试（--calendar-shot <png> <txt>）：展开开始日期的月历，离屏截图 + 几何文本。
    void debugDumpCalendar(const QString &pngFile, const QString &textFile,
                           QDate month = QDate());

    /// 调试（--timeline-date）：预设起始日期，便于核对"选完日期后的显示"。
    void debugSetStartDate(const QDate &date);

    /// 调试（--debug-voice-recording <报告>）：把票 09 那几件事在**真机上**走一遍真的
    /// （走的是与用户点击**同一批按钮**，不是另写一套探针动作）：
    ///
    ///   1. 添加面板里点那颗麦克风图标 → 采样"图标已变'停止'、已录时长在走、取消可用"；
    ///   2. 点「取消」→ **数据目录里一个文件都不多**（"取消不留文件"）；
    ///   3. 再录一段、点「停止」→ 那一项语音附件**当场出现在待存列表**（类别=语音、
    ///      `recordings/<id>.m4a`、文件真的在且不是 0 字节），预览里那一行也画出来了；
    ///   4. 关掉面板（取消这一条）→ 那一段的文件被丢掉（不会攒孤儿）；
    ///   5. 行内编辑卡里再走一遍 3、4（编辑卡的"取消"同样不留文件）；
    ///   6. 「没有麦克风」那一档：注入一个**空设备**（唯一碰系统设备的那一步留的口子），
    ///      报告里落那句话，并核对"没有产生坏附件"。
    ///
    /// 真麦克风与真编码器不进单元测试（规格明写），这一条就是它们的验收手段。**会写盘**
    /// （录音落进数据目录、编辑轮还会写 goals.json），务必配隔离的 APPDATA。
    void debugVoiceRecording(const QString &file);

    /// 调试（--debug-timeline-video <file>）：核对卡片上**视频缩略图真的画出来了**。
    ///
    /// 判据是三样一起看：几何（宽高与位置）、抽帧结果（`frame=1` 还是回落成图标）、
    /// **真实绘制次数**（`painted>=1`——几何对得上但一次都没画是另一类缺陷）。
    /// 顺带把第一张有视频的卡片 `grab()` 成 `<file>.png`（"真画过"的实证）。
    void debugDumpVideoRows(const QString &file);

    /// 调试（--debug-timeline-files <文件>）：核对卡片上**其它文件那一行真的画出来了**。
    ///
    /// 判据与视频那条同源（票 05 的教训）：几何 + 图标（哪一个、哪个角色）+ 画出来的文件名与
    /// 大小 + **真实绘制次数**，每一行另存一张 PNG（"画的是图标 + 名字，还是一块空底"只有图能说清）。
    void debugDumpFileRows(const QString &file);

    /// 调试（--debug-missing-attachments <报告> [--relocate-to <新路径>] [--switch-data-path <目录>]）：
    /// 核对**丢失附件**那套呈现真的画出来了（票 08）。
    ///
    /// 报告里写：**这一轮会显示的行里**"文件不在了"的附件有几项（`dataMissing`，与 `buildRows()`
    /// 同一个筛选口径）与卡片上被标成丢失的有几行（`missingFileRows`）——**这两个数必须相等**
    /// （少了就是"静默不显示"，那正是这一票要消灭的东西，而它不会报错）；另报 `dataMissingAll`
    /// （整个数据里的项数：用它核对"取数没把丢了的附件摘掉"）、每行的几何/图标/画出来的文件名、
    /// **屏幕上那一句"文件找不到了"**、真实绘制次数、以及右键的动作清单（丢了的才多"重新定位"）。
    ///
    /// 给了 `--relocate-to` 就再走一次"重新定位"：走的是右键那一项的同一条槽，只是**不弹文件
    /// 对话框**（阻塞模态在离屏探针里点不了）——报告里接着写"重定位之后还剩几个丢失、附件还在
    /// 不在原来那条记录上、路径换成了什么"。**会真的写 goals.json**，务必配隔离的 APPDATA。
    ///
    /// 给了 `--switch-data-path <路径>` 就再走一次**数据目录切换**（与设置页那一步同一条调用：
    /// `AppContext::applyDataPath`，只是不写 settings.json），然后把同一份报告再采一遍：
    /// 旧目录里的自产图片/录音因此当场变成"丢失"，而绝对路径的引用型附件照常可用。
    void debugDumpMissingAttachments(const QString &file, const QString &relocateTo = QString(),
                                     const QString &switchDataPath = QString());

    /// 调试（--debug-file-actions <文件>）：把**右键那几项逐个真的触发一遍**（走的是与右键
    /// 完全同一批 `QAction`），并核对"点一下"的反馈判定。
    ///
    /// 抑制了真的拉起系统程序与模态框（探针里点不了）：判定本身照跑，结果落在报告里。
    /// 最后一项"从条目移除"会真的写盘，所以务必配隔离的 APPDATA。
    void debugExerciseFileActions(const QString &file);

    /// 调试（--debug-voice-player <报告>）：在**真机上**把票 10（语音内联播放）那几条验收
    /// 走一遍真的。
    ///
    ///   1. 卡片上就地播放 / 暂停（点的是那一行**真的那颗按钮**）；
    ///   2. 进度可以拖，拖到哪就从哪播（走的是滑块的**真实信号**，读的是**解码器报的位置**）；
    ///   3. 时长显示正确（含超过一分钟的——夹具里那一段）；
    ///   4. 点另一条时前一条**自动停**（同一时刻只有一条在响）；
    ///   5. 正在响的那一条有可见状态（那颗按钮画 ⏸，"播放/暂停"退到 `label=` 里；行本身不再
    ///      换底色/色条）；
    ///   6. 列表整批重建（`rebuildList()`，与切筛选/数据变更同一件事）之后**播放不中断**、
    ///      新那一条控件照样知道"在响的是它"；
    ///   7. **"当前在响的是谁"只有一处持有**：报告里落的是模型（`playback()`）的答案，
    ///      与每一行控件自己报的对齐；
    ///   8. 停下之后没有一行还画着"暂停"图标。
    ///
    /// 会真的开解码器（探针在离屏窗口里跑，不依赖听得见）；**只读** goals.json 与
    /// `recordings/`，不写盘。
    void debugVoicePlayer(const QString &file);

    /// 调试（--card-text-probe <报告>）：卡片正文那条规矩（任意位置换行 / 最多 4 行 / 省略号 /
    /// 展开全文）。走真的：找到第一条卡片的正文，报一遍；被截断了就**点一次「展开全文」**
    /// （走的是与用户点击同一个信号），重建之后再报一遍；再点一次回到收起。
    void debugCardText(const QString &file);

    /// 调试（--card-toggle-paints <报告>）：点一次「展开全文」，报**这一下画了几帧**。
    ///
    /// 用户报的"点展开更多会闪一下"就是"中间那一帧被画出来了"，而"画了几帧"只有**滚动区视口**
    /// 说得清（判据与 `--debug-timeline-filter` 同源：切换时被重画的是视口，行与顶层窗都是 0）。
    /// 一次开关只该画一帧；>1 就是中间状态也画了一帧。采样点里顺带报内容控件与这一行的高度，
    /// 用来区分"画了两次但落地位置只有两个"与"高度分了三级"。
    void debugCardTogglePaints(const QString &file);

    /// 调试（--card-attachments-probe <报告>）：附件很多的卡片**收起时几项、点「展开更多」后几项**。
    ///
    /// 走真的（探针驱动的是装上去的那个 handler，与用户点击同一条路）：数出卡片上可见 / 隐藏的
    /// 缩略图与行、报末尾那一行开关的字与卡片高度，收起 → 展开 → 再收起各报一遍。
    void debugCardAttachments(const QString &file);

    /// 调试（--timeline-window-probe <报告>）：**只建屏幕上的行**这条口径的端到端判据。
    ///
    /// 把时间线滚到若干位置，每处报一遍"计划几行 / 真建了几行 / 列表容器多高 / 上下空档多高 /
    /// 可见行的键"。判据（脚本断言）：
    ///   - **容器高度全程不变**（空档算错就会变——那正是"滚到一半内容对不上"的来源）；
    ///   - 建出来的行数**远小于**计划行数（这正是这一条的目的）；
    ///   - **滚回同一个位置得到同一组可见行**（窗口计算是位置的函数，不是历史的函数）。
    void debugRowWindow(const QString &file);

    /// 调试（--debug-dump-timeline）：把关键控件几何写进文本，用于数值核对。
    void dumpGeometry(const QString &file) const;

private:
    // ---- 探针仪表挂载点（窗口在"事实发生"处各调一行）----
    void noteWatcherReload();
    void noteReload();
    /// `loadRows()` 真跑了几次（架构审查候选 03 的判据：取消编辑 / 写完补一行时应当不涨）。
    void noteLoadRows();
    void noteRebuildReentry();
    void noteRebuildBegin();
    void noteRowsToMount(const QVector<QWidget *> &rows);
    /// `contentHeight` 传 -1 = 这一轮没有内容控件（与生产里"有才取 min"等价）。
    void noteLayoutSample(int visibleRows, int contentHeight);
    void noteRowBuilt(QWidget *rowWidget);

    /// 给行装上重绘计数器（属性 + 本册的事件过滤器）。
    void attachRow(QWidget *row);

    /// 探针晚到时补挂**只有探针读**的那几样（图片路径表 / 分类 / 正文 / 身份键）：
    /// 生产里 `buildEntryRow()` 不再为普通行写它们（架构审查候选 06）。
    void ensureRowFacts(QWidget *row);

    bool eventFilter(QObject *watched, QEvent *event) override;

    // ---- 内部流程与只读口径（搬来的"私有"那一半）----

    /// 调试：所有行控件累计的重绘次数（每行自己数，见 `noteRowBuilt` 里的安装）。
    ///
    /// 这是"闪不闪"最直接的判据：切换时**只要有任何一行画了两次**，用户就会看到那一下。
    int sumRowPaints() const;

    /// 调试：至少画过一次的行数。
    int countPaintedRows() const;

    /// 调试：所有行里最多的重绘次数（配合前后差值看：>1 说明某一行真的被重复画过）。
    int maxRowPaintsSince() const;

    /// 布局里**可见的**那些播放条（按布局顺序）：三个探针的报告共用这一处遍历，
    /// 免得各扫一遍布局（那样三份报告会各说一套）。
    QVector<VoicePlayerRow *> visibleVoicePlayerRows() const;

    /// 探针专用：抑制模态框（"有些文件没能挂上"与"录音失败"两处，离屏探针点不了框）。
    /// **判定与文案照跑**。录音那一侧的同一面旗子由它一起摆（见 `VoiceRecordSession.h`）。
    void setSuppressModals(bool suppress);

    /// 布局里**被标成丢失**的那些附件行，连同它们所在的卡片。
    ///
    /// 探针要的就是"屏幕上真的标出来了吗"（卡片分流与丢失指纹那两条判据说的都是"该怎么画"）：
    /// 一处取出来，报告里数与"重新定位挑哪一行"两处共用，免得各扫一遍布局。
    struct LayoutMissingRow
    {
        QWidget *card = nullptr;
        QVector<attachment_file_row::AttachmentFileRow *> rows;
    };

    QVector<LayoutMissingRow> missingRowsInLayout() const;

    /// 布局里**可见的**附件行总数（探针报告里的 `fileRows`）。
    int visibleFileRowCount() const;

    TimelineWindow &m_window;

    // ---- 仪表（原来的窗口成员）----
    int m_renderCount = 0; ///< 顶层窗重绘次数（原来在 `paintEvent` 里数）
    int m_viewportPaints = 0; ///< 视口重绘次数
    QVector<qint64> m_viewportPaintTimes; ///< 每次视口重绘在探针时钟上的位置（微秒）
    QElapsedTimer m_probeClock; ///< 探针时钟（`debugFilterProbe` / `debugCardTogglePaints` 起表）
    int m_minLayoutCount = INT_MAX; ///< 一轮重建里"布局最空"的行数
    int m_minContentHeight = INT_MAX; ///< 一轮重建里内容控件最矮的高度
    int m_reloadCount = 0; ///< 重建次数
    int m_loadRowsCount = 0; ///< `loadRows()`（整份取数）跑了几次
    int m_watcherReloads = 0; ///< 其中由数据变更监视器触发的次数
    int m_rebuildCount = 0; ///< `rebuildList()` 真正跑完的轮数
    int m_rebuildReentries = 0; ///< 重建重入被挡下的次数
    int m_buildRowCount = 0; ///< 新建行控件的个数（>0 = 没有复用）
    QVector<QWidget *> m_probeRowWidgets; ///< 最近一轮重建"应该挂上"的行

    // ---- 票 03：添加视频那一拍的测量（`debugAddPendingVideo` 记，`debugDumpVideoRows` 报）----
    // 判据是"添加 1080p / mkv 时 UI 单次阻塞 ≤ 100ms"：把添加拆成**归类**、**重建**与
    // **预览的第一次绘制**三段分别量（抽帧在另一条线程上，不在这三段里）。
    qint64 m_videoAddPendingMicros = -1;
    qint64 m_videoAddRebuildMicros = -1;
    qint64 m_videoAddFirstPaintMicros = -1;
    QString m_videoAddPath;
    QString m_videoAddPlaceholderGeom;
    QString m_videoAddPlaceholderBadge;
    bool m_videoAddPlaceholderSync = false;
    bool m_videoAddPlaceholderHadFrame = false;
    int m_videoAddPlaceholderCount = 0;
};

/// 进程里每个窗口一个（原因见文件头）。ProbeRunner 的调用点都用它。
TimelineProbes &forWindow(TimelineWindow &window);

} // namespace probes
} // namespace jiwei
