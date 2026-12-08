// 分析板的连线邻域（ADR-0102）：一次几何变化只影响与这些卡相连的连线。
//
// 纯口径：只认 `BoardLink` 的 id / from / to，不碰控件、不读磁盘、不读主题。
// 场景按它算出的连线 id 去刷新真正的 `BoardLinkItem`；这样“哪些线受影响”
// 可以在没有 QGraphicsScene 的情况下单测。
#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

class BoardLinkGraph
{
public:
    /// 重建整张拓扑。空 id、空端点的连线不进图（读入时已经挡过一道，这里再兜一次）。
    void build(const QVector<BoardLink> &links)
    {
        m_linksByCard.clear();
        for (const BoardLink &link : links) {
            add(link);
        }
    }

    /// 补丁用：只加/减一条线，不再为每次编辑重建 1000 条边的拓扑（候选 04）。
    void add(const BoardLink &link)
    {
        if (link.id.isEmpty() || link.from.isEmpty() || link.to.isEmpty()) {
            return;
        }
        m_linksByCard[link.from].append(link.id);
        if (link.to != link.from) {
            m_linksByCard[link.to].append(link.id);
        }
    }

    void remove(const BoardLink &link)
    {
        if (link.id.isEmpty() || link.from.isEmpty() || link.to.isEmpty()) {
            return;
        }
        removeFrom(link.from, link.id);
        if (link.to != link.from) {
            removeFrom(link.to, link.id);
        }
    }

    void clear() { m_linksByCard.clear(); }

    /// 这些卡影响哪些连线（按连线 id 去重）。
    QSet<QString> linksTouching(const QSet<QString> &cardIds) const
    {
        QSet<QString> touched;
        for (const QString &cardId : cardIds) {
            const auto found = m_linksByCard.constFind(cardId);
            if (found == m_linksByCard.constEnd()) {
                continue;
            }
            for (const QString &linkId : found.value()) {
                touched.insert(linkId);
            }
        }
        return touched;
    }

    /// 探针/测试：整张邻接表（增量维护后与 `build` 的结果逐项比较）。
    const QHash<QString, QVector<QString>> &byCard() const { return m_linksByCard; }

    /// 拓扑等价：同一批卡、每张卡挂着同一组连线 id（不管列表顺序）。
    bool sameTopology(const BoardLinkGraph &other) const
    {
        if (m_linksByCard.size() != other.m_linksByCard.size()) {
            return false;
        }
        for (auto it = m_linksByCard.constBegin(); it != m_linksByCard.constEnd(); ++it) {
            const auto found = other.m_linksByCard.constFind(it.key());
            if (found == other.m_linksByCard.constEnd()) {
                return false;
            }
            const QSet<QString> mine(it.value().constBegin(), it.value().constEnd());
            const QSet<QString> theirs(found.value().constBegin(), found.value().constEnd());
            if (mine != theirs) {
                return false;
            }
        }
        return true;
    }

private:
    void removeFrom(const QString &cardId, const QString &linkId)
    {
        auto found = m_linksByCard.find(cardId);
        if (found == m_linksByCard.end()) {
            return;
        }
        found.value().removeAll(linkId);
        if (found.value().isEmpty()) {
            m_linksByCard.erase(found);
        }
    }

    QHash<QString, QVector<QString>> m_linksByCard;
};

} // namespace jiwei
