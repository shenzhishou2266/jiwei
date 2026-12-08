#include "windows/BoardSourceModel.h"

#include <QMimeData>

#include "durationtext.h"
#include "windows/TimelineRows.h"

namespace jiwei
{

namespace
{

QString joinMeta(const QStringList &parts)
{
    QStringList kept;
    for (const QString &part : parts) {
        if (!part.isEmpty()) {
            kept << part;
        }
    }
    return kept.join(QStringLiteral(" · "));
}

} // namespace

BoardSourceModel::BoardSourceModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

void BoardSourceModel::setSources(const QVector<TimelineEntrySnapshot> &entries,
                                  const QVector<GoalRow> &goals, const QString &goalId)
{
    beginResetModel();
    m_entries = entries;
    m_goals = goals;
    m_goalId = goalId;
    rebuildIndexes();
    rebuildFilter();
    endResetModel();
}

void BoardSourceModel::setTab(int tab)
{
    tab = qBound(0, tab, 2);
    if (tab == m_tab) {
        return;
    }
    beginResetModel();
    m_tab = tab;
    rebuildFilter();
    endResetModel();
}

void BoardSourceModel::setEntryKindFilter(int kind)
{
    if (kind == m_entryKind) {
        return;
    }
    beginResetModel();
    m_entryKind = kind;
    rebuildFilter();
    endResetModel();
}

void BoardSourceModel::setSearch(const QString &search)
{
    if (search == m_search) {
        return;
    }
    beginResetModel();
    m_search = search;
    m_searchFolded = search.toCaseFolded();
    rebuildFilter();
    endResetModel();
}

bool BoardSourceModel::setOnBoardKeys(const QSet<QString> &keys)
{
    if (keys == m_onBoardKeys) {
        return false;
    }
    // 只通知**当前 tab 里 key 真的变了**的行；“已在板上”徽标会让行高变化，
    // 视图仍要重排一次，但不再让每一行都重绘/重新查角色。
    QSet<QString> changed = m_onBoardKeys;
    changed.subtract(keys);
    QSet<QString> added = keys;
    added.subtract(m_onBoardKeys);
    changed.unite(added);
    m_onBoardKeys = keys;

    const QVector<RowRef> &rows = tabRows();
    bool anyActiveRow = false;
    for (int i = 0; i < m_filtered.size(); ++i) {
        const RowRef &row = rows.at(m_filtered.at(i));
        if (changed.contains(row.key)) {
            const QModelIndex changedIndex = index(i, 0);
            emit dataChanged(changedIndex, changedIndex, {OnBoardRole});
            anyActiveRow = true;
        }
    }
    return anyActiveRow;
}

int BoardSourceModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_filtered.size();
}

QVariant BoardSourceModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_filtered.size()) {
        return QVariant();
    }
    const RowRef &row = tabRows().at(m_filtered.at(index.row()));
    switch (role) {
    case TitleRole:
    case Qt::DisplayRole:
        return titleFor(row);
    case MetaRole:
        return metaFor(row);
    case OnBoardRole:
        return m_onBoardKeys.contains(row.key);
    case Qt::ToolTipRole:
        return QStringLiteral("%1\n%2\n拖到画布或双击加入；同一来源只留一张卡。")
            .arg(titleFor(row), metaFor(row));
    default:
        break;
    }
    return QVariant();
}

Qt::ItemFlags BoardSourceModel::flags(const QModelIndex &index) const
{
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
}

QStringList BoardSourceModel::mimeTypes() const
{
    return {boardSourceMimeType()};
}

QMimeData *BoardSourceModel::mimeData(const QModelIndexList &indexes) const
{
    if (indexes.isEmpty()) {
        return nullptr;
    }
    const BoardSourceRef ref = refAt(indexes.constFirst().row());
    if (boardSourceKey(ref).isEmpty()) {
        return nullptr;
    }
    auto *mime = new QMimeData;
    mime->setData(boardSourceMimeType(), boardSourceDragData(ref));
    return mime;
}

Qt::DropActions BoardSourceModel::supportedDragActions() const
{
    return Qt::CopyAction;
}

BoardSourceRef BoardSourceModel::refAt(int row) const
{
    if (row < 0 || row >= m_filtered.size()) {
        return BoardSourceRef();
    }
    return refFor(tabRows().at(m_filtered.at(row)));
}

int BoardSourceModel::tabCount(int tab) const
{
    if (tab < TimelineTab || tab > GoalTab) {
        return 0;
    }
    return m_counts[tab];
}

const QVector<BoardSourceModel::RowRef> &BoardSourceModel::tabRows() const
{
    switch (m_tab) {
    case AttachmentTab: return m_attachmentRows;
    case GoalTab: return m_goalRows;
    case TimelineTab:
    default: return m_timelineRows;
    }
}

BoardSourceRef BoardSourceModel::refFor(const RowRef &row) const
{
    BoardSourceRef ref;
    if (row.attachment >= 0 && row.entry >= 0
        && row.entry < m_entries.size()
        && row.attachment < m_entries.at(row.entry).attachments.size()) {
        const TimelineAttachment &attachment =
            m_entries.at(row.entry).attachments.at(row.attachment);
        ref.kind = BoardCardKind::Attachment;
        ref.goalId = m_goalId;
        ref.path = attachment.path;
        ref.sourceKind = attachment.kind;
        return ref;
    }
    if (row.entry >= 0 && row.entry < m_entries.size()) {
        const TimelineEntrySnapshot &entry = m_entries.at(row.entry);
        ref.kind = BoardCardKind::Entry;
        ref.goalId = m_goalId;
        ref.entryId = entry.id;
        return ref;
    }
    if (row.goal >= 0 && row.goal < m_goals.size()) {
        const GoalRow &goal = m_goals.at(row.goal);
        ref.kind = BoardCardKind::Goal;
        ref.goalId = goal.id;
        return ref;
    }
    return ref;
}

QString BoardSourceModel::titleFor(const RowRef &row) const
{
    if (row.attachment >= 0 && row.entry >= 0
        && row.entry < m_entries.size()
        && row.attachment < m_entries.at(row.entry).attachments.size()) {
        return boardAttachmentFileName(
            m_entries.at(row.entry).attachments.at(row.attachment).path);
    }
    if (row.entry >= 0 && row.entry < m_entries.size()) {
        const QString text = m_entries.at(row.entry).content.simplified();
        return text.isEmpty() ? QStringLiteral("（无正文）") : text;
    }
    if (row.goal >= 0 && row.goal < m_goals.size()) {
        const GoalRow &goal = m_goals.at(row.goal);
        return goal.displayTitle.isEmpty() ? goal.title : goal.displayTitle;
    }
    return QString();
}

QString BoardSourceModel::metaFor(const RowRef &row) const
{
    if (row.attachment >= 0 && row.entry >= 0
        && row.entry < m_entries.size()
        && row.attachment < m_entries.at(row.entry).attachments.size()) {
        const TimelineEntrySnapshot &entry = m_entries.at(row.entry);
        const TimelineAttachment &attachment = entry.attachments.at(row.attachment);
        return joinMeta({boardAttachmentKindLabel(attachment.kind),
                         boardEntryDate(entry.timestamp)});
    }
    if (row.entry >= 0 && row.entry < m_entries.size()) {
        const TimelineEntrySnapshot &entry = m_entries.at(row.entry);
        return joinMeta({timelineKindLabel(entry.type), boardEntryDate(entry.timestamp),
                         entry.attachments.isEmpty()
                             ? QString()
                             : QStringLiteral("%1 个附件").arg(entry.attachments.size())});
    }
    if (row.goal >= 0 && row.goal < m_goals.size()) {
        const GoalRow &goal = m_goals.at(row.goal);
        return joinMeta({boardGoalStatusLabel(goal.status),
                         formatDurationShort(goal.elapsedWithChildren)});
    }
    return QString();
}

const QString &BoardSourceModel::searchTextFor(const RowRef &row) const
{
    if (row.searchTextReady) {
        return row.searchText;
    }
    const QString title = titleFor(row);
    const QString meta = metaFor(row);
    if (row.attachment >= 0 && row.entry >= 0
        && row.entry < m_entries.size()
        && row.attachment < m_entries.at(row.entry).attachments.size()) {
        row.searchText = title + QLatin1Char(' ') + meta + QLatin1Char(' ')
            + m_entries.at(row.entry).attachments.at(row.attachment).path;
    } else {
        row.searchText = title + QLatin1Char(' ') + meta;
    }
    row.searchText = row.searchText.toCaseFolded();
    row.searchTextReady = true;
    return row.searchText;
}

QString BoardSourceModel::keyFor(const RowRef &row) const
{
    return boardSourceKey(refFor(row));
}

void BoardSourceModel::rebuildIndexes()
{
    m_timelineRows.clear();
    m_attachmentRows.clear();
    m_goalRows.clear();
    m_timelineRows.reserve(m_entries.size());

    QSet<QString> seenAttachments;
    for (int i = 0; i < m_entries.size(); ++i) {
        const TimelineEntrySnapshot &entry = m_entries.at(i);
        if (!entry.id.isEmpty()) {
            RowRef row;
            row.entry = i;
            row.key = keyFor(row);
            m_timelineRows.append(row);
        }
        for (int j = 0; j < entry.attachments.size(); ++j) {
            RowRef row;
            row.entry = i;
            row.attachment = j;
            const QString key = keyFor(row);
            if (key.isEmpty() || seenAttachments.contains(key)) {
                continue;
            }
            seenAttachments.insert(key);
            row.key = key;
            m_attachmentRows.append(row);
        }
    }

    int goalIndex = -1;
    int goalDepth = 0;
    for (int i = 0; i < m_goals.size(); ++i) {
        if (m_goals.at(i).id == m_goalId) {
            goalIndex = i;
            goalDepth = m_goals.at(i).depth;
            break;
        }
    }
    if (goalIndex >= 0) {
        for (int i = goalIndex + 1; i < m_goals.size(); ++i) {
            const GoalRow &row = m_goals.at(i);
            if (row.depth <= goalDepth) {
                break;
            }
            if (row.depth == goalDepth + 1) {
                RowRef ref;
                ref.goal = i;
                ref.key = keyFor(ref);
                m_goalRows.append(ref);
            }
        }
    }

    m_counts[TimelineTab] = m_timelineRows.size();
    m_counts[AttachmentTab] = m_attachmentRows.size();
    m_counts[GoalTab] = m_goalRows.size();
}

void BoardSourceModel::rebuildFilter()
{
    const QVector<RowRef> &rows = tabRows();
    const bool filterKind = m_tab == TimelineTab && m_entryKind != kAllKinds;
    m_filtered.clear();
    m_filtered.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const RowRef &row = rows.at(i);
        if (filterKind
            && (row.entry < 0 || row.entry >= m_entries.size()
                || m_entries.at(row.entry).type != m_entryKind)) {
            continue;
        }
        if (m_searchFolded.isEmpty() || searchTextFor(row).contains(m_searchFolded)) {
            m_filtered.append(i);
        }
    }
}

} // namespace jiwei
