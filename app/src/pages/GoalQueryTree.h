// 目标页的查询树：把 DFS 序的查询结果整理成"这一轮有哪些行、谁是谁的子行、哪些是顶层"。
//
// 这一层是**纯数据**：不碰 QWidget、不碰 GoalsPage、不碰数据层。目标页此前在
// `rebuildCards()` 里用一段栈校验父链、同时维护 `m_queryRows` / `m_queryIndexById` /
// `m_childRows` / `m_mounted` 四本账；父链校验与子索引搬到这里之后，页面只剩
// "把查询结果交给池"这一步。
//
// 身份口径（与目标卡片池同一条）：
//   - **空 id** 的行没有稳定身份，不能建卡：它仍按输入顺序留在 `rows()` 里供诊断，
//     但不进 `indexById` / `childRows` / `topLevelIndexes`，也不出现在可见路径上；
//   - **重复 id** 只认第一次出现：后来的同 id 行同样只留在 `rows()` 里。这样池键
//     （id）与树索引不会互相踩，父链也不会挂到"后一个同 id 行"上。
//
// 父链校验：查询按 DFS 序输出（父在前、子紧随其后）。第 i 行只有在
//   depth > 0、parentId 非空、DFS 栈上 depth-1 层那一行**就是它的父**、
//   而且那一行是该 parentId 的**首次出现**时，才算有父；否则落回顶层。
// 这条同时挡住"隶属于"独立行的父不在结果链里（该行显示为顶层）与畸形数据串挂。
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include "pages/goalrow.h"

namespace jiwei
{

/// 查询树里的一行：原始行 + 校验后的父 id（空 = 顶层）。
struct GoalQueryRow
{
    GoalRow row;
    QString verifiedParentId;
};

class GoalQueryTree
{
public:
    GoalQueryTree() = default;
    GoalQueryTree(const QVector<GoalRow> &rows, const QSet<QString> &expanded,
                  bool expandAll = false);

    /// 重建整棵树。`expanded` 是用户记忆的展开集合；`expandAll` 是搜索态
    /// （命中链全展开，与目标页原有语义一致）。
    void setRows(const QVector<GoalRow> &rows, const QSet<QString> &expanded,
                 bool expandAll = false);

    /// 输入行（与传入的 DFS 序一一对应；含空 / 重复 id 的诊断行）。
    const QVector<GoalQueryRow> &rows() const { return m_rows; }
    int size() const { return m_rows.size(); }
    bool isEmpty() const { return m_rows.isEmpty(); }

    /// id → 首次出现的行下标（空 / 重复 id 不在表里）。
    const QHash<QString, int> &indexById() const { return m_indexById; }
    int indexOf(const QString &id) const { return m_indexById.value(id, -1); }
    bool contains(const QString &id) const { return m_indexById.contains(id); }

    /// 父 id → 子行下标（DFS 序）。只收校验过父链的行。
    const QHash<QString, QVector<int>> &childRows() const { return m_childRows; }
    QVector<int> childIndexes(const QString &parentId) const
    {
        return m_childRows.value(parentId);
    }

    /// 顶层行下标（DFS 序）：校验后没有父的行。
    const QVector<int> &topLevelIndexes() const { return m_topLevelIndexes; }

    const GoalQueryRow *at(int index) const
    {
        return index >= 0 && index < m_rows.size() ? &m_rows.at(index) : nullptr;
    }

    /// 这一行能不能建卡（非空 id、且是该 id 的首次出现）。
    bool isMaterializable(int index) const
    {
        if (index < 0 || index >= m_rows.size()) {
            return false;
        }
        const QString &id = m_rows.at(index).row.id;
        return !id.isEmpty() && m_indexById.value(id, -1) == index;
    }

    /// 这一行在展开态下是否展开（`expandAll` 覆盖记忆集合）。
    bool isExpanded(const QString &id) const
    {
        return m_expandAll || m_expanded.contains(id);
    }

    /// 展开路径上的行（顶层 + 逐层展开），DFS 序。折叠子树不出现。
    QVector<int> visibleRowIndexes() const;

private:
    QVector<GoalQueryRow> m_rows;
    QHash<QString, int> m_indexById;
    QHash<QString, QVector<int>> m_childRows;
    QVector<int> m_topLevelIndexes;
    QSet<QString> m_expanded;
    bool m_expandAll = false;
};

} // namespace jiwei
