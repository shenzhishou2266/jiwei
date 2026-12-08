// 目标页的卡片池：唯一一本"哪张卡还在、挂在哪、展开后该有谁"的账。
//
// 背景（架构审查 ① + ③）：目标页此前把卡片身份、展开态、挂载集合、父子关系、退役规则
// 分散在 `m_cardPool` / `m_mounted` / `m_queryRows` / `m_queryIndexById` / `m_childRows` /
// `m_expanded` 六本账里，`rebuildCards()` 同时做查询、DFS 校验、建卡、挂载、池维护。
// 查询树搬进 `GoalQueryTree` 之后，这一层只回答一件事：**这一屏要哪些卡，它们怎么挂**。
//
// 池对卡片的要求只有下面这几个方法（`GoalCard` 本来就有，测试里的假卡片照做即可）：
//   addChildCard(Card *) / setExpanded(bool) / isExpanded() / updateRow(row, parentTitle) /
//   setVisible(bool) / hide() / deleteLater()
// 建卡走注入的 factory；顶层卡怎么插进页面列表走注入的 mountTopLevel。池自己不认
// QWidget、不认 GoalsPage，所以单测不需要把整页拖进来。
//
// **父卡退役必须带走子卡的池键**（2026-11-07 闪退的不变量）：卡片一旦挂进父卡的子面板，
// 它的 QWidget 就归父卡所有；父卡 `deleteLater()` 时 Qt 会把子卡一起销毁。池里若还留着
// 子卡的 id → 指针，下一次 `cardFor()` / 探针遍历就会碰到悬空指针。因此池按**最近一次
// 挂载的父 id**（`m_parentById`）递归退役整棵子树——不依赖当前查询树是否还包含那些子行。
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <utility>

#include "pages/GoalQueryTree.h"
#include "pages/goalrow.h"

namespace jiwei
{

template <typename Card>
class GoalCardPool
{
public:
    using Factory = std::function<Card *(const GoalRow &row, const QString &parentTitle)>;
    using TopLevelMounter = std::function<void(Card *card)>;

    struct Hooks
    {
        Factory create;
        TopLevelMounter mountTopLevel;
    };

    explicit GoalCardPool(Hooks hooks)
        : m_hooks(std::move(hooks))
    {
    }
    GoalCardPool(const GoalCardPool &) = delete;
    GoalCardPool &operator=(const GoalCardPool &) = delete;

    /// 用这一轮查询结果与展开态重建"这一屏要哪些卡"：
    ///   1. 按 DFS 建/更新展开路径上的卡并挂载；
    ///   2. 当前查询里存在、却没挂上的卡（折叠子树）退役；
    ///   3. 不在当前查询里的卡只 `hide()`，留给切 tab / 搜索复用。
    void setRows(const QVector<GoalRow> &rows, bool expandAll);

    /// 用户点展开：记住展开态，当场补建这一层的子卡（已展开的继续递归）。
    void expand(const QString &id);
    /// 用户点收起：记住收起态，退役整棵子树（搜索态例外：只切面板，不退役）。
    void collapse(const QString &id);

    /// 只替换展开记忆（`--expand-goals` / `--debug-goals-tab` 的全部展开 / 收起）。
    /// 不碰卡片；下一次 `setRows()` 按新记忆重建可见路径。
    void setExpandedIds(const QSet<QString> &ids) { m_expanded = ids; }
    bool isExpanded(const QString &id) const
    {
        return m_expandAll || m_expanded.contains(id);
    }

    /// 按存活 id 剪枝：不在 `aliveIds` 里的卡退役。父卡退役会带走整棵子树
    /// （即使某个子 id 仍在 `aliveIds` 里——QWidget 已经被父卡带走了）。
    void prune(const QSet<QString> &aliveIds);

    /// 退役某张卡的整棵子树（不含它自己）：收起时用，展开时按需重建。
    void retireSubtrees(const QString &id);

    Card *cardFor(const QString &id) const { return m_cards.value(id, nullptr); }
    const QHash<QString, Card *> &cards() const { return m_cards; }
    int size() const { return m_cards.size(); }
    bool isMounted(const QString &id) const { return m_mounted.contains(id); }

    /// 这一轮查询树（页面探针要按它挑第一张顶层卡 / 写动作目标）。
    const GoalQueryTree &tree() const { return m_tree; }

private:
    /// 建/更新一张卡并恢复展开态（不挂载）。
    Card *ensureCard(const GoalRow &row);
    /// 把单行挂到父卡或顶层列表；返回是否挂上（父卡不在 / 行不可建时 false）。
    bool mountRow(int index);
    /// 把一行**连同它已展开的子树**挂到父卡或顶层列表。
    void materializeRow(int index);
    void materializeChildren(const QString &parentId);
    /// 退役一张卡与它物理上拥有的全部子卡（父卡退役的闪退不变量）。
    void retireCard(const QString &id);
    /// 直接父 id 是 `id` 的那些池内卡片（按最近一次挂载关系，不看当前查询树）。
    QVector<QString> childIdsOf(const QString &id) const;

    Hooks m_hooks;
    GoalQueryTree m_tree;
    QHash<QString, Card *> m_cards;
    QHash<QString, QString> m_parentById; // 最近一次挂载的父 id（空 = 顶层）
    QSet<QString> m_mounted;              // 本轮真正挂到界面上的卡
    QSet<QString> m_expanded;
    bool m_expandAll = false;
};

template <typename Card>
void GoalCardPool<Card>::setRows(const QVector<GoalRow> &rows, bool expandAll)
{
    m_expandAll = expandAll;
    m_tree.setRows(rows, m_expanded, expandAll);
    m_mounted.clear();

    // 树已经按展开集合算好"这一屏要哪些行"（DFS 序，父在前）：逐行挂上即可。
    for (int index : m_tree.visibleRowIndexes()) {
        mountRow(index);
    }

    // 池维护：当前查询里有、却没挂上的卡在一棵收起的子树里，退役；不在本轮
    // 查询里的卡留给别的 tab / 搜索态复用，只隐藏。
    QVector<QString> doomed;
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        if (m_mounted.contains(it.key())) {
            continue;
        }
        if (m_tree.contains(it.key())) {
            doomed.append(it.key());
        } else {
            it.value()->hide();
        }
    }
    for (const QString &id : doomed) {
        retireCard(id);
    }
}

template <typename Card>
Card *GoalCardPool<Card>::ensureCard(const GoalRow &row)
{
    Card *card = m_cards.value(row.id, nullptr);
    if (card == nullptr) {
        card = m_hooks.create(row, row.parentTitle);
        if (card == nullptr) {
            return nullptr;
        }
        m_cards.insert(row.id, card);
    } else {
        card->updateRow(row, row.parentTitle);
    }
    card->setExpanded(isExpanded(row.id));
    return card;
}

template <typename Card>
bool GoalCardPool<Card>::mountRow(int index)
{
    const GoalQueryRow *item = m_tree.at(index);
    if (item == nullptr || !m_tree.isMaterializable(index)) {
        return false;
    }
    const QString id = item->row.id;
    if (m_mounted.contains(id)) {
        return true;
    }
    Card *parentCard = item->verifiedParentId.isEmpty()
                           ? nullptr
                           : m_cards.value(item->verifiedParentId, nullptr);
    if (!item->verifiedParentId.isEmpty() && parentCard == nullptr) {
        return false; // 父卡没建 = 父链上有一层是收起的：这一层也不建
    }

    Card *card = ensureCard(item->row);
    if (card == nullptr) {
        return false;
    }
    if (parentCard != nullptr) {
        parentCard->addChildCard(card);
    } else {
        m_hooks.mountTopLevel(card);
    }
    m_parentById.insert(id, item->verifiedParentId);
    card->setVisible(true);
    m_mounted.insert(id);
    return true;
}

template <typename Card>
void GoalCardPool<Card>::materializeRow(int index)
{
    const GoalQueryRow *item = m_tree.at(index);
    if (item == nullptr || m_mounted.contains(item->row.id)) {
        return; // 递归与 onExpandToggled 可能都走到同一行
    }
    if (!mountRow(index)) {
        return;
    }
    if (isExpanded(item->row.id)) {
        for (int child : m_tree.childIndexes(item->row.id)) {
            materializeRow(child);
        }
    }
}

template <typename Card>
void GoalCardPool<Card>::materializeChildren(const QString &parentId)
{
    if (m_cards.value(parentId, nullptr) == nullptr) {
        return;
    }
    for (int index : m_tree.childIndexes(parentId)) {
        materializeRow(index);
    }
}

template <typename Card>
void GoalCardPool<Card>::expand(const QString &id)
{
    m_expanded.insert(id);
    if (Card *card = m_cards.value(id, nullptr)) {
        card->setExpanded(true);
    }
    materializeChildren(id);
}

template <typename Card>
void GoalCardPool<Card>::collapse(const QString &id)
{
    m_expanded.remove(id);
    if (Card *card = m_cards.value(id, nullptr)) {
        card->setExpanded(false);
    }
    // 搜索态本来就把整条命中链全展开，收起只是临时切面板；下一次刷新还会全展开，
    // 这里退役反而会白建一遍（与目标页原有语义一致）。
    if (!m_expandAll) {
        retireSubtrees(id);
    }
}

template <typename Card>
void GoalCardPool<Card>::retireSubtrees(const QString &id)
{
    for (int index : m_tree.childIndexes(id)) {
        const GoalQueryRow *child = m_tree.at(index);
        if (child == nullptr) {
            continue;
        }
        retireSubtrees(child->row.id);
        retireCard(child->row.id);
    }
}

template <typename Card>
void GoalCardPool<Card>::prune(const QSet<QString> &aliveIds)
{
    QVector<QString> dead;
    for (auto it = m_cards.cbegin(); it != m_cards.cend(); ++it) {
        if (!aliveIds.contains(it.key())) {
            dead.append(it.key());
        }
    }
    for (const QString &id : dead) {
        retireCard(id); // 父卡退役会递归带走子卡；重复调用对已退役的 id 是空操作
    }
}

template <typename Card>
QVector<QString> GoalCardPool<Card>::childIdsOf(const QString &id) const
{
    QVector<QString> children;
    for (auto it = m_parentById.cbegin(); it != m_parentById.cend(); ++it) {
        if (it.value() == id) {
            children.append(it.key());
        }
    }
    return children;
}

template <typename Card>
void GoalCardPool<Card>::retireCard(const QString &id)
{
    // 先退子卡、再退父卡：父卡的 QWidget 析构会带走子控件，先把池键清掉才不会留悬空指针。
    const QVector<QString> children = childIdsOf(id);
    for (const QString &child : children) {
        retireCard(child);
    }

    Card *card = m_cards.take(id);
    m_parentById.remove(id);
    m_mounted.remove(id);
    if (card == nullptr) {
        return;
    }
    // 与 RowHost 的退役顺序一致：不 setParent(nullptr)，否则会在销毁前变成顶层小窗闪一下。
    card->hide();
    card->deleteLater();
}

} // namespace jiwei
