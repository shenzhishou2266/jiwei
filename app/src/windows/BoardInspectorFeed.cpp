#include "windows/BoardInspectorFeed.h"

#include <algorithm>

#include "windows/BoardSource.h"

namespace jiwei
{

namespace
{

constexpr int kRoleCount = 5;
constexpr quint32 kAllRoles = (1u << kRoleCount) - 1u;

/// 右栏一行真正显示的内容（不含位置/几何）：指纹相同就不必重挂/更新这一行。
quint64 cardFingerprint(const BoardCard &card)
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    };
    mix(static_cast<quint64>(qHash(card.id)));
    mix(static_cast<quint64>(qHash(card.text)));
    mix(static_cast<quint64>(qHash(card.label)));
    mix(static_cast<quint64>(card.role));
    mix(static_cast<quint64>(int(card.writeBack.kind)));
    mix(static_cast<quint64>(qHash(card.writeBack.text)));
    mix(static_cast<quint64>(qHash(card.writeBack.label)));
    return hash;
}

/// 与 `boardCardSearchText()` 的输入一一对应：这些字段不变，缓存文本就还能用。
quint64 cardSearchFingerprint(const BoardCard &card)
{
    quint64 hash = 1469598103934665603ULL;
    const auto mix = [&hash](quint64 value) {
        hash ^= value + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2);
    };
    const auto mixText = [&mix](const QString &text) {
        mix(static_cast<quint64>(qHash(text)));
    };
    mixText(card.label);
    mixText(card.text);
    mixText(card.snapshot.title);
    mixText(card.snapshot.text);
    mixText(card.snapshot.meta);
    mixText(card.snapshot.date);
    mixText(card.sourcePath);
    mix(static_cast<quint64>(card.kind));
    mix(static_cast<quint64>(card.sourceKind));
    mix(static_cast<quint64>(card.role));
    return hash;
}

} // namespace

void BoardInspectorFeed::clear()
{
    m_cards = nullptr;
    m_filter = BoardInspectorFilter{};
    m_counts = BoardInspectorCounts{};
    m_visibleIds.clear();
    m_indexById.clear();
    m_noteGroup.clear();
    m_cardFingerprints.clear();
    m_searchTexts.clear();
    m_searchTextKeys.clear();
    for (QVector<int> &group : m_groups) {
        group.clear();
    }
    m_dirtyMask = 0;
    ++m_revision;
}

int BoardInspectorFeed::roleIndex(BoardCardRole role)
{
    return static_cast<int>(role);
}

quint32 BoardInspectorFeed::roleBit(BoardCardRole role)
{
    return 1u << roleIndex(role);
}

bool BoardInspectorFeed::groupDirty(BoardCardRole role) const
{
    return (m_dirtyMask & roleBit(role)) != 0;
}

const QVector<int> &BoardInspectorFeed::groupIndices(BoardCardRole role) const
{
    static const QVector<int> kEmpty;
    const int index = roleIndex(role);
    if (index < 0 || index >= kRoleCount) {
        return kEmpty;
    }
    return m_groups[index];
}

int BoardInspectorFeed::noteCount() const
{
    int count = 0;
    for (const QVector<int> &group : m_groups) {
        count += group.size();
    }
    return count;
}

QVector<BoardCard> BoardInspectorFeed::groupCards(BoardCardRole role) const
{
    QVector<BoardCard> cards;
    const QVector<int> &indices = groupIndices(role);
    if (m_cards == nullptr || indices.isEmpty()) {
        return cards;
    }
    cards.reserve(indices.size());
    for (int index : indices) {
        if (index >= 0 && index < m_cards->size()) {
            cards.append(m_cards->at(index));
        }
    }
    m_debugStats.cardsCopied += cards.size();
    return cards;
}

bool BoardInspectorFeed::update(const QVector<BoardCard> &cards,
                                const BoardInspectorFilter &filter,
                                const QSet<QString> &changedCardIds, bool full)
{
    const bool filterChanged = filter != m_filter;
    const bool sourceChanged = m_cards != &cards;
    if (!full && !filterChanged && !sourceChanged && changedCardIds.isEmpty()) {
        return false;
    }

    // 换了一份卡表（打开板 / 重载 / 换数据目录）才需要丢掉整份缓存；
    // 只是搜索词/角色筛选变化时，同一批卡的折叠文本还能继续用。
    if (sourceChanged || m_cards == nullptr) {
        m_searchTexts.clear();
        m_searchTextKeys.clear();
    }

    if (full || filterChanged || sourceChanged || m_cards == nullptr) {
        return rebuildAll(cards, filter);
    }

    m_dirtyMask = 0;
    ++m_debugStats.contentBuilds;
    for (const QString &id : changedCardIds) {
        const int index = m_indexById.value(id, -1);
        if (index < 0 || index >= cards.size() || cards.at(index).id != id) {
            // 插入/删除/顺序变化会挪下标；调用方本应给 full。这里保底整份重算，
            // 不让增量路径把行挂到错的卡上。
            return rebuildAll(cards, filter);
        }
        updateOne(cards, index);
    }
    ++m_revision;
    return m_dirtyMask != 0;
}

bool BoardInspectorFeed::rebuildAll(const QVector<BoardCard> &cards,
                                    const BoardInspectorFilter &filter)
{
    m_cards = &cards;
    m_filter = filter;
    m_visibleIds.clear();
    m_indexById.clear();
    m_noteGroup.clear();
    m_cardFingerprints.clear();
    for (QVector<int> &group : m_groups) {
        group.clear();
    }
    m_dirtyMask = kAllRoles;
    ++m_debugStats.contentBuilds;
    m_debugStats.scanCards += cards.size();

    const QString search = filter.search.trimmed().toCaseFolded();
    const bool hasSearch = !search.isEmpty();
    const int total = cards.size();
    for (int i = 0; i < total; ++i) {
        const BoardCard &card = cards.at(i);
        if (!card.id.isEmpty()) {
            m_indexById.insert(card.id, i);
            m_cardFingerprints.insert(card.id, cardFingerprint(card));
        }
        const bool visible = boardCardMatchesRoleMask(card, filter.roleMask)
            && (!hasSearch || searchTextFor(card).contains(search));
        if (!visible) {
            continue;
        }
        m_visibleIds.insert(card.id);
        if (card.kind == BoardCardKind::Note) {
            const int role = roleIndex(card.role);
            if (role >= 0 && role < kRoleCount) {
                m_groups[role].append(i);
                m_noteGroup.insert(card.id, role);
            }
        }
    }

    // 删掉的卡不再留着可搜文本；只在真的有残留时扫一遍。
    if (m_searchTexts.size() > m_indexById.size()) {
        for (auto it = m_searchTexts.begin(); it != m_searchTexts.end();) {
            if (!m_indexById.contains(it.key())) {
                m_searchTextKeys.remove(it.key());
                it = m_searchTexts.erase(it);
            } else {
                ++it;
            }
        }
    }

    m_counts.totalCards = total;
    m_counts.visibleCards = m_visibleIds.size();
    ++m_revision;
    return true;
}

void BoardInspectorFeed::updateOne(const QVector<BoardCard> &cards, int index)
{
    const BoardCard &card = cards.at(index);
    ++m_debugStats.scanCards;
    const quint64 fingerprint = cardFingerprint(card);
    const bool contentChanged = m_cardFingerprints.value(card.id, 0) != fingerprint;
    if (!card.id.isEmpty()) {
        m_cardFingerprints.insert(card.id, fingerprint);
    }
    const QString search = m_filter.search.trimmed().toCaseFolded();
    const bool visible = boardCardMatchesRoleMask(card, m_filter.roleMask)
        && (search.isEmpty() || searchTextFor(card).contains(search));

    const bool wasVisible = m_visibleIds.contains(card.id);
    if (visible != wasVisible) {
        if (visible) {
            m_visibleIds.insert(card.id);
            ++m_counts.visibleCards;
        } else {
            m_visibleIds.remove(card.id);
            --m_counts.visibleCards;
        }
    }
    m_counts.totalCards = cards.size();

    const int oldRole = m_noteGroup.value(card.id, -1);
    int newRole = (card.kind == BoardCardKind::Note && visible)
        ? roleIndex(card.role)
        : -1;
    if (newRole < 0 || newRole >= kRoleCount) {
        newRole = -1;
    }
    if (oldRole == newRole) {
        // 位置/几何/写回凭据之外的纯位置变化不该让整组重挂行；只有这一行的
        // 可见内容（正文/标签/角色/写回徽标）真的变了才弄脏。
        if (newRole >= 0 && contentChanged) {
            m_dirtyMask |= roleBit(static_cast<BoardCardRole>(newRole));
        }
        return;
    }

    if (oldRole >= 0 && oldRole < kRoleCount) {
        removeIndex(oldRole, index);
        m_dirtyMask |= (1u << oldRole);
    }
    if (newRole >= 0 && newRole < kRoleCount) {
        insertIndex(newRole, index);
        m_noteGroup.insert(card.id, newRole);
        m_dirtyMask |= (1u << newRole);
    } else {
        m_noteGroup.remove(card.id);
    }
}

void BoardInspectorFeed::removeIndex(int role, int index)
{
    QVector<int> &group = m_groups[role];
    const auto it = std::lower_bound(group.begin(), group.end(), index);
    if (it != group.end() && *it == index) {
        group.erase(it);
    }
}

void BoardInspectorFeed::insertIndex(int role, int index)
{
    QVector<int> &group = m_groups[role];
    const auto it = std::lower_bound(group.begin(), group.end(), index);
    if (it == group.end() || *it != index) {
        group.insert(it, index);
    }
}

QString BoardInspectorFeed::searchTextFor(const BoardCard &card)
{
    if (card.id.isEmpty()) {
        // 没有稳定 id 就没法安全地复用；照旧拼一份，别把两行错配到一起。
        ++m_debugStats.searchTextBuilds;
        return boardCardSearchTextFolded(card);
    }
    const quint64 fingerprint = cardSearchFingerprint(card);
    const auto cached = m_searchTextKeys.constFind(card.id);
    if (cached != m_searchTextKeys.constEnd() && cached.value() == fingerprint) {
        ++m_debugStats.searchTextHits;
        return m_searchTexts.value(card.id);
    }
    ++m_debugStats.searchTextBuilds;
    const QString text = boardCardSearchTextFolded(card);
    m_searchTextKeys.insert(card.id, fingerprint);
    m_searchTexts.insert(card.id, text);
    return text;
}

void BoardInspectorFeed::debugResetStats()
{
    m_debugStats = DebugStats{};
}

BoardInspectorFeed::DebugStats BoardInspectorFeed::debugStats() const
{
    return m_debugStats;
}

} // namespace jiwei
