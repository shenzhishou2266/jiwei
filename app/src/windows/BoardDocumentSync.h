// 场景 → 文档的卡片回写（ADR-0104）：按 id 建一次索引，O(C) 对齐。
//
// 旧写法对每张场景卡再扫一遍整份 cards（O(C²)）；这里只回答
// “这些卡的字段现在是哪些”，不碰控件、不读磁盘。
#pragma once

#include <QHash>
#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

/// `cards` 是场景里每张卡的当前值（借用指针）；只更新 id 能对上的那些文档卡，
/// 未知 id 忽略，文档顺序与其它字段不动。
inline void boardSyncCards(BoardDocument &document, const QVector<const BoardCard *> &cards)
{
    if (cards.isEmpty() || document.cards.isEmpty()) {
        return;
    }
    QHash<QString, int> index;
    index.reserve(document.cards.size());
    for (int i = 0; i < document.cards.size(); ++i) {
        index.insert(document.cards.at(i).id, i);
    }
    for (const BoardCard *card : cards) {
        if (card == nullptr) {
            continue;
        }
        const auto found = index.constFind(card->id);
        if (found != index.constEnd()) {
            document.cards[found.value()] = *card;
        }
    }
}

} // namespace jiwei
