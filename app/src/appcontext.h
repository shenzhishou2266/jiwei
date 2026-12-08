// 应用上下文：启动时确定数据路径，持有目标数据门面，传递给各页面。
//
// 注意这里**不缓存设置项**。历史上 AppContext 加载过 workMinutes / countdownMinutes 等
// 8 个字段，但它们加载后从未被读过（只被原样传进 TimerHandles），同时各页面还在各自
// `jiwei_settings_load → 取字段 → free`——一份半成品缓存与一群调用点并存。
// 现在设置一律经 `data/Settings.h`（唯一读取口径 + 按文件指纹惰性重读）。
#pragma once

#include <QString>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "data/AlarmRepository.h"
#include "data/DataChange.h"
#include "data/GoalRepository.h"
#include "data/Settings.h"
#include "data/StatsRepository.h"
#include "session/TimerHandles.h"

namespace jiwei
{

class MediaCacheStore; // 应用级媒体缓存（P1-6，定义在 windows/MediaCaches.h；这里只持指针）
class StatsReportReader; // 报表读接缝的生产 adapter（定义在 data/ReportReader.h）

namespace media_playback
{
class MediaPlayback;   // 全应用唯一的播放模型（定义在 windows/MediaPlayback.h）
class MediaDecodeGate; // 唯一解码名额（定义在 windows/MediaDecodeGate.h）
} // namespace media_playback

/// 全局目标哨兵 ID（与 Rust 核心/早期实现一致）：记录与任何目标无关的内容。
inline constexpr const char *GLOBAL_GOAL_ID = "global-goal";

struct AppContext
{
    // 数据路径可运行时变更（数据存储服务每次读写都读当前设置）：
    // mutable 允许经 const 引用更新（页面持有的 m_context 是 const 引用）。
    mutable QString dataPath;
    mutable QString goalsPath;
    mutable QString sessionsPath;
    mutable QString alarmsPath;

    /// goals.json 的**内容指纹**（FNV-1a 64 小写十六进制，见 `Watcher::contentStamp`）。
    ///
    /// Rust 读快照用它决定「这一代解析结果还能不能复用」（ADR-0151）。它只在两个时刻更新：
    /// `setDataPath()` 对齐新目录的基线、以及 `Watcher::dataChangedPaths` 报出 goals.json
    /// 变化之后（此时监视器已经算完并保存了新指纹）。空串 = 没有可用指纹，带指纹的读会
    /// 退化成「每次重新解析」，与 `jiwei_goals_load` 相同。
    mutable QByteArray goalsStamp;

    /// 目标数据门面（读快照 / 窄查询 / 写守卫）：load() 创建，生命周期随本对象。
    /// 页面经 m_context.goals-> 访问；数据路径由仓库在调用时解析（切换数据目录即时生效）。
    GoalRepository *goals = nullptr;

    /// 数据文件变更监视器（goals.json / sessions.json / settings.json 的统一令牌口径，
    /// 见 data/DataChange.h）。`load()` 创建并起跳；各窗口订阅它的 `dataChanged()`，
    /// 不再各自算指纹、各自挂 QFileSystemWatcher、各自 100ms 轮询设置。
    Watcher *watcher = nullptr;

    /// 统计与报表的读门面（值对象快照 + 区间缓存，见 data/StatsRepository.h）。
    /// 统计页与报表窗各取各的快照，句柄与缓存的失效都收在它内部。
    StatsRepository *stats = nullptr;

    /// 报表窗的窄读接缝（见 data/ReportReader.h）：包住 `stats`，只暴露
    /// `load(query)` 与 `changed()`。**应用寿命**，且必须比所有报表窗活得久。
    StatsReportReader *reportReader = nullptr;

    /// 闹钟数据门面（值快照 + 只对 alarms.json 变化的订阅，见 data/AlarmRepository.h）。
    /// 页面与后续调度器只订阅它的 changed()，不自己读文件。
    AlarmRepository *alarms = nullptr;

    /// 换数据目录前的同步一脚：MainWindow 把「正在响的闹钟立即停」登记在这里。
    /// 用回调而不是持有一个响铃控制器指针——数据层不认 UI / 音频，探针与测试也能
    /// 不建主窗就验「换目录先停」这一条（决定票 07 / 09）。
    mutable std::function<void()> beforeDataPathSwitch;

    /// 应用级媒体缓存（P1-6）：时间线窗 / 快速记录窗经 `acquire()` 拿同一份图片/视频/容器头
    /// 备忘；最后一个窗口释放租约时缓存销毁，所以"关掉窗口就释放"仍然成立。
    ///
    /// **指针 + 前置声明**：`windows/MediaCaches.h` 要 QtGui（`QImageReader`/`QImage`），而
    /// `appcontext.h` 也被不链 QtGui 的数据层源文件包含（`jiwei_goal_repository`）。定义与
    /// 析构放在 `appcontext.cpp`，这一层只保留一个不透明指针。
    MediaCacheStore *mediaCaches = nullptr;

    /// **全应用唯一的播放模型**（决定票 04 / 07）：时间线语音、板内视频、独立视频窗共用
    /// 同一个指针、同一个后端、同一个 id 空间。窗口只订阅，不再各建一个 `VoicePlayback`。
    /// 第一次真的要播时由 `main.cpp` 注入后端的工厂；有它之后 `LiveInstances` 的互停退役。
    media_playback::MediaPlayback *playback = nullptr;

    /// **唯一解码名额**（决定票 07 第 2 条）：`playback` 播视频时占着，抽帧线程开始一次
    /// 解码前先拿；两者共用一个 `shared_ptr`，抽帧线程即使晚于上下文退出也不会碰空指针。
    std::shared_ptr<media_playback::MediaDecodeGate> decodeGate;

    ~AppContext();

    /// 停播并清 source（切数据目录时用；定义在 appcontext.cpp，这一层只要前置声明）。
    void stopPlayback() const;

    /// 从监视器最近一次算出的指纹同步 `goalsStamp`（不读盘、不推进基线）。
    /// 监视器还没建 / goals.json 不在监视清单里时置空（带指纹的读退回「总是解析」）。
    void syncGoalsStamp() const
    {
        goalsStamp = watcher != nullptr ? watcher->contentStamp(goalsPath) : QByteArray();
    }

    /// 一致地设定三个数据文件路径与监视器（数据目录切换与首次装配共用一条路径）。
    void setDataPath(const QString &newPath) const
    {
        dataPath = newPath;
        goalsPath = newPath + QStringLiteral("/goals.json");
        sessionsPath = newPath + QStringLiteral("/sessions.json");
        alarmsPath = newPath + QStringLiteral("/alarms.json");
        if (watcher != nullptr) {
            watcher->setPaths(
                DataPaths{goalsPath, sessionsPath, Settings::filePath(), alarmsPath});
        }
        // `setPaths()` 已经把基线对齐到新目录；把指纹也带过去，下一次读不会拿旧目录的
        // 指纹去复用新目录的内容（ADR-0151）。
        syncGoalsStamp();
    }

    /// 换数据目录前的**否决钩子**：返回 false = 这一次切换不发生（路径 / 设置 / watcher 全不动）。
    ///
    /// 窗口在构造里 `addDataPathGuard()`、析构里 `removeDataPathGuard()`；AppContext 因此
    /// 不必认识 BoardWindow / GoalsPage 等具体类型。钩子只应在 GUI 线程调用，并且必须能在
    /// 被拒绝后安全地再问一次（用户修好保存问题后的重试就是第二次）。
    using DataPathGuard = std::function<bool()>;

    /// 这次换目录要不要写 `settings.json`。
    /// - `WriteSettings`：设置页的正常路径（先验证 → 写设置 → 提交）；
    /// - `ContextOnly`：探针 / 临时切换，只改运行时上下文，保持"不写设置"的历史行为。
    enum class DataPathPersistence
    {
        WriteSettings,
        ContextOnly,
    };

    enum class DataPathSwitchResult
    {
        Switched,           ///< 验证通过、设置已写（如需要）、上下文已提交
        Unchanged,          ///< 目标就是当前目录；没有窗口需要重绑
        InvalidPath,        ///< 空路径
        RejectedByGuard,    ///< 某个窗口说"不能离开旧目录"；它自己负责提示原因
        SettingsWriteFailed ///< 设置文件没写成功；上下文同样没有动
    };

    /// 只问一句「能不能离开当前目录」，不改变 AppContext 的任何状态。
    /// 钩子可以在这里**先存旧数据**（板窗的 `saveNow()`），所以它不是纯查询；但否决时
    /// 调用方（`applyDataPath`）不得推进路径、watcher、指纹或设置文件。
    bool canSwitchDataPath() const
    {
        for (const auto &entry : m_dataPathGuards) {
            if (entry.second && !entry.second()) {
                return false;
            }
        }
        return true;
    }

    /// 登记一个换目录前的否决钩子，返回注销令牌（0 永远表示"没有钩子"）。
    int addDataPathGuard(DataPathGuard guard) const
    {
        const int token = m_nextDataPathGuardToken++;
        m_dataPathGuards.emplace_back(token, std::move(guard));
        return token;
    }

    void removeDataPathGuard(int token) const
    {
        if (token == 0) {
            return;
        }
        for (auto it = m_dataPathGuards.begin(); it != m_dataPathGuards.end(); ++it) {
            if (it->first == token) {
                m_dataPathGuards.erase(it);
                return;
            }
        }
    }

    /// 切换数据存储目录并立即生效（后续读写在新的目录；不复制旧数据）。
    ///
    /// **先验证、后提交**（ADR-0165）：
    /// 1. 问所有窗口能不能离开旧目录（板窗在这里把旧板存回旧目录一次）；
    /// 2. 需要时写 `DataStoragePath`；写不进去也不提交；
    /// 3. 停闹钟、换路径 / watcher 基线 / 指纹，再通知各读者。
    /// 任何一步说不，1 之前的状态原样保留——路径不变、设置文件不写新路径、板内容不丢。
    DataPathSwitchResult applyDataPath(
        const QString &newPath,
        DataPathPersistence persistence = DataPathPersistence::WriteSettings) const
    {
        if (newPath.isEmpty()) {
            return DataPathSwitchResult::InvalidPath;
        }
        if (newPath == dataPath) {
            // 同一路径不重绑；但设置页仍可能是在把"文件里还没有的新值"补上。
            if (persistence == DataPathPersistence::WriteSettings
                && !Settings::instance().setDataStoragePath(newPath)) {
                return DataPathSwitchResult::SettingsWriteFailed;
            }
            return DataPathSwitchResult::Unchanged;
        }
        // 1. 先验证：窗口可以在这里把旧数据存回去。任何一个说不，整次切换不发生。
        if (!canSwitchDataPath()) {
            return DataPathSwitchResult::RejectedByGuard;
        }
        // 2. 再写设置：写失败同样不提交（板窗刚才那次保存只是把旧板写稳了，没有丢内容）。
        if (persistence == DataPathPersistence::WriteSettings
            && !Settings::instance().setDataStoragePath(newPath)) {
            return DataPathSwitchResult::SettingsWriteFailed;
        }
        // 3. 最后提交。
        commitDataPath(newPath);
        return DataPathSwitchResult::Switched;
    }

    /// 启动装配（定义在 `appcontext.cpp`：媒体缓存要完整类型，数据层不能拖进 QtGui）。
    static std::unique_ptr<AppContext> load();

private:
    /// 验证通过后的**提交**：这一步不再失败，也不再问窗口。
    void commitDataPath(const QString &newPath) const
    {
        // 换目录前先停正在响的闹钟：不跨目录续响（决定票 07 第 4 条 / 规格 §8）。
        // 回调由 MainWindow 登记；探针 / 无窗口场景不登记也不影响换路径。
        if (beforeDataPathSwitch) {
            beforeDataPathSwitch();
        }
        setDataPath(newPath);
        // 数据目录换了：正在响的那一条也停（决定票 07 第 4 条）。播放模型的 id 是绝对路径，
        // 旧目录里的那一条已经不该继续出声。
        stopPlayback();
        // 监视器已按新路径重设基线；设置读侧的快照也要丢弃——数据目录换了，
        // 句柄指向的还是旧目录里的 settings.json（对应"切换后不复制旧数据"）。
        Settings::instance().reload();
        // **读者手上的东西过期了**：被监视的三个文件整个换了一批，各窗口的行还指着旧目录。
        // 不推这一脚，时间线要等到下一次外部改动（或关掉重开）才会跟上——而这一票的验收里
        // 有一条正是"换了数据目录之后，旧的图片与录音被标成找不到"。`changed()` 那条路走不通：
        // `setPaths()` 刚把基线对齐到新目录，指纹比对会说"没变"（本来也没变，是文件换了一批）。
        // 数据目录换了：闹钟数据也换了路径，仓库下一次读会落到新目录；页面按 changed() 重取。
        if (alarms != nullptr) {
            alarms->reload();
        }
        if (watcher != nullptr) {
            watcher->notifyStale();
        }
    }

    /// 换目录前的否决钩子。与 `beforeDataPathSwitch` 分开：那个只做事（停闹钟），
    /// 这个能说"不"。`mutable` 与 `dataPath` 同一条理由：页面持有 const 引用。
    mutable std::vector<std::pair<int, DataPathGuard>> m_dataPathGuards;
    mutable int m_nextDataPathGuardToken = 1;
};

} // namespace jiwei
