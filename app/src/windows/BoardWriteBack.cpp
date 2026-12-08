#include "windows/BoardWriteBack.h"

namespace jiwei
{

namespace
{

/// 准入与 trim 只写一份：`boardWriteBackReady` 与 `boardWriteBack` 都走这里，
/// 所以「先问一句再弹框」与「真写时再验一次」不会给出两种答案。
BoardWriteBackResult::Status admitted(const BoardCard &card, BoardWriteBackKind kind,
                                      QString *text)
{
    if (card.kind != BoardCardKind::Note || kind == BoardWriteBackKind::None) {
        return BoardWriteBackResult::Status::NotCallable;
    }
    if (kind == BoardWriteBackKind::Decision && card.role != BoardCardRole::Conclusion) {
        return BoardWriteBackResult::Status::NotCallable;
    }
    if (kind == BoardWriteBackKind::SubGoal && card.role != BoardCardRole::Action) {
        return BoardWriteBackResult::Status::NotCallable;
    }
    const QString trimmed = card.text.trimmed();
    if (trimmed.isEmpty()) {
        return BoardWriteBackResult::Status::EmptyText;
    }
    if (text != nullptr) {
        *text = trimmed;
    }
    return BoardWriteBackResult::Status::Ready;
}

} // namespace

BoardWriteBackResult::Status boardWriteBackReady(const BoardCard &card, BoardWriteBackKind kind)
{
    return admitted(card, kind, nullptr);
}

BoardWriteBackResult boardWriteBack(const BoardCard &card, BoardWriteBackKind kind,
                                    const QString &goalId, BoardWriteSink &sink)
{
    BoardWriteBackResult result;
    QString text;
    result.status = admitted(card, kind, &text);
    if (result.status != BoardWriteBackResult::Status::Ready) {
        return result;
    }

    const BoardWriteOutcome outcome = sink.write(kind, goalId, text);
    if (outcome.status == BoardWriteSinkStatus::SessionUnavailable) {
        result.status = BoardWriteBackResult::Status::SessionUnavailable;
        return result;
    }
    if (outcome.status == BoardWriteSinkStatus::Rejected) {
        result.status = BoardWriteBackResult::Status::Rejected;
        result.error = outcome.error;
        return result;
    }

    BoardWriteBack writeBack;
    writeBack.kind = kind;
    writeBack.text = text; // 写回去的是 trim 过的正文，卡面也按同一份算“有没有改动”
    writeBack.targetId = outcome.target.id;
    writeBack.at = outcome.target.at > 0 ? outcome.target.at
                                         : QDateTime::currentSecsSinceEpoch();
    writeBack.label = boardWriteBackLabel(kind, writeBack.at);

    result.status = BoardWriteBackResult::Status::Written;
    result.writeBack = writeBack;
    return result;
}

QString boardWriteBackTitle(BoardWriteBackKind kind)
{
    switch (kind) {
    case BoardWriteBackKind::Decision: return QStringLiteral("存为决策");
    case BoardWriteBackKind::SubGoal: return QStringLiteral("建为子目标");
    case BoardWriteBackKind::ProcessAnalysis: return QStringLiteral("插入过程分析");
    case BoardWriteBackKind::None: break;
    }
    return QString();
}

QString boardWriteBackQuestion(BoardWriteBackKind kind, const QString &goalTitle)
{
    switch (kind) {
    case BoardWriteBackKind::Decision:
        return QStringLiteral("把这段结论**追加**为「%1」时间线上的一条决策？").arg(goalTitle);
    case BoardWriteBackKind::SubGoal:
        return QStringLiteral("在「%1」下新建一个短期子目标？").arg(goalTitle);
    case BoardWriteBackKind::ProcessAnalysis:
        return QStringLiteral("把这段内容追加到「%1」的过程分析？").arg(goalTitle);
    case BoardWriteBackKind::None: break;
    }
    return QString();
}

} // namespace jiwei
