// 分析板写回：卡的「写回」到底往目标里写什么、写到了哪里。
//
// 这一层是**唯一**回答下面三件事的地方：
//   - 这张卡现在能不能写（角色与正文），写完后的凭据长什么样；
//   - 三个落点（决策 / 子目标 / 过程分析）各自怎么落；
//   - 「写回之后正文又改过没有」。
//
// 真正的 FFI 调用由调用方实现的 `BoardWriteSink` 承担（生产是
// `GoalRepositoryWriteSink`，测试是内存里的假端口），所以本层不碰
// GoalRepository、不碰 Qt Widgets，`QTEST_APPLESS` 直接测。
#pragma once

#include <QDateTime>
#include <QString>

#include "data/BoardModel.h"

namespace jiwei
{

/// 写回的落点：这一次写到了哪里。
struct BoardWriteTarget
{
    /// Decision = 新时间线条目的 id；SubGoal = 新目标的 id；ProcessAnalysis = 板所属目标。
    QString id;
    /// Decision 用条目自己的时间戳；其余用这一次写回的时刻（epoch 秒）。
    qint64 at = 0;
};

/// 端口回话的三种结果。
enum class BoardWriteSinkStatus
{
    Written,
    SessionUnavailable, // 写会话打不开（核心没装载 / 句柄拿不到）
    Rejected,           // 写会话打开了，核心拒绝了这次写入
};

struct BoardWriteOutcome
{
    BoardWriteSinkStatus status = BoardWriteSinkStatus::SessionUnavailable;
    BoardWriteTarget target;
    QString error;
};

/// 写回端口：三个落点收成一个 `write`，实现方负责真正的写会话。
class BoardWriteSink
{
public:
    virtual ~BoardWriteSink() = default;
    virtual BoardWriteOutcome write(BoardWriteBackKind kind, const QString &goalId,
                                    const QString &text) = 0;
};

struct BoardWriteBackResult
{
    /// `Ready` 只由 `boardWriteBackReady()` 返回：调用方先问这一句，再弹确认框。
    enum class Status
    {
        Ready,
        NotCallable,        // 不是便签 / 角色与落点不符 / None：调用前就拒绝
        EmptyText,          // 正文 trim 后为空：调用前就拒绝
        SessionUnavailable, // 端口没打开写会话
        Rejected,           // 核心拒绝
        Written,
    };

    Status status = Status::NotCallable;
    BoardWriteBack writeBack; // 仅 Written 有值
    QString error;            // 仅 Rejected 有值

    bool written() const { return status == Status::Written; }
};

/// 调用前的准入判定。弹确认框之前先问它：不 Ready 就不要再问用户。
BoardWriteBackResult::Status boardWriteBackReady(const BoardCard &card, BoardWriteBackKind kind);

/// 写回一次。`goalId` 是板所属的目标；端口返回的落点决定凭据的 id / 时刻 / 文案。
BoardWriteBackResult boardWriteBack(const BoardCard &card, BoardWriteBackKind kind,
                                    const QString &goalId, BoardWriteSink &sink);

/// 确认框的标题与正文（含目标名）；只给窗口用，端口不关心文案。
QString boardWriteBackTitle(BoardWriteBackKind kind);
QString boardWriteBackQuestion(BoardWriteBackKind kind, const QString &goalTitle);

/// 写回之后卡面文字又变了 → 需要再写一次（追加，不改旧记录）。
inline bool boardHasUnwrittenChange(const BoardCard &card)
{
    return card.writeBack.kind != BoardWriteBackKind::None && card.text != card.writeBack.text;
}

/// 卡上与右栏那一行写回状态：「未写回 / 有未写回的修改 / 已写入 · 03-18」。
inline QString boardOutcomeStatusText(const BoardCard &card)
{
    if (card.writeBack.kind == BoardWriteBackKind::None) {
        return QStringLiteral("未写回");
    }
    if (boardHasUnwrittenChange(card)) {
        return QStringLiteral("有未写回的修改");
    }
    return card.writeBack.label.isEmpty()
        ? QStringLiteral("已写入")
        : QStringLiteral("已写入 · %1").arg(card.writeBack.label);
}

/// 写回徽标的文案：“决策 · 03-18” / “子目标 · 03-18” / “过程分析 · 03-18”。
/// 空/None 返回空串（卡面据此隐藏徽标）。
inline QString boardWriteBackLabel(BoardWriteBackKind kind, qint64 atEpoch)
{
    QString prefix;
    switch (kind) {
    case BoardWriteBackKind::Decision: prefix = QStringLiteral("决策"); break;
    case BoardWriteBackKind::SubGoal: prefix = QStringLiteral("子目标"); break;
    case BoardWriteBackKind::ProcessAnalysis: prefix = QStringLiteral("过程分析"); break;
    case BoardWriteBackKind::None: return QString();
    }
    if (atEpoch <= 0) {
        atEpoch = QDateTime::currentSecsSinceEpoch();
    }
    return QStringLiteral("%1 · %2")
        .arg(prefix, QDateTime::fromSecsSinceEpoch(atEpoch).toString(QStringLiteral("MM-dd")));
}

} // namespace jiwei
