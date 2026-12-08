// 闹钟写流程（ADR-0139）：把「对话框 → 一次写 → 校验回填 / 写失败提示 → 重试」收成一个
// module。页面只提供两个 adapter：对话框产出一份 draft，仓库执行一条 `AlarmWriteRequest`；
// 流程自己决定什么时候回填说明行、什么时候弹保存失败、失败后要不要按快照回滚。
//
// 纯值：不建 QWidget、不碰 QDialog::exec()、不读文件。测试用假 draft + 假 write 即可跑。
#pragma once

#include <QString>

#include <functional>
#include <optional>
#include <utility>

#include "data/AlarmErrors.h"

namespace jiwei
{

/// 页设置对话框这一次填了什么；`deleted` 表示用户确认删除。
struct AlarmPageDraft
{
    QString name;
    bool deleted = false;
};

/// 闹钟对话框这一次填了什么；`deleted` 表示用户确认删除。
struct AlarmDraft
{
    QString time;
    QString label;
    QString sound;
    bool enabled = true;
    bool deleted = false;
};

/// 页面交给仓库的一条写命令。九种动作对应 `AlarmRepository` 的九个写入口。
struct AlarmWriteRequest
{
    enum class Action
    {
        AddPage,
        RenamePage,
        DeletePage,
        AddAlarm,
        UpdateAlarm,
        DeleteAlarm,
        SetSelectedPage,
        SetPageEnabled,
        SetAlarmEnabled,
    };

    Action action = Action::AddPage;
    QString pageId;
    QString alarmId;
    QString name;
    QString time;
    QString label;
    QString sound;
    bool enabled = true;
};

enum class AlarmEditOutcome
{
    Saved,
    Cancelled,
    NoChange,
    Failed,
};

struct AlarmEditPorts
{
    /// 一次写事务；页面把它映射到 `AlarmRepository` 的对应入口。
    std::function<AlarmMutationResult(const AlarmWriteRequest &)> write;
    /// 下一次 `exec()` 的结果；`nullopt` = 用户取消。
    std::function<std::optional<AlarmPageDraft>()> nextPageDraft;
    std::function<std::optional<AlarmDraft>()> nextAlarmDraft;
    /// 校验失败：回填对话框说明行，然后重开。
    std::function<void(const QString &)> showPageExplanation;
    /// 写失败：提示；`rollback` = 是否按最新快照重画。
    std::function<void(const QString &title, const AlarmMutationResult &, bool rollback)> showFailure;
};

class AlarmEditFlow
{
public:
    explicit AlarmEditFlow(AlarmEditPorts ports) : m_ports(std::move(ports)) {}

    AlarmEditOutcome addPage();
    AlarmEditOutcome editPage(const QString &pageId, const QString &originalName);
    AlarmEditOutcome addAlarm(const QString &pageId);
    AlarmEditOutcome editAlarm(const QString &alarmId);
    /// 无对话框的简单写（切页 / 两个开关 / 行内删除）。失败时按 `rollback` 提示。
    AlarmEditOutcome mutate(const AlarmWriteRequest &request, const QString &failureTitle,
                            bool rollback);

private:
    AlarmMutationResult write(const AlarmWriteRequest &request) const;
    void explain(const QString &message) const;
    void failed(const QString &title, const AlarmMutationResult &result, bool rollback) const;

    AlarmEditPorts m_ports;
};

inline AlarmMutationResult AlarmEditFlow::write(const AlarmWriteRequest &request) const
{
    if (!m_ports.write) {
        AlarmMutationResult result;
        result.kind = AlarmErrorKind::SaveFailed;
        return result;
    }
    return m_ports.write(request);
}

inline void AlarmEditFlow::explain(const QString &message) const
{
    if (m_ports.showPageExplanation) {
        m_ports.showPageExplanation(message);
    }
}

inline void AlarmEditFlow::failed(const QString &title, const AlarmMutationResult &result,
                                  bool rollback) const
{
    if (m_ports.showFailure) {
        m_ports.showFailure(title, result, rollback);
    }
}

inline AlarmEditOutcome AlarmEditFlow::addPage()
{
    for (;;) {
        const std::optional<AlarmPageDraft> draft =
            m_ports.nextPageDraft ? m_ports.nextPageDraft() : std::nullopt;
        if (!draft) {
            return AlarmEditOutcome::Cancelled;
        }
        AlarmWriteRequest request;
        request.action = AlarmWriteRequest::Action::AddPage;
        request.name = draft->name;
        const AlarmMutationResult result = write(request);
        if (result.success) {
            return AlarmEditOutcome::Saved;
        }
        if (alarmErrorIsInput(result.kind)) {
            explain(result.error);
            continue;
        }
        failed(QStringLiteral("这个闹钟页没能保存"), result, false);
    }
}

inline AlarmEditOutcome AlarmEditFlow::editPage(const QString &pageId, const QString &originalName)
{
    for (;;) {
        const std::optional<AlarmPageDraft> draft =
            m_ports.nextPageDraft ? m_ports.nextPageDraft() : std::nullopt;
        if (!draft) {
            return AlarmEditOutcome::Cancelled;
        }
        if (!draft->deleted && draft->name == originalName) {
            return AlarmEditOutcome::NoChange;
        }
        AlarmWriteRequest request;
        request.action = draft->deleted ? AlarmWriteRequest::Action::DeletePage
                                        : AlarmWriteRequest::Action::RenamePage;
        request.pageId = pageId;
        request.name = draft->name;
        const AlarmMutationResult result = write(request);
        if (result.success) {
            return AlarmEditOutcome::Saved;
        }
        if (alarmErrorIsInput(result.kind)) {
            explain(result.error);
            continue;
        }
        failed(QStringLiteral("这个闹钟页没能保存"), result, true);
    }
}

inline AlarmEditOutcome AlarmEditFlow::addAlarm(const QString &pageId)
{
    for (;;) {
        const std::optional<AlarmDraft> draft =
            m_ports.nextAlarmDraft ? m_ports.nextAlarmDraft() : std::nullopt;
        if (!draft || draft->deleted) {
            return AlarmEditOutcome::Cancelled;
        }
        AlarmWriteRequest request;
        request.action = AlarmWriteRequest::Action::AddAlarm;
        request.pageId = pageId;
        request.time = draft->time;
        request.label = draft->label;
        request.sound = draft->sound;
        request.enabled = draft->enabled;
        const AlarmMutationResult result = write(request);
        if (result.success) {
            return AlarmEditOutcome::Saved;
        }
        failed(QStringLiteral("这条闹钟没能保存"), result, false);
    }
}

inline AlarmEditOutcome AlarmEditFlow::editAlarm(const QString &alarmId)
{
    for (;;) {
        const std::optional<AlarmDraft> draft =
            m_ports.nextAlarmDraft ? m_ports.nextAlarmDraft() : std::nullopt;
        if (!draft) {
            return AlarmEditOutcome::Cancelled;
        }
        const bool deleted = draft->deleted;
        AlarmWriteRequest request;
        request.action = deleted ? AlarmWriteRequest::Action::DeleteAlarm
                                 : AlarmWriteRequest::Action::UpdateAlarm;
        request.alarmId = alarmId;
        request.time = draft->time;
        request.label = draft->label;
        request.sound = draft->sound;
        request.enabled = draft->enabled;
        const AlarmMutationResult result = write(request);
        if (result.success) {
            return AlarmEditOutcome::Saved;
        }
        failed(deleted ? QStringLiteral("这次修改没能保存")
                       : QStringLiteral("这条闹钟没能保存"),
               result, deleted);
    }
}

inline AlarmEditOutcome AlarmEditFlow::mutate(const AlarmWriteRequest &request,
                                              const QString &failureTitle, bool rollback)
{
    const AlarmMutationResult result = write(request);
    if (result.success) {
        return AlarmEditOutcome::Saved;
    }
    failed(failureTitle, result, rollback);
    return AlarmEditOutcome::Failed;
}

} // namespace jiwei
