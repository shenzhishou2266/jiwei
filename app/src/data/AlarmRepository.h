// 闹钟数据门面：alarms.json 的读写接缝。
//
// 形状对齐 `GoalRepository` / `StatsRepository`：一次加载 → 值对象快照；句柄在实现里
// 归还。页面 / 调度器只订阅 `changed()`，不自己读文件（ADR-0074：只对 alarms.json 反应）。
//
// 02 落地读侧；03 的每一条写入口都是一次 FFI 写事务，并接到同一条
// `rebaseOwnWrite()` 上。
#pragma once

#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

#include "data/AlarmErrors.h"
#include "data/Alarms.h"

struct jiwei_alarms_handle;

namespace jiwei
{

struct AppContext;
class Watcher;

class AlarmRepository : public QObject
{
    Q_OBJECT

public:
    explicit AlarmRepository(const AppContext *context);

    /// 一次读取的完整快照（值对象；句柄在函数返回前已归还）。
    AlarmsSnapshot snapshot() const;

    /// 当前选中页 id（读失败时是内存里的第一页）。
    QString selectedPageId() const;
    /// 读失败原因；空串 = 正常。
    QString loadError() const;

    /// 数据目录切换 / 外部改动后强制重读（只发一次 changed）。
    void reload();

    /// 本进程刚写完 `alarmsPath` 后对齐监视器基线，避免自己的写被报成外部改动。
    void rebaseOwnWrite();

    // ---- 写：每个入口 = 一次 FFI 写事务（重读最新 → 改 → 保存 → 对齐句柄）----
    // 成功时发一次 `changed()`，并 rebase 自己写的那份文件；失败时 error 是核心给的
    // 原文（空串 = 核心没给原因）。调用方负责按快照回滚界面状态。

    AlarmMutationResult setSelectedPage(const QString &pageId);
    /// 新增页；成功时 `id` 是新页 id，且核心已把它设为选中页。
    AlarmMutationResult addPage(const QString &name);
    AlarmMutationResult renamePage(const QString &pageId, const QString &name);
    AlarmMutationResult setPageEnabled(const QString &pageId, bool enabled);
    /// 最后一页会被核心拒绝；删选中页时核心改选相邻页（右优先，删最后一页则左）。
    AlarmMutationResult deletePage(const QString &pageId);

    /// 新增闹钟；成功时 `id` 是新闹钟 id。`enabled` 是对话框的启用开关。
    AlarmMutationResult addAlarm(const QString &pageId, const QString &time,
                                 const QString &label, const QString &sound,
                                 bool enabled = true);
    /// 更新时间 / 文本 / 音效与单条启用（id、页不变）。
    AlarmMutationResult updateAlarm(const QString &alarmId, const QString &time,
                                    const QString &label, const QString &sound,
                                    bool enabled = true);
    AlarmMutationResult setAlarmEnabled(const QString &alarmId, bool enabled);
    AlarmMutationResult deleteAlarm(const QString &alarmId);
    /// 一次写入一组 `LastFired`：每条带自己的应响日 + 应响时分（合并响铃可跨分钟）。
    /// 整组一次事务；任一 id 不存在 / 标记不合法则整组不写，error 是核心原文。
    AlarmMutationResult markFired(const QVector<AlarmFiredMark> &marks);

signals:
    /// alarms.json 变了（外部或本进程 reload）。只对 alarmsPath 发。
    void changed();

private:
    /// 惰性绑定监视器（`AppContext::load()` 先建仓库、再建 watcher）。
    void ensureBound() const;
    void onWatchedPathsChanged(const QVector<QString> &paths);
    /// 写事务收口：成功 → rebase 自己写的文件 + 发 changed；失败 → 取核心错误文本。
    AlarmMutationResult finish(bool ok);
    /// 九个写入口共用的样板：检查路径 → 加载句柄 → 交给 `apply` → 收口。
    /// `apply` 返回 false 表示核心拒绝（原因已在 `jiwei_last_error`）。
    AlarmMutationResult withHandle(const std::function<bool(jiwei_alarms_handle *)> &apply);

    const AppContext *m_context;
    mutable bool m_bound = false;
};

} // namespace jiwei
