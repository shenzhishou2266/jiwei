// 文档补丁 → 场景增量（ADR-0105）：撤销/重做与结构性编辑不再整块重建场景。
//
// 纯口径：只读 `BoardDocumentPatch`，不碰控件、不读磁盘。它把一份补丁翻译成
// 场景能按序执行的几组动作，顺序固定为：
//   删线 → 删卡 → 删区域 → 插/换区域 → 插/换卡 → 加/换线
// 先删后加是必要的：撤销“删卡”时，卡与它的连线会同时回到补丁里；端点必须先存在。
//
// `upsertLinks` 里同一个 id 若内容变了，场景原地 `setLink`（形状 / 类型），
// 端点变了才按“先摘旧线再插新线”处理；`geometryCardIds` 只含“改动前也在”的卡——
// 新增卡没有旧连线要刷新。
#pragma once

#include <QStringList>
#include <QVector>

#include "data/BoardModel.h"
#include "windows/BoardDocumentPatch.h"

namespace jiwei
{

/// 这张卡改完之后，**连接它的线**需不需要重算锚点。
///
/// 固定尺寸的卡只有 rect / 展开态 / 固定标记会改外框；正文、角色、写回徽标
/// 都画在固定框里，线不必动。自动高度的卡反过来：任何内容变化都可能改高度，
/// 保守地按“内容变了”算几何（少算一次高度，比线错位便宜）。
inline bool boardCardGeometryChanged(const BoardCard &before, const BoardCard &after)
{
    if (before.rect != after.rect || before.expanded != after.expanded
        || before.fixedSize != after.fixedSize) {
        return true;
    }
    // 自动高度的卡、以及“固定尺寸但展开”的卡（展开态可以高过固定框），
    // 内容变化都可能改高度；固定且收起的卡反过来只看外框。
    const bool contentCanChangeHeight = !after.fixedSize || after.expanded;
    return contentCanChangeHeight && before != after;
}

struct BoardSceneUpdate
{
    QStringList removeLinkIds;
    QStringList removeCardIds;
    QStringList removeFrameIds;
    QVector<BoardFrame> upsertFrames;
    QVector<BoardCard> upsertCards;
    /// 新增或内容变了的连线（同 id 先摘后插）。
    QVector<BoardLink> upsertLinks;
    /// 改动前也在、且**外框真的可能变了**的卡：只对这些卡刷新连线锚点。
    QStringList geometryCardIds;
    /// 这一补丁新增了卡：区域“空提示”可能要重算。
    bool cardsAdded = false;
    /// 卡增删 / 区域增删或改大小：区域“空提示”要重算。改标题/颜色不算。
    bool frameHintsDirty = false;

    bool isEmpty() const
    {
        return removeLinkIds.isEmpty() && removeCardIds.isEmpty() && removeFrameIds.isEmpty()
            && upsertFrames.isEmpty() && upsertCards.isEmpty() && upsertLinks.isEmpty();
    }
};

inline BoardSceneUpdate boardSceneUpdate(const BoardDocumentPatch &patch)
{
    BoardSceneUpdate update;
    update.removeLinkIds.reserve(patch.links.size());
    for (const BoardLinkChange &change : patch.links) {
        if (!change.presentAfter && change.presentBefore) {
            update.removeLinkIds.append(change.before.id);
        }
    }
    update.removeCardIds.reserve(patch.cards.size());
    for (const BoardCardChange &change : patch.cards) {
        if (!change.presentAfter && change.presentBefore) {
            update.removeCardIds.append(change.before.id);
            update.frameHintsDirty = true;
        }
    }
    update.removeFrameIds.reserve(patch.frames.size());
    for (const BoardFrameChange &change : patch.frames) {
        if (!change.presentAfter && change.presentBefore) {
            update.removeFrameIds.append(change.before.id);
            update.frameHintsDirty = true;
        }
    }

    update.upsertFrames.reserve(patch.frames.size());
    for (const BoardFrameChange &change : patch.frames) {
        if (change.presentAfter) {
            update.upsertFrames.append(change.after);
            if (!change.presentBefore || change.before.rect != change.after.rect) {
                update.frameHintsDirty = true;
            }
        }
    }
    update.upsertCards.reserve(patch.cards.size());
    update.geometryCardIds.reserve(patch.cards.size());
    for (const BoardCardChange &change : patch.cards) {
        if (!change.presentAfter) {
            continue;
        }
        update.upsertCards.append(change.after);
        if (!change.presentBefore) {
            update.cardsAdded = true;
            update.frameHintsDirty = true;
        } else if (boardCardGeometryChanged(change.before, change.after)) {
            update.geometryCardIds.append(change.after.id);
        }
    }
    update.upsertLinks.reserve(patch.links.size());
    for (const BoardLinkChange &change : patch.links) {
        if (change.presentAfter) {
            update.upsertLinks.append(change.after);
        }
    }
    return update;
}

} // namespace jiwei
