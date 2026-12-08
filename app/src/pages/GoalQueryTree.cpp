#include "pages/GoalQueryTree.h"

namespace jiwei
{

GoalQueryTree::GoalQueryTree(const QVector<GoalRow> &rows, const QSet<QString> &expanded,
                             bool expandAll)
{
    setRows(rows, expanded, expandAll);
}

void GoalQueryTree::setRows(const QVector<GoalRow> &rows, const QSet<QString> &expanded,
                            bool expandAll)
{
    m_rows.clear();
    m_indexById.clear();
    m_childRows.clear();
    m_topLevelIndexes.clear();
    m_expanded = expanded;
    m_expandAll = expandAll;

    m_rows.reserve(rows.size());
    QVector<int> stackIndexes; // DFS 栈：当前路径上各深度的行下标
    for (const GoalRow &row : rows) {
        const int index = m_rows.size();
        const int depth = qMax(0, row.depth);
        const bool firstWithId = !row.id.isEmpty() && !m_indexById.contains(row.id);

        GoalQueryRow item;
        item.row = row;
        if (firstWithId && depth > 0 && !row.parentId.isEmpty()
            && stackIndexes.size() >= depth) {
            const int parentIndex = stackIndexes.at(depth - 1);
            // 栈上那一层必须**就是**这个 parentId 的首次出现：否则是重复 id
            // 或"父不在结果链里"，一律落回顶层。
            if (parentIndex >= 0 && parentIndex < index
                && m_rows.at(parentIndex).row.id == row.parentId
                && m_indexById.value(row.parentId, -1) == parentIndex) {
                item.verifiedParentId = row.parentId;
            }
        }
        m_rows.append(item);

        if (firstWithId) {
            m_indexById.insert(row.id, index);
            if (item.verifiedParentId.isEmpty()) {
                m_topLevelIndexes.append(index);
            } else {
                m_childRows[item.verifiedParentId].append(index);
            }
        }

        // 栈按 depth 截断后再压入本行：无效行也要压，后续行的父链才按输入序判断。
        // 新补出来的层用 -1 填（不是 0）：畸形 depth 跳层时不会误指到第 0 行。
        stackIndexes.resize(depth, -1);
        stackIndexes.append(index);
    }
}

QVector<int> GoalQueryTree::visibleRowIndexes() const
{
    QVector<int> visible;
    visible.reserve(m_rows.size());

    // 子行下标严格大于父行（DFS 父在前），所以这里不可能成环。
    const auto visit = [this, &visible](const auto &self, int index) -> void {
        const GoalQueryRow *item = at(index);
        if (item == nullptr) {
            return;
        }
        visible.append(index);
        if (!isExpanded(item->row.id)) {
            return;
        }
        for (int child : m_childRows.value(item->row.id)) {
            self(self, child);
        }
    };
    for (int root : m_topLevelIndexes) {
        visit(visit, root);
    }
    return visible;
}

} // namespace jiwei
