#include "windows/BoardSource.h"

#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include "data/GoalRepository.h"
#include "data/BoardLinkPreset.h"
#include "theme/Theme.h"
#include "windows/MissingAttachment.h"
#include "windows/TimelineRows.h"
#include "windows/AttachmentStore.h"

namespace jiwei
{

namespace
{

constexpr char kMimeType[] = "application/x-jiwei-board-source";
const QChar kKeySeparator(u'\x1f');

QString cardKindField(BoardCardKind kind)
{
    switch (kind) {
    case BoardCardKind::Entry: return QStringLiteral("entry");
    case BoardCardKind::Attachment: return QStringLiteral("attachment");
    case BoardCardKind::Goal: return QStringLiteral("goal");
    case BoardCardKind::Note: break;
    }
    return QString();
}

bool cardKindFromField(const QString &field, BoardCardKind *out)
{
    if (field == QLatin1String("entry")) { *out = BoardCardKind::Entry; return true; }
    if (field == QLatin1String("attachment")) { *out = BoardCardKind::Attachment; return true; }
    if (field == QLatin1String("goal")) { *out = BoardCardKind::Goal; return true; }
    return false;
}

QString referenceText(const BoardCard &card)
{
    if (!card.text.isEmpty()) {
        return card.text;
    }
    if (!card.snapshot.text.isEmpty()) {
        return card.snapshot.text;
    }
    if (!card.snapshot.title.isEmpty()) {
        return card.snapshot.title;
    }
    return card.snapshot.meta;
}

} // namespace

QString boardSourceMimeType()
{
    return QString::fromLatin1(kMimeType);
}

QByteArray boardSourceDragData(const BoardSourceRef &ref)
{
    QJsonObject object;
    object.insert(QStringLiteral("Kind"), cardKindField(ref.kind));
    object.insert(QStringLiteral("GoalId"), ref.goalId);
    object.insert(QStringLiteral("EntryId"), ref.entryId);
    object.insert(QStringLiteral("Path"), ref.path);
    object.insert(QStringLiteral("SourceKind"), ref.sourceKind);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool boardSourceFromDragData(const QByteArray &data, BoardSourceRef *out)
{
    if (out == nullptr) {
        return false;
    }
    QJsonParseError error;
    const QJsonDocument json = QJsonDocument::fromJson(data, &error);
    if (error.error != QJsonParseError::NoError || !json.isObject()) {
        return false;
    }
    const QJsonObject object = json.object();
    BoardSourceRef ref;
    if (!cardKindFromField(object.value(QStringLiteral("Kind")).toString(), &ref.kind)) {
        return false;
    }
    ref.goalId = object.value(QStringLiteral("GoalId")).toString();
    ref.entryId = object.value(QStringLiteral("EntryId")).toString();
    ref.path = object.value(QStringLiteral("Path")).toString();
    ref.sourceKind = object.value(QStringLiteral("SourceKind")).toInt(-1);
    if (ref.goalId.isEmpty()) {
        return false;
    }
    if (ref.kind == BoardCardKind::Entry && ref.entryId.isEmpty()) {
        return false;
    }
    if (ref.kind == BoardCardKind::Attachment && ref.path.isEmpty()) {
        return false;
    }
    *out = ref;
    return true;
}

QString boardSourceKey(const BoardSourceRef &ref)
{
    switch (ref.kind) {
    case BoardCardKind::Entry:
        if (ref.goalId.isEmpty() || ref.entryId.isEmpty()) {
            return QString();
        }
        return QStringLiteral("entry") + kKeySeparator + ref.goalId + kKeySeparator + ref.entryId;
    case BoardCardKind::Attachment:
        if (ref.goalId.isEmpty() || ref.path.isEmpty()) {
            return QString();
        }
        return QStringLiteral("attachment") + kKeySeparator + ref.goalId + kKeySeparator
            + QString::number(ref.sourceKind) + kKeySeparator + ref.path;
    case BoardCardKind::Goal:
        if (ref.goalId.isEmpty()) {
            return QString();
        }
        return QStringLiteral("goal") + kKeySeparator + ref.goalId;
    case BoardCardKind::Note:
        break;
    }
    return QString();
}

QString boardCardSourceKey(const BoardCard &card)
{
    BoardSourceRef ref;
    ref.kind = card.kind;
    ref.sourceKind = card.sourceKind;
    switch (card.kind) {
    case BoardCardKind::Entry:
        ref.goalId = card.sourceGoalId;
        ref.entryId = card.sourceEntryId;
        break;
    case BoardCardKind::Attachment:
        ref.goalId = card.sourceGoalId;
        ref.path = card.sourcePath;
        break;
    case BoardCardKind::Goal:
        ref.goalId = card.sourceGoalId;
        break;
    case BoardCardKind::Note:
        return QString();
    }
    return boardSourceKey(ref);
}

bool boardCardMatchesSource(const BoardCard &card, const BoardSourceRef &ref)
{
    const QString key = boardSourceKey(ref);
    return !key.isEmpty() && boardCardSourceKey(card) == key;
}

const BoardCard *boardCardForSource(const BoardDocument &document, const BoardSourceRef &ref)
{
    const QString key = boardSourceKey(ref);
    if (key.isEmpty()) {
        return nullptr;
    }
    for (const BoardCard &card : document.cards) {
        if (boardCardSourceKey(card) == key) {
            return &card;
        }
    }
    return nullptr;
}

QString boardEntryDate(qint64 timestamp)
{
    if (timestamp <= 0) {
        return QString();
    }
    return QDateTime::fromSecsSinceEpoch(timestamp).toString(QStringLiteral("MM-dd"));
}

QString boardAttachmentFileName(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    return name.isEmpty() ? path : name;
}

QString boardAttachmentKindLabel(int kind)
{
    switch (kind) {
    case AttachmentKind::kImage: return QStringLiteral("图片");
    case AttachmentKind::kVideo: return QStringLiteral("视频");
    case AttachmentKind::kVoice: return QStringLiteral("语音");
    case AttachmentKind::kOther: return QStringLiteral("附件");
    default: return QStringLiteral("附件");
    }
}

QString boardGoalStatusLabel(int status)
{
    switch (status) {
    case 0: return QStringLiteral("进行中");
    case 1: return QStringLiteral("已完成");
    case 2: return QStringLiteral("已失败");
    case 3: return QStringLiteral("已搁置");
    default: return QStringLiteral("未知");
    }
}

QString boardSourceStateText(BoardSourceState state)
{
    switch (state) {
    case BoardSourceState::Live: return QString();
    case BoardSourceState::Deleted: return QStringLiteral("来源已删除");
    case BoardSourceState::Unavailable: return QStringLiteral("来源暂时读不到");
    case BoardSourceState::MissingFile: return missing_attachment::missingText();
    }
    return QString();
}

QColor boardCardRoleColor(BoardCardRole role)
{
    switch (role) {
    case BoardCardRole::Question: return QColor(0x14, 0xB8, 0xA6);
    case BoardCardRole::Hypothesis: return QColor(0xF5, 0x9E, 0x0B);
    case BoardCardRole::Conclusion: return QColor(0x7C, 0x3A, 0xED);
    case BoardCardRole::Action: return QColor(0x10, 0xB9, 0x81);
    case BoardCardRole::Note: break;
    }
    return Theme::color(ThemeColor::MutedText);
}

QString boardCardRoleLabel(BoardCardRole role)
{
    switch (role) {
    case BoardCardRole::Note: return QStringLiteral("便签");
    case BoardCardRole::Question: return QStringLiteral("问题");
    case BoardCardRole::Hypothesis: return QStringLiteral("假设");
    case BoardCardRole::Conclusion: return QStringLiteral("结论");
    case BoardCardRole::Action: return QStringLiteral("行动");
    }
    return QStringLiteral("便签");
}

QString boardLinkKindLabel(BoardLinkKind kind)
{
    switch (kind) {
    case BoardLinkKind::Supports: return QStringLiteral("支持");
    case BoardLinkKind::Refutes: return QStringLiteral("反驳");
    case BoardLinkKind::Causes: return QStringLiteral("导致");
    case BoardLinkKind::Related: return QStringLiteral("相关");
    }
    return QStringLiteral("相关");
}

QColor boardLinkKindColor(BoardLinkKind kind)
{
    return QColor(boardLinkKindColorHex(kind));
}

QString boardLinkShapeLabel(BoardLinkShape shape)
{
    switch (shape) {
    case BoardLinkShape::Curve: return QStringLiteral("曲线");
    case BoardLinkShape::Straight: return QStringLiteral("直线");
    case BoardLinkShape::Manual: return QStringLiteral("手动");
    }
    return QStringLiteral("曲线");
}

QString boardLinkText(const BoardLink &link)
{
    const QString custom = link.text.trimmed();
    return custom.isEmpty() ? boardLinkKindLabel(link.kind) : custom;
}

QString boardLinkVisibleText(const BoardLink &link)
{
    return link.showText ? boardLinkText(link) : link.text.trimmed();
}

QString boardLinkDirectionLabel(bool bidirectional)
{
    return bidirectional ? QStringLiteral("双向") : QStringLiteral("单向");
}

QString boardRoleFilterLabel(BoardRoleMask mask)
{
    if (mask == 0) {
        return QStringLiteral("全部");
    }
    QStringList labels;
    for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                     BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                     BoardCardRole::Action}) {
        if ((mask & boardRoleBit(role)) != 0) {
            labels << boardCardRoleLabel(role);
        }
    }
    if (labels.size() == 5) {
        return QStringLiteral("全部便签");
    }
    return labels.join(QStringLiteral(" · "));
}

bool boardHasLink(const BoardDocument &document, const QString &from, const QString &to,
                  BoardLinkKind kind)
{
    if (from.isEmpty() || to.isEmpty() || from == to) {
        return false;
    }
    for (const BoardLink &link : document.links) {
        if (link.from == from && link.to == to && link.kind == kind) {
            return true;
        }
    }
    return false;
}

bool boardHasLinkBetween(const BoardDocument &document, const QString &from, const QString &to)
{
    if (from.isEmpty() || to.isEmpty() || from == to) {
        return false;
    }
    for (const BoardLink &link : document.links) {
        if ((link.from == from && link.to == to)
            || (link.from == to && link.to == from)) {
            return true;
        }
    }
    return false;
}

bool boardCardIsOutcome(const BoardCard &card)
{
    return boardCardMatchesRoleMask(
        card, boardRoleBit(BoardCardRole::Conclusion) | boardRoleBit(BoardCardRole::Action));
}

QString boardCardSearchText(const BoardCard &card)
{
    QStringList parts;
    parts << card.label << card.text << card.snapshot.title << card.snapshot.text
          << card.snapshot.meta << card.snapshot.date;
    if (card.kind != BoardCardKind::Note) {
        parts << (card.kind == BoardCardKind::Entry ? QStringLiteral("记录")
                                                    : (card.kind == BoardCardKind::Goal
                                                           ? QStringLiteral("子目标")
                                                           : boardAttachmentKindLabel(
                                                                 card.sourceKind)));
    }
    parts << boardCardRoleLabel(card.role);
    QString text = parts.join(QLatin1Char(' '));
    text += QLatin1Char(' ') + card.sourcePath;
    return text;
}

QString boardCardSearchTextFolded(const BoardCard &card)
{
    // 用 case folding 而不是 toLower：Qt 的 CaseInsensitive 比较就是按折叠后的字符走，
    // 这样缓存路径与原来的 `contains(..., Qt::CaseInsensitive)` 保持同一语义。
    return boardCardSearchText(card).toCaseFolded();
}

bool boardCardMatchesSearch(const BoardCard &card, const QString &search)
{
    const QString needle = search.trimmed();
    if (needle.isEmpty()) {
        return true;
    }
    // 与缓存路径同一条口径：两边都折叠大小写后再 contains，避免每张卡重复拼整段文本。
    return boardCardSearchTextFolded(card).contains(needle.toCaseFolded());
}

QVector<GoalRow> boardDirectChildGoals(const QVector<GoalRow> &rows, const QString &goalId)
{
    QVector<GoalRow> children;
    int goalIndex = -1;
    int goalDepth = 0;
    for (int i = 0; i < rows.size(); ++i) {
        if (rows.at(i).id == goalId) {
            goalIndex = i;
            goalDepth = rows.at(i).depth;
            break;
        }
    }
    if (goalIndex < 0) {
        return children;
    }
    for (int i = goalIndex + 1; i < rows.size(); ++i) {
        const GoalRow &row = rows.at(i);
        if (row.depth <= goalDepth) {
            break;
        }
        if (row.depth == goalDepth + 1) {
            children.append(row);
        }
    }
    return children;
}

BoardCardSnapshot boardEntrySnapshot(const TimelineEntrySnapshot &entry)
{
    BoardCardSnapshot snapshot;
    snapshot.text = entry.content;
    snapshot.date = boardEntryDate(entry.timestamp);
    snapshot.entryType = entry.type;
    snapshot.attachmentCount = int(entry.attachments.size());
    if (snapshot.attachmentCount > 0) {
        snapshot.meta = QStringLiteral("%1 个附件").arg(snapshot.attachmentCount);
    }
    return snapshot;
}

BoardCardSnapshot boardAttachmentSnapshot(int kind, const QString &path, bool fileExists,
                                          const QString &durationText)
{
    BoardCardSnapshot snapshot;
    snapshot.title = boardAttachmentFileName(path);
    QString meta = boardAttachmentKindLabel(kind);
    if (!durationText.isEmpty()) {
        meta += QStringLiteral(" · ") + durationText;
    }
    if (!fileExists) {
        meta += QStringLiteral(" · ") + missing_attachment::missingText();
    }
    snapshot.meta = meta;
    snapshot.tone = kind == AttachmentKind::kVideo ? 1 : (kind == AttachmentKind::kVoice ? 2 : 0);
    return snapshot;
}

BoardCardSnapshot boardGoalSnapshot(const GoalRow &row, const QString &durationText)
{
    BoardCardSnapshot snapshot;
    snapshot.title = row.displayTitle.isEmpty() ? row.title : row.displayTitle;
    snapshot.status = boardGoalStatusLabel(row.status);
    snapshot.duration = durationText;
    QString meta = snapshot.status;
    if (!snapshot.duration.isEmpty()) {
        meta += QStringLiteral(" · ") + snapshot.duration;
    }
    snapshot.meta = meta;
    return snapshot;
}

BoardCard boardEntryCard(const QString &goalId, const TimelineEntrySnapshot &entry,
                         const QRectF &rect)
{
    BoardCard card;
    card.id = newBoardId(QStringLiteral("card"));
    card.kind = BoardCardKind::Entry;
    card.role = BoardCardRole::Note;
    card.rect = rect;
    card.sourceGoalId = goalId;
    card.sourceEntryId = entry.id;
    card.snapshot = boardEntrySnapshot(entry);
    card.sourceState = BoardSourceState::Live;
    return card;
}

BoardCard boardAttachmentCard(const QString &goalId, const BoardSourceRef &attachment,
                              bool fileExists, const QString &durationText, const QRectF &rect)
{
    BoardCard card;
    card.id = newBoardId(QStringLiteral("card"));
    card.kind = BoardCardKind::Attachment;
    card.role = BoardCardRole::Note;
    card.rect = rect;
    card.sourceGoalId = goalId;
    card.sourcePath = attachment.path;
    card.sourceKind = attachment.sourceKind;
    card.snapshot = boardAttachmentSnapshot(attachment.sourceKind, attachment.path, fileExists,
                                            durationText);
    card.sourceState = fileExists ? BoardSourceState::Live : BoardSourceState::MissingFile;
    return card;
}

BoardCard boardGoalCard(const QString &goalId, const GoalRow &row, const QString &durationText,
                        const QRectF &rect)
{
    BoardCard card;
    card.id = newBoardId(QStringLiteral("card"));
    card.kind = BoardCardKind::Goal;
    card.role = BoardCardRole::Note;
    card.rect = rect;
    // 子目标卡引用的是子目标自己；板所属目标由板文件本身记住。
    Q_UNUSED(goalId)
    card.sourceGoalId = row.id;
    card.snapshot = boardGoalSnapshot(row, durationText);
    card.sourceState = BoardSourceState::Live;
    return card;
}

bool boardApplyEntry(BoardCard &card, const TimelineEntrySnapshot &entry)
{
    const BoardCardSnapshot next = boardEntrySnapshot(entry);
    const bool changed = card.snapshot != next
        || card.sourceState != BoardSourceState::Live;
    card.snapshot = next;
    card.sourceState = BoardSourceState::Live;
    return changed;
}

bool boardApplyAttachment(BoardCard &card, bool fileExists, const QString &durationText)
{
    const BoardCardSnapshot next =
        boardAttachmentSnapshot(card.sourceKind, card.sourcePath, fileExists, durationText);
    const BoardSourceState state =
        fileExists ? BoardSourceState::Live : BoardSourceState::MissingFile;
    const bool changed = card.snapshot != next || card.sourceState != state;
    card.snapshot = next;
    card.sourceState = state;
    return changed;
}

bool boardApplyGoal(BoardCard &card, const GoalRow &row, const QString &durationText)
{
    const BoardCardSnapshot next = boardGoalSnapshot(row, durationText);
    const bool changed = card.snapshot != next
        || card.sourceState != BoardSourceState::Live;
    card.snapshot = next;
    card.sourceState = BoardSourceState::Live;
    return changed;
}

void boardMarkSourceState(BoardCard &card, BoardSourceState state)
{
    card.sourceState = state;
}

bool boardVideoSourceStillReferenced(const QVector<BoardCard> &cards, const QString &dataPath,
                                     const QString &id)
{
    if (id.isEmpty()) {
        return false;
    }
    for (const BoardCard &card : cards) {
        if (card.kind != BoardCardKind::Attachment
            || (card.sourceKind != AttachmentKind::kVideo
                && card.sourceKind != AttachmentKind::kVoice)
            || card.sourcePath.isEmpty()) {
            continue;
        }
        // 墓碑（来源删了）与文件丢失都不算还在；Unavailable 只是这一拍读不到来源，
        // 不能把它当成删除。
        if (card.sourceState == BoardSourceState::Deleted
            || card.sourceState == BoardSourceState::MissingFile) {
            continue;
        }
        if (attachment_store::attachmentFullPath(dataPath, card.sourcePath) == id) {
            return true;
        }
    }
    return false;
}

BoardCard boardCardKeptAsNote(const BoardCard &card)
{
    BoardCard note = card;
    note.kind = BoardCardKind::Note;
    note.role = BoardCardRole::Note;
    note.label.clear();
    note.text = referenceText(card);
    note.sourceGoalId.clear();
    note.sourceEntryId.clear();
    note.sourcePath.clear();
    note.sourceKind = -1;
    note.sourceState = BoardSourceState::Live;
    note.snapshot = BoardCardSnapshot{};
    return note;
}

} // namespace jiwei
