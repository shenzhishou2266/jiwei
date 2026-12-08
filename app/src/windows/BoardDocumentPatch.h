// 分析板的撤销补丁（ADR-0104）：一次手势只存真正变了的卡/线/区域，不存整块板。
//
// 纯口径：不碰控件、不读磁盘。`boardDocumentDiff` 比较前后两份文档，
// `boardApplyPatch` 把补丁正向应用，`boardDocumentInverse` 得到反向补丁。
// 历史栈只留补丁；`BoardDocument` 本身仍是值的来源。
#pragma once

#include <QVector>

#include "data/BoardModel.h"

namespace jiwei
{

struct BoardCardChange
{
    bool presentBefore = false;
    bool presentAfter = false;
    int beforeIndex = -1;
    int afterIndex = -1;
    BoardCard before;
    BoardCard after;
};

struct BoardLinkChange
{
    bool presentBefore = false;
    bool presentAfter = false;
    int beforeIndex = -1;
    int afterIndex = -1;
    BoardLink before;
    BoardLink after;
};

struct BoardFrameChange
{
    bool presentBefore = false;
    bool presentAfter = false;
    int beforeIndex = -1;
    int afterIndex = -1;
    BoardFrame before;
    BoardFrame after;
};

struct BoardDocumentPatch
{
    QVector<BoardCardChange> cards;
    QVector<BoardLinkChange> links;
    QVector<BoardFrameChange> frames;

    bool isEmpty() const { return cards.isEmpty() && links.isEmpty() && frames.isEmpty(); }
};

/// 只记录 id 相同但内容变了、或一侧没有的项；顺序变化不在首版支持的范围内。
BoardDocumentPatch boardDocumentDiff(const BoardDocument &before, const BoardDocument &after);

/// 交换 before / after 与对应下标；应用它就是把补丁撤回。
BoardDocumentPatch boardDocumentInverse(const BoardDocumentPatch &patch);

/// 正向应用补丁。新增项按 `afterIndex` 插入，删除按 id 摘掉，改动的项原位替换。
void boardApplyPatch(BoardDocument &document, const BoardDocumentPatch &patch);

/// 写回凭据不属于“可撤销的板内容”：写回后把历史补丁里同一张卡的凭据同步过去，
/// 这样撤销一次移动/改字不会把「已写入」徽标抹掉（ADR-0099）。
void boardPatchSetWriteBack(BoardDocumentPatch &patch, const QString &cardId,
                            const BoardWriteBack &writeBack);

} // namespace jiwei
