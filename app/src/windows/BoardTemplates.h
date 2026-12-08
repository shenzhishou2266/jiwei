// 分析板的初始摆放：空白板 / 从复盘到下一步。
//
// 模板只是**数据**（区域 + 一张问题便签），不是流程锁：用户可以删区域、改标题、
// 把卡拖到任何地方。放在纯口径里，测试不必建窗口就能钉住“第一次打开有什么”。
#pragma once

#include "data/BoardModel.h"

namespace jiwei
{

inline BoardDocument makeBlankBoard(const QString &goalId)
{
    BoardDocument document;
    document.goalId = goalId;
    document.version = 1;
    document.zoom = 1.0;
    return document;
}

inline BoardDocument makeRetroTemplate(const QString &goalId)
{
    BoardDocument document;
    document.goalId = goalId;
    document.version = 1;
    document.zoom = 1.0;

    document.frames = {
        {QStringLiteral("frame-fact"), QStringLiteral("发生了什么"), QStringLiteral("把时间线里的记录、图片、语音拖进来；选中后可以按时间排。"),
         QRectF(50, 140, 290, 620), BoardFrameTone::Blue, QStringLiteral("①")},
        {QStringLiteral("frame-why"), QStringLiteral("为什么"), QStringLiteral("一条假设一张卡；用支持/反驳把证据挂上去，没证据的标“待验证”。"),
         QRectF(370, 140, 300, 620), BoardFrameTone::Orange, QStringLiteral("②")},
        {QStringLiteral("frame-so"), QStringLiteral("所以呢"), QStringLiteral("写下你现在愿意相信的结论；不确定就留在“待验证”。"),
         QRectF(700, 140, 280, 280), BoardFrameTone::Purple, QStringLiteral("③")},
        {QStringLiteral("frame-next"), QStringLiteral("接下来"), QStringLiteral("一条行动一张卡；能独立做的，写回成子目标。"),
         QRectF(700, 440, 280, 320), BoardFrameTone::Green, QStringLiteral("④")},
    };

    BoardCard question;
    question.id = newBoardId(QStringLiteral("card"));
    question.kind = BoardCardKind::Note;
    question.role = BoardCardRole::Question;
    question.text = QStringLiteral("这次想回答什么？");
    question.rect = QRectF(388, 194, 264, 80);
    question.frameId = QStringLiteral("frame-why");
    document.cards.append(question);
    return document;
}

} // namespace jiwei
