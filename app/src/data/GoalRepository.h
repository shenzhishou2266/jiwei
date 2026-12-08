// 目标数据门面：goals.json 的读写接缝。句柄生命周期、批次装配、逐串释放这些 FFI 仪式
// 收拢在此，页面只面对快照、窄查询与写会话（`Edit`）。
// 缓存策略已刻意放弃（目标可能被任意页面/小组件增删改，失效协议做不动，见
// TimerPage 早期 m_goalsCache 的教训）：读全部即时加载，周期轮询走窄查询。
// 数据目录可运行时变更：方法在调用时解析路径。
//
// 守卫（`FfiString` / `GoalsGuard` / `FlatGoalsGuard`）来自 `core/Guard.h`——那边是
// 全工程唯一一套"FFI 资源什么时候归还"的写法，本文件不再自带一份。
#pragma once

#include <QByteArray>
#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

#include "core/Guard.h"
#include "data/GoalFields.h"
#include "data/GoalStatusAction.h"
#include "data/TimelineAttachments.h" // 时间线附件的形状与编码（写会话的时间线入口要它）
#include "pages/goalrow.h"

namespace jiwei
{

struct AppContext;

/// 单目标时长（窄查询结果；found=false 表示目标不存在或加载失败）。
struct GoalDurations
{
    bool found = false;
    int elapsedSeconds = 0;
    int elapsedWithChildren = 0;
};

/// 详情窗一次要显示的整份目标事实：四个文本字段 + 类型 / 创建时间 / 两种时长。
///
/// 此前 `GoalsPage::onOpenDetail()` 用 `field(goalId, 0..3)` 的魔数取四段文字，又整份
/// `flattenRows()` 找其余四项，最后把十个参数排到 `GoalDetailDialog` 的构造上。现在一次
/// 窄查询交回这个值对象，页面与对话框都不再各自记字段顺序。
struct GoalDetails
{
    QString id;
    QString title;            ///< field 0
    QString description;      ///< field 1
    QString processAnalysis;  ///< field 2
    QString resultFeedback;   ///< field 3
    int goalType = 0;
    qint64 createdAtEpoch = 0;
    int elapsedSeconds = 0;
    int elapsedWithChildren = 0;
};

/// 时间线条目在写会话里的**一行快照**（与 `windows/TimelineRows.h` 的 `TimelineRow` 同形，
/// 但数据层不依赖界面那一册）。写会话用它把"刚写进去的那一行"交回调用点。
struct TimelineEntrySnapshot
{
    int index = -1;
    qint64 timestamp = 0;
    QString content;
    int type = 0;
    QList<TimelineAttachment> attachments;
    /// 稳定身份（分析板活引用用）：新增时核心生成、编辑不变、删除带回。
    QString id;
};

/// 一次写入的结果：成功与否 + 核心给的失败原因（可能为空，见 core/CoreError.h）+ 可选载荷。
/// 载荷按操作语义用其中的一个：新建目标回 id、删除回被删子树 id、重复目标回新的完成次数、
/// 时间线更新回被换下来的自产附件。
/// 这些返回值此前被调用点逐个手写解析（`char*` + `jiwei_string_free`、或 `count >= 0`
/// 之类的整数判断），现在统一成同一形状，调用点只读它需要的那一格。
///
/// **时间线写入的补丁载荷**（架构审查候选 03）：写会话在同一个句柄上把"受影响的那一行 /
/// 下标 / 写后条数"一起交回，并回答"调用点给的基线指纹与写会话打开时那棵树是否一致"。
/// 调用点只有在 `timelineBaseMatched` 为真时才允许把它当补丁打到界面那份 `m_rows` 上；
/// 否则必须整份 `reload()`（别处可能在这期间改过数据——那份返回值描述的是另一棵树）。
struct MutationResult
{
    enum class TimelineChange
    {
        None,
        Added,
        Updated,
        Removed,
    };

    bool success = false;
    QString error;
    QString id;
    QStringList removedIds;
    int quantity = 0;
    /// 时间线条目更新：核心交回的"不再被引用、可以清文件"的自产附件（已解码；空 = 没有要清的）。
    QList<TimelineAttachment> removedAttachments;

    /// 这次动作**写出字节**的内容指纹（FNV-1a 64 小写十六进制；ADR-0151）。
    ///
    /// 成功时非空（核心每次成功变更都会落盘并发布指纹）；失败时为空。时间线写成功后
    /// 把它交给 `Watcher::rebase(goalsPath, savedStamp)`（架构审查候选 10）：监视器的基线
    /// 直接用这一份，不必在 GUI 线程把整份 goals.json 读回来再哈希一遍。
    ///
    /// **它只描述"这次写出的那些字节"**，不保证调用点看到它时磁盘上仍是这一份（别的写入者
    /// 仍可能存在）——所以 Watcher 那边只拿它配**此刻**的 mtime/size，下一拍异步比对仍是
    /// 最终判据；指纹为空或形状不对时 Watcher 会回落成读盘重算。
    QByteArray savedStamp;

    // ---- 时间线写入的补丁载荷（ADR-0039 的写会话之上；只描述**这一次**动作）----
    TimelineChange timelineChange = TimelineChange::None;
    /// 新增/更新后的下标，或删除掉的那个下标；`None` 时是 -1。
    int timelineIndex = -1;
    /// 写后这条时间线的条数（删除成功时 = 写前条数 - 1）。
    int timelineCount = 0;
    /// 调用点给的基线指纹（`timelineEntryDigest` 累计值）与写会话打开时那棵树一致。
    /// 为假时补丁**不可用**（可能是调用点没给基线，也可能是别处改过数据）。
    bool timelineBaseMatched = false;
    /// 新增/更新后那一行（删除时为空；`timelineIndex` 仍有效）。
    TimelineEntrySnapshot timelineEntry;

    explicit operator bool() const { return success; }
};

/// 目标数据门面：读侧快照 + 窄查询 + 写会话（对应 stats 侧 jiwei_stats_load 的形状）。
/// 会话编排（选目标、记录、互斥）仍由页面/会话层承担，本模块只管数据访问本身。
class GoalRepository
{
public:
    explicit GoalRepository(const AppContext *context) : m_context(context) {}

    /// 一次加载、多次询问的读快照；析构释放句柄。
    class Snapshot
    {
    public:
        bool isValid() const { return !m_goals.isNull(); }
        /// 展示管线行（tab/搜索/排序，对应 jiwei_goals_query），字段齐备：
        /// 含重名去重显示名（displayTitle）与"隶属于"标题（parentTitle）。
        QVector<GoalRow> queryRows(int tab, const QString &search, int sortBy, int order) const;
        /// 全量扁平行（目标树 DFS 序，含展示名与创建时间）。
        QVector<GoalRow> flattenRows() const;
        /// 分析板来源栏用的最小目标切片：该目标自己（模型用它认 depth）+ 直接子目标。
        /// 不把整棵树都装成 `GoalRow`（扁平结果里的 parentId 刻意留空，所以按 DFS 的 depth 取）。
        QVector<GoalRow> goalWithDirectChildren(const QString &goalId) const;
        /// 只把 `ids` 里的目标装成 `GoalRow`（板上钉住的子目标卡；可含任意层级）。
        QVector<GoalRow> goalRowsFor(const QSet<QString> &ids) const;
        /// 全部存活目标 id（控件池剪枝用）。
        QSet<QString> aliveIds() const;
        /// 读单字段（0=标题 1=描述 2=过程分析 3=结果反馈）。
        QString field(const QString &goalId, int field) const;
        /// 一次取齐详情窗要显示的全部事实；目标不存在（或加载失败）返回空 optional。
        /// 四个文本字段的 0..3 顺序只在本函数里出现，调用点不再写魔数。
        std::optional<GoalDetails> details(const QString &goalId) const;
        /// 某个目标的时间线快照（按存储顺序），带稳定 id。
        /// 分析板用它做活引用；时间线窗仍走自己的 FFI 行批次（那边还要性能分段）。
        QVector<TimelineEntrySnapshot> timeline(const QString &goalId) const;

    private:
        friend class GoalRepository;
        explicit Snapshot(GoalsGuard goals) : m_goals(std::move(goals))
        {
        }
        GoalsGuard m_goals;
    };

    Snapshot snapshot() const;

    /// 写会话：`edit()` 打开一次句柄，回调里只做变更调用；句柄在回调结束时归还。
    ///
    /// 页面不再出现 `openForWrite()` + 裸 `jiwei_goals_*` 的写法——那是目标页此前
    /// 每处十行的仪式，且返回值几乎都没读（失败直接 `return`，用户看不到任何提示）。
    class Edit
    {
    public:
        Edit(GoalsGuard goals, const QString &goalsPath, const QString &sessionsPath)
            : m_goals(std::move(goals)), m_goalsPath(goalsPath), m_sessionsPath(sessionsPath)
        {
        }

        /// 会话是否可用（句柄拿到了）。拿不到时 `edit()` 会直接回失败，回调不会执行。
        bool isValid() const { return !m_goals.isNull(); }

        /// 新建根目标（成功回新目标 id）。
        MutationResult addRootGoal(const QString &title, const QString &description, int type);
        /// 在指定父目标下新建子目标（成功回新目标 id）。
        MutationResult addSubGoal(const QString &parentId, const QString &title,
                                  const QString &description, int type);

        /// 覆盖四个文本字段与类型。**整组覆盖**：只给"确实要写全部字段"的调用点用
        /// （`appendProcessAnalysis` 的读-合并-写，ADR-0099）。目标详情窗改用下面的
        /// masked 入口，只提交它改过的字段（ADR-0164）。
        /// 标题变化时核心会同步会话记录里的标题，所以要把 sessions 路径一起给它。
        MutationResult updateFields(const QString &goalId, const QString &title,
                                   const QString &description, const QString &processAnalysis,
                                   const QString &resultFeedback, int type);

        /// 只改 `changedMask` 置位的字段（位见 `data/GoalFields.h`）：未置位字段由核心
        /// 保留**磁盘上的最新值**，因此两扇详情窗/别的页面刚写过的字段不会被这次保存
        /// 打回打开时的快照。空 mask 是 no-op（不落盘）。标题置位且变化时同步会话标题。
        MutationResult updateFieldsMasked(const QString &goalId, quint32 changedMask,
                                          const QString &title, const QString &description,
                                          const QString &processAnalysis,
                                          const QString &resultFeedback, int type);

        /// 把一段文字**追加**到目标的“过程分析”字段（分析板的写出入口）。
        ///
        /// 核心没有“只改一个字段”的 FFI，而 `updateFields` 会整组覆盖；所以这一条在
        /// **同一个写会话**里先读回标题/描述/过程分析/结果反馈与类型，再拼上新的一段写回去。
        /// 这样详情窗刚改过的其它字段不会被板上的写回盖掉（ADR-0099）。
        /// 空文字不写，返回失败。
        MutationResult appendProcessAnalysis(const QString &goalId, const QString &text);

        /// 删除目标（级联子孙与会话记录；成功回被删子树全部 id，调用方据此清理计时器引用）。
        MutationResult removeSubtree(const QString &goalId);
        /// 状态流转（状态按钮）。动作号是具名的（`GoalStatusAction`，值 = FFI 契约），
        /// 它到 `int32_t` 的转换只发生在**这一层的 FFI 调用处**。
        MutationResult changeStatus(const QString &goalId, GoalStatusAction action);
        /// 重复目标"完成一次"（成功回新的完成次数）。
        MutationResult incrementRecurring(const QString &goalId);
        /// 挂靠到新父目标；`newParentId` 为空表示置顶。
        MutationResult setParent(const QString &goalId, const QString &newParentId);
        /// 确保全局目标（global-goal）存在并落盘（启动时调一次）。
        MutationResult ensureGlobalGoal();

        /// 旧时间线分类一次性迁移（ADR-0018）：旧想法(1)/旧问题(2) 一起归入记录(1)。
        ///
        /// **只在启动时调一次**，且只在写会话里调——`jiwei_goals_load` 是纯读，
        /// 迁移不挂在读路径上（否则统计页/目标页这类只读场景也会写 goals.json）。
        ///
        /// 这个方法**不判断该不该迁**（那需要设置里的一次性标记，而本类不依赖 `Settings`，
        /// 见 `app/CMakeLists.txt` 的链接说明）：调用方（`main.cpp`）先看标记，只有标记为
        /// "没迁过"时才调它，成功后把标记置位。少了这一步，一条新版"思考"(2) 会被降级成记录。
        /// 成功时 `quantity` = 改动的条目数（0 = 没有需要改的）。
        MutationResult migrateLegacyTimelineKinds();
        /// 修复空 ID 目标（早期实现缺陷遗留）；成功时 `quantity` 是修复数量。
        MutationResult repairEmptyGoalIds();
        /// 清理引用已删除目标的孤立会话记录（`清理孤立会话`）。
        /// **启动写会话维护一次**（`main.cpp`），不是统计页读路径的一部分；成功时
        /// `quantity` 是删除条数。**只在真删掉东西时落盘**（核心保证）。
        ///
        /// 判据与核心的 `sessions::cleanup_orphaned_sessions` 完全一致；区别只在数据来源：
        /// 这里把写会话**已经打开的目标句柄**交给 `jiwei_sessions_cleanup_orphaned_in`，
        /// 不再为了清会话把 goals.json 整份重解析一遍（ADR-0086）。
        MutationResult removeOrphanedSessions();
        /// 清掉数据目录里**已无人引用**的自产附件（启动维护；ADR-0083）。
        ///
        /// 保存路径不再顺手扫媒体目录（那要 `read_dir` + 每个文件一次 `stat`，代价跟着
        /// 媒体库大小走）：删目标之后由核心当场清一次，剩下的孤儿在启动时清一次。
        /// 成功时 `quantity` = 删掉的文件数。
        MutationResult cleanupUnreferencedAttachments();
        /// 把当前内容原样写回（`--debug-rewrite-goals` 的旧格式迁移用）。
        MutationResult save();

        /// 记录一次计时（计时结束/停止）：在**同一个写会话**里追加时间线、累加时长、
        /// 写回 goals.json 并发布读快照，然后往 sessions.json 追加一条会话。
        ///
        /// 与旧的 `jiwei_record_session` 逐条一致：`elapsedSeconds <= 0` 静默成功、目标不存在
        /// 失败、先写 goals 再写 sessions（两次写、不做事务）。差别只有 goals 不再按路径整份
        /// 解析——句柄已经由 `openForWrite()`（带 `goalsStamp`）打开，写后读者命中快照。
        MutationResult recordSession(const QString &goalId, int elapsedSeconds, int timerType,
                                     bool isStopRecord);

        /// 写会话最近一次加载/保存对应的内容指纹（FNV-1a 64 小写十六进制）。
        /// 写会话结束后 `GoalRepository::edit()` 把它交给 `AppContext::goalsStamp`，
        /// 于是 Watcher 稍后发出的自写回声读到的是刚发布的快照（ADR-0151）。
        QByteArray lastSavedStamp() const;

        // ---- 时间线条目（两窗的六个写入点共用这三个入口，ADR-0039）----

        /// 新增时间线条目（时间线"添加"面板与快速记录窗的"保存"共用这一条）。
        ///
        /// 附件在这里编码、条目在这里写：调用点交的是"要写什么"（正文 + 分类 + 附件列表），
        /// 不碰 FFI 的编码文本与句柄仪式（编解码在 `data/TimelineAttachments.h`）。
        /// `entryType` 用户能选的只有 `TimelineKind::kWritable` 三类（见 windows/TimelineRows.h）。
        /// `baseDigest` 是调用点手上那批行的指纹（`timelineEntryDigest` 从
        /// `kTimelineDigestSeed` 累计）。给了它，写会话会在写前核对"这棵树还是不是调用点
        /// 看见的那一棵"，并在成功结果里交回 `timelineChange` / `timelineIndex` /
        /// `timelineEntry`（架构审查候选 03：界面据此只重建那一行）。给 0 = 不要补丁载荷。
        MutationResult addTimelineEntry(const QString &goalId, const QString &content, int entryType,
                                        const QList<TimelineAttachment> &attachments,
                                        quint64 baseDigest = 0);
        /// 更新时间线条目（覆盖内容与整份附件列表；编辑保存 / 从条目移除附件 / 重新定位共用）。
        ///
        /// 成功时 `removedAttachments` = 被换下来的自产附件（调用方据此清文件；引用型的
        /// 原文件永远不删，ADR-0032）。失败收成 `success == false`，原因在 `error`。
        MutationResult updateTimelineEntry(const QString &goalId, int index, const QString &content,
                                           const QList<TimelineAttachment> &attachments,
                                           quint64 baseDigest = 0);
        /// 删除时间线条目（卡片右键"删除"那条路）。
        ///
        /// 成功时 `removedAttachments` = 被删条目**自产、且整棵树里再没人指着**的附件
        /// （调用方据此清文件；引用型的原文件永远不删，同上）。
        MutationResult deleteTimelineEntry(const QString &goalId, int index,
                                           quint64 baseDigest = 0);

    private:
        /// 会话尾部的收口：按成败填 error（核心没给原因时留空）。
        MutationResult finish(bool ok) const;

        GoalsGuard m_goals;
        /// 句柄加载时用的路径（`save()` 要写回同一个文件）。
        QString m_goalsPath;
        /// 标题变化要同步会话记录标题、删除要级联会话（核心的两个变更调用都要它）。
        QString m_sessionsPath;
    };

    /// 打开一次写会话：拿到句柄才执行 `body`，句柄在 `body` 返回后归还。
    /// 返回 false 表示**句柄都没拿到**（此时 `body` 没执行）——调用方据此提示一次失败。
    bool edit(const std::function<void(Edit &)> &body) const;

    /// 窄查询：目标时长（详情窗每秒刷新、秒表起步秒数等周期轮询场景）。
    GoalDurations durations(const QString &goalId) const;
    /// 窄查询：目标标题（不存在返回空串）。
    QString title(const QString &goalId) const;
    /// 全量扁平行句柄守卫（buildGoalSelectionMenu 等仍消费裸句柄的内部接缝）。
    FlatGoalsGuard flatten() const;

    /// 打开目标句柄**自己用**（内部接缝）：时间线一族的**读**（`jiwei_timeline_query` 取行）
    /// 与探针的只读用法需要它——时间线条目的**写入**已收进写会话（`addTimelineEntry` /
    /// `updateTimelineEntry` / `deleteTimelineEntry`，ADR-0039）。会话层需要它给"停计时"做
    /// 目标校验。
    ///
    /// 新代码优先用 `edit()` / `snapshot()` / 窄查询；只有确实要拿裸句柄时才用这个。
    GoalsGuard openForWrite() const;
private:
    QString goalsPath() const;
    const AppContext *m_context;
};

} // namespace jiwei
