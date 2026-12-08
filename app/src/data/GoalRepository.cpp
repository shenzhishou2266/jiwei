#include "data/GoalRepository.h"

#include "appcontext.h"
#include "core/CoreError.h"

namespace jiwei
{

namespace
{
// 单行装配：字段名与核心的 FlatGoalRow 一一对应。显示名/"隶属于"标题由核心计算
// （目标显示名逻辑，见 ADR-0003），这里只拷贝。
GoalRow rowFrom(const jiwei_flat_goal_row_t &row)
{
    // 借用指针 → QString（不释放：所有权在句柄）
    const auto text = [](const char *value) {
        return value != nullptr ? QString::fromUtf8(value) : QString();
    };
    GoalRow result;
    result.id = text(row.id);
    result.title = text(row.title);
    result.status = row.status;
    result.goalType = row.goal_type;
    result.depth = row.depth;
    result.elapsedSeconds = row.elapsed_seconds;
    result.elapsedWithChildren = row.elapsed_with_children;
    result.showParentRef = row.show_parent_ref != 0;
    result.hasChildren = row.has_children != 0;
    result.isRecurring = row.is_recurring != 0;
    result.recurringCount = row.recurring_count;
    result.createdAtEpoch = row.created_epoch;
    result.displayTitle = text(row.display_title);
    result.parentTitle = text(row.parent_title);
    result.parentId = text(row.parent_id);
    return result;
}

/// 写会话里"这条目标的时间线现在是什么样"的一次性读法（架构审查候选 03）。
///
/// 它**不是缓存**：每次写动作在同一个已打开的 `goals` 句柄上读一次，函数返回后什么也不留。
/// 两种用途共用同一趟遍历：
///   - `withDigest` 为真时算出**基线指纹**（与界面手上的 `m_rows` 比，决定补丁能不能用）；
///   - `wantedIndex >= 0` 时顺便把那一行抄成 `TimelineEntrySnapshot`（写后交回调用点）。
///
/// 句柄生命周期仍是一次性的：时间线视图借用 `goals`，所以这趟读完（守卫析构）之后才允许
/// 写；写完要再读就再查询一次，不跨动作留着。
struct TimelineWriteRead
{
    bool valid = false;
    int count = 0;
    quint64 digest = kTimelineDigestSeed;
    TimelineEntrySnapshot row;
};

TimelineWriteRead readTimelineForWriteSession(jiwei_goals_handle *goals, const QString &goalId,
                                              int wantedIndex, bool withDigest)
{
    TimelineWriteRead read;
    if (goals == nullptr) {
        return read;
    }
    const QByteArray goalBytes = goalId.toUtf8();
    jiwei_timeline_handle *timeline = jiwei_timeline_query(goals, goalBytes.constData());
    if (timeline == nullptr) {
        return read;
    }
    // 时间线视图借用 goals，必须先于调用方的句柄释放（jiwei_ffi.h 的寿命约定）。
    HandleGuard<jiwei_timeline_free> timelineGuard(timeline);
    read.valid = true;
    read.count = qMax(0, jiwei_timeline_rows(timelineGuard.get(), nullptr, 0));
    if (read.count <= 0) {
        return read;
    }

    QVector<const jiwei_timeline_row_t *> rows(read.count);
    jiwei_timeline_rows(timelineGuard.get(), rows.data(), read.count);
    QVector<const char *> attachmentRows(read.count);
    const int attachmentCount =
        qMax(0, jiwei_timeline_attachment_rows(timelineGuard.get(), nullptr, 0));
    if (attachmentCount > 0) {
        jiwei_timeline_attachment_rows(timelineGuard.get(), attachmentRows.data(),
                                       qMin(attachmentCount, read.count));
    }

    for (int i = 0; i < rows.size(); ++i) {
        const jiwei_timeline_row_t *source = rows.at(i);
        if (source == nullptr) {
            continue;
        }
        const bool wanted = i == wantedIndex;
        if (!withDigest && !wanted) {
            continue;
        }
        TimelineEntrySnapshot snapshot;
        snapshot.index = source->index;
        snapshot.timestamp = source->timestamp;
        snapshot.type = source->entry_type;
        snapshot.content = source->content != nullptr
                               ? QString::fromUtf8(source->content, source->content_len)
                               : QString();
        snapshot.id = source->id != nullptr
                          ? QString::fromUtf8(source->id, source->id_len)
                          : QString();
        const char *attachmentText = i < attachmentRows.size() ? attachmentRows.at(i) : nullptr;
        snapshot.attachments = timelineAttachmentsFromText(
            attachmentText != nullptr ? QString::fromUtf8(attachmentText) : QString());
        if (withDigest) {
            read.digest = timelineEntryDigest(read.digest, snapshot.index, snapshot.timestamp,
                                              snapshot.type, snapshot.content,
                                              snapshot.attachments);
        }
        if (wanted) {
            read.row = snapshot;
        }
    }
    return read;
}
} // namespace

// FlatGoalsGuard::rows() 在 core/Guard.h 里（守卫与它的批次读法放一起，调用方只需
// 一个头）。

// ---- Snapshot ----

QVector<GoalRow> GoalRepository::Snapshot::queryRows(int tab, const QString &search,
                                                     int sortBy, int order) const
{
    QVector<GoalRow> rows;
    if (m_goals.isNull()) {
        return rows;
    }
    FlatGoalsGuard matched(
        jiwei_goals_query(m_goals.get(), tab, search.toUtf8().constData(), sortBy, order));
    const QVector<const jiwei_flat_goal_row_t *> flat = matched.rows();
    rows.reserve(flat.size());
    for (const jiwei_flat_goal_row_t *row : flat) {
        rows.append(rowFrom(*row));
    }
    return rows;
}

QVector<GoalRow> GoalRepository::Snapshot::flattenRows() const
{
    QVector<GoalRow> rows;
    if (m_goals.isNull()) {
        return rows;
    }
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    const QVector<const jiwei_flat_goal_row_t *> items = flat.rows();
    rows.reserve(items.size());
    for (const jiwei_flat_goal_row_t *row : items) {
        rows.append(rowFrom(*row));
    }
    return rows;
}

QVector<GoalRow> GoalRepository::Snapshot::goalWithDirectChildren(const QString &goalId) const
{
    QVector<GoalRow> rows;
    if (m_goals.isNull() || goalId.isEmpty()) {
        return rows;
    }
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    const QVector<const jiwei_flat_goal_row_t *> items = flat.rows();
    const QByteArray wanted = goalId.toUtf8();
    int parentIndex = -1;
    int parentDepth = 0;
    for (int i = 0; i < items.size(); ++i) {
        const jiwei_flat_goal_row_t *row = items.at(i);
        if (row != nullptr && row->id != nullptr
            && qstrcmp(row->id, wanted.constData()) == 0) {
            parentIndex = i;
            parentDepth = row->depth;
            break;
        }
    }
    if (parentIndex < 0) {
        return rows;
    }
    // 扁平结果是 DFS 序：父行之后、depth 回到 <= 父之前，depth+1 的就是直接子目标。
    rows.append(rowFrom(*items.at(parentIndex)));
    for (int i = parentIndex + 1; i < items.size(); ++i) {
        const jiwei_flat_goal_row_t *row = items.at(i);
        if (row == nullptr || row->depth <= parentDepth) {
            break;
        }
        if (row->depth == parentDepth + 1) {
            rows.append(rowFrom(*row));
        }
    }
    return rows;
}

QVector<GoalRow> GoalRepository::Snapshot::goalRowsFor(const QSet<QString> &ids) const
{
    QVector<GoalRow> rows;
    if (m_goals.isNull() || ids.isEmpty()) {
        return rows;
    }
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    for (const jiwei_flat_goal_row_t *row : flat.rows()) {
        if (row == nullptr || row->id == nullptr) {
            continue;
        }
        if (ids.contains(QString::fromUtf8(row->id))) {
            rows.append(rowFrom(*row));
        }
    }
    return rows;
}

QSet<QString> GoalRepository::Snapshot::aliveIds() const
{
    QSet<QString> ids;
    if (m_goals.isNull()) {
        return ids;
    }
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    // 此前这里每行单独调一次 jiwei_flat_id + 逐串释放；现在一次取回整批，只读 id 字段。
    for (const jiwei_flat_goal_row_t *row : flat.rows()) {
        if (row->id != nullptr) {
            ids.insert(QString::fromUtf8(row->id));
        }
    }
    return ids;
}

QString GoalRepository::Snapshot::field(const QString &goalId, int field) const
{
    if (m_goals.isNull()) {
        return QString();
    }
    FfiString text(jiwei_goals_get_field(m_goals.get(), goalId.toUtf8().constData(), field));
    return text.value();
}

std::optional<GoalDetails> GoalRepository::Snapshot::details(const QString &goalId) const
{
    if (m_goals.isNull() || goalId.isEmpty()) {
        return std::nullopt;
    }
    const QByteArray goalBytes = goalId.toUtf8();

    // 四个文本字段（0..3 的 FFI 契约只在 `field()` 与本函数里出现）。
    FfiString title(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 0));
    FfiString description(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 1));
    FfiString process(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 2));
    FfiString result(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 3));
    if (title.isNull() || description.isNull() || process.isNull() || result.isNull()) {
        return std::nullopt;
    }

    // 类型 / 创建时间 / 两种时长不在那四个字段里：同一趟扁平行顺手取回。
    GoalDetails details;
    bool found = false;
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    for (const jiwei_flat_goal_row_t *row : flat.rows()) {
        if (row == nullptr || row->id == nullptr
            || goalId != QString::fromUtf8(row->id)) {
            continue;
        }
        details.goalType = row->goal_type;
        details.createdAtEpoch = row->created_epoch;
        details.elapsedSeconds = row->elapsed_seconds;
        details.elapsedWithChildren = row->elapsed_with_children;
        found = true;
        break;
    }
    if (!found) {
        return std::nullopt;
    }

    details.id = goalId;
    details.title = title.value();
    details.description = description.value();
    details.processAnalysis = process.value();
    details.resultFeedback = result.value();
    return details;
}

QVector<TimelineEntrySnapshot> GoalRepository::Snapshot::timeline(const QString &goalId) const
{
    QVector<TimelineEntrySnapshot> entries;
    if (m_goals.isNull()) {
        return entries;
    }
    const QByteArray goalBytes = goalId.toUtf8();
    jiwei_timeline_handle *timeline = jiwei_timeline_query(m_goals.get(), goalBytes.constData());
    if (timeline == nullptr) {
        return entries;
    }
    // 借用 goals 里的那条时间线：先还时间线，再轮到快照句柄（约定见 jiwei_ffi.h）。
    HandleGuard<jiwei_timeline_free> timelineGuard(timeline);
    const int count = qMax(0, jiwei_timeline_rows(timelineGuard.get(), nullptr, 0));
    if (count <= 0) {
        return entries;
    }
    QVector<const jiwei_timeline_row_t *> rows(count);
    if (jiwei_timeline_rows(timelineGuard.get(), rows.data(), count) <= 0) {
        return entries;
    }
    QVector<const char *> attachmentRows(count);
    const int attachmentCount =
        qMax(0, jiwei_timeline_attachment_rows(timelineGuard.get(), nullptr, 0));
    if (attachmentCount > 0) {
        jiwei_timeline_attachment_rows(timelineGuard.get(), attachmentRows.data(),
                                       qMin(attachmentCount, count));
    }
    entries.reserve(count);
    for (int i = 0; i < rows.size(); ++i) {
        const jiwei_timeline_row_t *source = rows.at(i);
        if (source == nullptr) {
            continue;
        }
        TimelineEntrySnapshot entry;
        entry.index = source->index;
        entry.timestamp = source->timestamp;
        entry.type = source->entry_type;
        entry.content = source->content != nullptr
                            ? QString::fromUtf8(source->content, source->content_len)
                            : QString();
        entry.id = source->id != nullptr ? QString::fromUtf8(source->id, source->id_len)
                                         : QString();
        const char *attachmentText = i < attachmentRows.size() ? attachmentRows.at(i) : nullptr;
        entry.attachments = timelineAttachmentsFromText(
            attachmentText != nullptr ? QString::fromUtf8(attachmentText) : QString());
        entries.append(entry);
    }
    return entries;
}

// ---- GoalRepository ----

GoalRepository::Snapshot GoalRepository::snapshot() const
{
    return Snapshot(openForWrite());
}

GoalDurations GoalRepository::durations(const QString &goalId) const
{
    GoalDurations result;
    const QByteArray pathBytes = goalsPath().toUtf8();
    int elapsed = 0;
    int withChildren = 0;
    // goalId 的 UTF-8 转换作为调用参数内联完成（返回后 FFI 已拷贝）
    const int rc = jiwei_goal_durations(pathBytes.constData(), goalId.toUtf8().constData(),
                                        &elapsed, &withChildren);
    if (rc == 1) {
        result.found = true;
        result.elapsedSeconds = elapsed;
        result.elapsedWithChildren = withChildren;
    }
    return result;
}

QString GoalRepository::title(const QString &goalId) const
{
    const QByteArray pathBytes = goalsPath().toUtf8();
    FfiString text(jiwei_goal_title(pathBytes.constData(), goalId.toUtf8().constData()));
    return text.value();
}

FlatGoalsGuard GoalRepository::flatten() const
{
    // 内部接缝（目标选择菜单要裸句柄）：句柄由调用方守着，本函数不再额外套一层。
    GoalsGuard goals = openForWrite();
    if (goals.isNull()) {
        return FlatGoalsGuard();
    }
    // flatten 的结果句柄与源句柄相互独立（核心各自装箱），所以源句柄在这里归还即可。
    return FlatGoalsGuard(jiwei_goals_flatten(goals.get()));
}

GoalsGuard GoalRepository::openForWrite() const
{
    // 带 content stamp 的读（ADR-0151）：同一代内容在「启动维护 / 统计预热 / 目标页 /
    // 时间线」之间只解析一次。stamp 为空（监视器还没建、或测试里手搭的 AppContext）时
    // 核心会退回「每次重新解析」，与旧行为一致。
    const QByteArray pathBytes = goalsPath().toUtf8();
    return GoalsGuard(jiwei_goals_load_stamped(pathBytes.constData(),
                                               m_context->goalsStamp.constData()));
}

bool GoalRepository::edit(const std::function<void(Edit &)> &body) const
{
    Edit editor(openForWrite(), m_context->goalsPath, m_context->sessionsPath);
    if (!editor.isValid()) {
        return false;
    }
    if (body) {
        body(editor);
    }
    // 写会话结束：把**刚写出的字节**的指纹交给下一次读，但**不** rebase——自写仍要像
    // 以前一样由 Watcher 报一次（隐藏的目标页/统计页靠它标脏，时间线靠它刷新）。
    // 读者拿到新指纹后命中读快照，不会重新解析（ADR-0151）。
    // 没有写过时返回加载时的指纹，赋值不会改变当前代。
    const QByteArray stamp = editor.lastSavedStamp();
    if (!stamp.isEmpty()) {
        m_context->goalsStamp = stamp;
    }
    return true;
}

// ---- Edit ----

MutationResult GoalRepository::Edit::finish(bool ok) const
{
    MutationResult result;
    result.success = ok;
    if (!ok) {
        result.error = coreerror::last();
        return result;
    }
    // 核心每次成功变更都在同一个句柄上落盘（`save_to` 写字节 + 发布指纹）。把这一份交给
    // 调用点：时间线写成功后用它对齐 Watcher 基线，省掉 GUI 线程再读一遍 goals.json
    // （架构审查候选 10）。没有写出字节的维护口（例如没删掉东西的清理）拿到的只是
    // 加载时的指纹；它们不消费这个字段，行为不变。
    result.savedStamp = lastSavedStamp();
    return result;
}

MutationResult GoalRepository::Edit::addRootGoal(const QString &title, const QString &description,
                                                 int type)
{
    FfiString newId(jiwei_goals_add_root(m_goals.get(), title.toUtf8().constData(),
                                         description.toUtf8().constData(), type));
    if (newId.isNull()) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.id = newId.value();
    return result;
}

MutationResult GoalRepository::Edit::addSubGoal(const QString &parentId, const QString &title,
                                                const QString &description, int type)
{
    FfiString newId(jiwei_goals_add_child(m_goals.get(), parentId.toUtf8().constData(),
                                          title.toUtf8().constData(),
                                          description.toUtf8().constData(), type));
    if (newId.isNull()) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.id = newId.value();
    return result;
}

MutationResult GoalRepository::Edit::updateFields(const QString &goalId, const QString &title,
                                                  const QString &description,
                                                  const QString &processAnalysis,
                                                  const QString &resultFeedback, int type)
{
    // 标题变化时核心要同步会话记录里的标题，所以这里得把 sessions 路径带上。
    const QByteArray sessionsPath = m_sessionsPath.toUtf8();
    return finish(jiwei_goals_update_fields(m_goals.get(), goalId.toUtf8().constData(),
                                            title.toUtf8().constData(),
                                            description.toUtf8().constData(),
                                            processAnalysis.toUtf8().constData(),
                                            resultFeedback.toUtf8().constData(), type,
                                            sessionsPath.constData())
                  != 0);
}

MutationResult GoalRepository::Edit::updateFieldsMasked(const QString &goalId, quint32 changedMask,
                                                        const QString &title,
                                                        const QString &description,
                                                        const QString &processAnalysis,
                                                        const QString &resultFeedback, int type)
{
    // 标题变化时核心要同步会话记录里的标题，所以这里得把 sessions 路径带上。
    const QByteArray sessionsPath = m_sessionsPath.toUtf8();
    return finish(jiwei_goals_update_fields_masked(
                      m_goals.get(), goalId.toUtf8().constData(), title.toUtf8().constData(),
                      description.toUtf8().constData(), processAnalysis.toUtf8().constData(),
                      resultFeedback.toUtf8().constData(), type, sessionsPath.constData(),
                      changedMask)
                  != 0);
}

MutationResult GoalRepository::Edit::appendProcessAnalysis(const QString &goalId,
                                                           const QString &text)
{
    const QString appended = text.trimmed();
    if (appended.isEmpty()) {
        MutationResult empty;
        empty.error = QStringLiteral("没有可追加的内容");
        return empty;
    }
    // 类型不在四个文本字段里，从同一次写会话的扁平行读；目标不存在就失败。
    int type = -1;
    FlatGoalsGuard flat(jiwei_goals_flatten(m_goals.get()));
    for (const jiwei_flat_goal_row_t *row : flat.rows()) {
        if (row != nullptr && row->id != nullptr
            && goalId == QString::fromUtf8(row->id)) {
            type = row->goal_type;
            break;
        }
    }
    if (type < 0) {
        MutationResult missing;
        missing.error = QStringLiteral("目标不存在");
        return missing;
    }
    const QByteArray goalBytes = goalId.toUtf8();
    FfiString title(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 0));
    FfiString description(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 1));
    FfiString process(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 2));
    FfiString resultFeedback(jiwei_goals_get_field(m_goals.get(), goalBytes.constData(), 3));
    if (title.isNull() || description.isNull() || process.isNull() || resultFeedback.isNull()) {
        return finish(false);
    }
    QString merged = process.value();
    if (!merged.isEmpty()) {
        merged += QStringLiteral("\n\n");
    }
    merged += appended;
    return updateFields(goalId, title.value(), description.value(), merged,
                        resultFeedback.value(), type);
}

MutationResult GoalRepository::Edit::removeSubtree(const QString &goalId)
{
    const QByteArray sessionsPath = m_sessionsPath.toUtf8();
    FfiString removed(jiwei_goals_remove(m_goals.get(), goalId.toUtf8().constData(),
                                         sessionsPath.constData()));
    if (removed.isNull()) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.removedIds = removed.value().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    return result;
}

MutationResult GoalRepository::Edit::changeStatus(const QString &goalId, GoalStatusAction action)
{
    // **唯一一处**把动作号交给 C ABI 的地方（值就是契约，见 `GoalStatusAction` 的文件头）
    return finish(jiwei_goals_change_status(m_goals.get(), goalId.toUtf8().constData(),
                                            static_cast<int>(action))
                  != 0);
}

MutationResult GoalRepository::Edit::incrementRecurring(const QString &goalId)
{
    const int count = jiwei_goals_increment_recurring(m_goals.get(), goalId.toUtf8().constData());
    if (count < 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.quantity = count;
    return result;
}

MutationResult GoalRepository::Edit::setParent(const QString &goalId, const QString &newParentId)
{
    // newParentId 为空 ⇔ 置顶（FFI 用 NULL 表达）。UTF-8 转换要先落到变量上：
    // 直接写 `newParentId.toUtf8().constData()` 会指向马上销毁的临时串。
    const QByteArray parentBytes = newParentId.toUtf8();
    return finish(jiwei_goals_set_parent(m_goals.get(), goalId.toUtf8().constData(),
                                         newParentId.isEmpty() ? nullptr : parentBytes.constData())
                  != 0);
}

MutationResult GoalRepository::Edit::ensureGlobalGoal()
{
    // 核心：新建返回 1、已存在返回 0、失败 -1。
    const int rc = jiwei_goals_ensure_global(m_goals.get());
    return finish(rc >= 0);
}

MutationResult GoalRepository::Edit::repairEmptyGoalIds()
{
    const int fixed = jiwei_goals_repair_ids(m_goals.get());
    if (fixed < 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.quantity = fixed;
    return result;
}

MutationResult GoalRepository::Edit::migrateLegacyTimelineKinds()
{
    // 只做迁移本身：核心返回改动的条目数（0 = 没有需要改的、没写盘），失败 -1。
    //
    // **"该不该迁"的判据不在这里**，而在 `main.cpp`（设置里的一次性标记）。这样这个类
    // 不必依赖 `data/Settings`——`jiwei_goal_repository` 是被 GoalRowsBatchTest 单独链的
    // 静态库，加一条 `jiwei_data` 依赖会成环（见 app/CMakeLists.txt 里那段说明）。
    const int changed = jiwei_goals_migrate_timeline_kinds(m_goals.get());
    if (changed < 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.quantity = changed;
    return result;
}

MutationResult GoalRepository::Edit::removeOrphanedSessions()
{
    const QByteArray sessionsPath = m_sessionsPath.toUtf8();
    // 用写会话**已经打开的这棵树**，不再让 FFI 按路径重读 goals.json（ADR-0086）。
    // 判据与按路径的入口逐字相同（id 或标题任一命中现存目标就保留），只在真删掉时落盘。
    const int removed =
        jiwei_sessions_cleanup_orphaned_in(m_goals.get(), sessionsPath.constData());
    if (removed < 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.quantity = removed;
    return result;
}

MutationResult GoalRepository::Edit::cleanupUnreferencedAttachments()
{
    const int removed = jiwei_goals_cleanup_attachments(m_goals.get());
    if (removed < 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.quantity = removed;
    return result;
}

MutationResult GoalRepository::Edit::save()
{
    return finish(jiwei_goals_save(m_goals.get(), m_goalsPath.toUtf8().constData()) != 0);
}

MutationResult GoalRepository::Edit::recordSession(const QString &goalId, int elapsedSeconds,
                                                   int timerType, bool isStopRecord)
{
    const QByteArray sessionsPath = m_sessionsPath.toUtf8();
    return finish(jiwei_record_session_in(m_goals.get(), sessionsPath.constData(),
                                          goalId.toUtf8().constData(), elapsedSeconds, timerType,
                                          isStopRecord ? 1 : 0)
                  != 0);
}

QByteArray GoalRepository::Edit::lastSavedStamp() const
{
    if (m_goals.isNull()) {
        return {};
    }
    FfiString stamp(jiwei_goals_last_saved_stamp(m_goals.get()));
    return stamp.isNull() ? QByteArray() : stamp.value().toUtf8();
}

// ---- 时间线条目 ----

MutationResult GoalRepository::Edit::addTimelineEntry(const QString &goalId, const QString &content,
                                                      int entryType,
                                                      const QList<TimelineAttachment> &attachments,
                                                      quint64 baseDigest)
{
    // 写前那一趟只读：算基线指纹、顺便知道写前有几条（新增一律追加到末尾）。
    const bool wantPatch = baseDigest != 0;
    const TimelineWriteRead before =
        readTimelineForWriteSession(m_goals.get(), goalId, -1, wantPatch);
    // 编码与"空 = NULL"这两个 FFI 约定都只在这一层（`data/TimelineAttachments.h`）：
    // 两个窗口交给写会话的是"要写上去哪些附件"。
    const QByteArray encoded = encodeTimelineAttachments(attachments).toUtf8();
    if (jiwei_timeline_add(m_goals.get(), goalId.toUtf8().constData(),
                           content.toUtf8().constData(), entryType, attachmentArg(encoded))
        == 0) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.timelineChange = MutationResult::TimelineChange::Added;
    result.timelineBaseMatched = wantPatch && before.valid && before.digest == baseDigest;
    // 写后的那一行（时间戳由核心给，调用点不自己猜）。新增追加在末尾。
    const int addedIndex = before.valid ? before.count : -1;
    const TimelineWriteRead after =
        readTimelineForWriteSession(m_goals.get(), goalId, addedIndex, false);
    if (after.valid) {
        result.timelineCount = after.count;
        result.timelineIndex = addedIndex >= 0 ? addedIndex : after.count - 1;
        result.timelineEntry = after.row;
        if (result.timelineEntry.index < 0) {
            // 写后没读到（目标/下标异常）：补丁不可用，调用点会回落整份 reload。
            result.timelineBaseMatched = false;
        }
    }
    return result;
}

MutationResult GoalRepository::Edit::updateTimelineEntry(
    const QString &goalId, int index, const QString &content,
    const QList<TimelineAttachment> &attachments, quint64 baseDigest)
{
    const bool wantPatch = baseDigest != 0;
    const TimelineWriteRead before =
        readTimelineForWriteSession(m_goals.get(), goalId, -1, wantPatch);
    const QByteArray encoded = encodeTimelineAttachments(attachments).toUtf8();
    // 核心交回"被换下来的自产附件"（`类别号,路径` 编码文本；失败 NULL、成功空串可区分）。
    // 解码也在这一层，调用点拿到的是列表——"要清哪些文件"不再是每个窗口自己解析的堆串。
    FfiString removed(jiwei_timeline_update(m_goals.get(), goalId.toUtf8().constData(), index,
                                            content.toUtf8().constData(), attachmentArg(encoded)));
    if (removed.isNull()) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.removedAttachments = timelineAttachmentsFromText(removed.value());
    result.timelineChange = MutationResult::TimelineChange::Updated;
    result.timelineIndex = index;
    result.timelineBaseMatched = wantPatch && before.valid && before.digest == baseDigest;
    // 写后回读那一行：正文/附件以核心为准（不拿调用点的参数自证），时间戳与分类照旧。
    const TimelineWriteRead after =
        readTimelineForWriteSession(m_goals.get(), goalId, index, false);
    if (after.valid) {
        result.timelineCount = after.count;
        result.timelineEntry = after.row;
        if (result.timelineEntry.index < 0) {
            result.timelineBaseMatched = false;
        }
    }
    return result;
}

MutationResult GoalRepository::Edit::deleteTimelineEntry(const QString &goalId, int index,
                                                         quint64 baseDigest)
{
    const bool wantPatch = baseDigest != 0;
    const TimelineWriteRead before =
        readTimelineForWriteSession(m_goals.get(), goalId, -1, wantPatch);
    // 同一份"要清哪些文件"的口径（失败 NULL、成功空串可区分；解码在这一层）。
    FfiString removed(jiwei_timeline_delete(m_goals.get(), goalId.toUtf8().constData(), index));
    if (removed.isNull()) {
        return finish(false);
    }
    MutationResult result = finish(true);
    result.removedAttachments = timelineAttachmentsFromText(removed.value());
    result.timelineChange = MutationResult::TimelineChange::Removed;
    result.timelineIndex = index;
    result.timelineCount = before.valid ? before.count - 1 : 0;
    result.timelineBaseMatched = wantPatch && before.valid && before.digest == baseDigest;
    return result;
}

QString GoalRepository::goalsPath() const
{
    return m_context->goalsPath;
}

} // namespace jiwei
