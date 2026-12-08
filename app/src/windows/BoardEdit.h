// 分析板的编辑意图：一次结构编辑到底改了什么，以及它必须维持的那些不变量。
//
// 这一层是**唯一**回答下面几件事的地方：
//   - 删卡时它的连线跟着走；删区域不删卡，只清归属；
//   - 新卡落在哪个区域（看卡片中心，不看相交面积）；
//   - 连线不能连自己、同一对卡同一类型只留一条。
//
// 它只改一份 `BoardDocument` 并交回**补丁**（ADR-0104 的唯一货币），
// 不碰控件、不读磁盘、不碰撤销栈与保存。窗口负责「先压一次撤销起点 → 调这里
// → 把补丁交给场景 → 排一次保存」；场景仍只按补丁增量应用（ADR-0105）。
#pragma once

#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <utility>

#include "data/BoardModel.h"
#include "windows/BoardDocumentPatch.h"
#include "windows/BoardHistory.h"

namespace jiwei
{

struct BoardEditResult
{
    /// false = 文档没有被改动（不存在 / 重复 / 自环 / 没有变化）。
    bool ok = false;
    /// 真正发生的变化；`ok` 为真时非空。
    BoardDocumentPatch patch;
    /// 受影响的卡：新增/删除的那一张、被清掉归属的那些。
    QStringList affectedCardIds;
    /// 失败原因（稳定名字给调用方判断）：`notFound` / `duplicate` / `selfLink` / `noChange`。
    QString reason;

    bool changed() const { return ok && !patch.isEmpty(); }
};

/// 新增一张卡。`id` 为空时生成一个；`frameId` 为空时按卡片中心归入区域。
BoardEditResult boardAddCard(BoardDocument &document, BoardCard card);

/// 按 id 换掉一张卡（角色、正文、写回凭据、展开态等都走这里）。`frameId` 由调用方保留。
BoardEditResult boardUpdateCard(BoardDocument &document, const BoardCard &card);

/// 删卡，并连带删掉挂在它上面的连线。
BoardEditResult boardDeleteCards(BoardDocument &document, const QSet<QString> &cardIds);

/// 新增一条连线：拒绝自环、端点不存在、同一对卡同一类型重复。
/// 后几个参数供“初始默认连线”使用：常规类型为灰色、2px、曲线、无文本。
BoardEditResult boardAddLink(BoardDocument &document, const QString &from, const QString &to,
                             BoardLinkKind kind, bool bidirectional = false,
                             bool showText = true, const QString &text = QString(),
                             const QString &color = QString(),
                             qreal width = kBoardLinkDefaultWidth,
                             BoardLinkShape shape = BoardLinkShape::Curve,
                             const QString &presetId = QString());

BoardEditResult boardDeleteLinks(BoardDocument &document, const QSet<QString> &linkIds);

/// 按 id 换掉一条连线（文本 / 颜色 / 粗细 / 方向 / 形状 / 手动弯折；端点与类型保持不变）。
BoardEditResult boardUpdateLink(BoardDocument &document, const BoardLink &link);

/// 新增一个区域（`id` 为空时生成一个）。
BoardEditResult boardAddFrame(BoardDocument &document, BoardFrame frame);

/// 按 id 换掉一个区域（标题 / 颜色 / 尺寸）。
BoardEditResult boardUpdateFrame(BoardDocument &document, const BoardFrame &frame);

/// 删区域**不删卡**：只把落在它里面的卡的区域归属清掉。
BoardEditResult boardDeleteFrames(BoardDocument &document, const QSet<QString> &frameIds);

/// 一次删除选中项（卡 / 线 / 区域可以混在一起）：连带规则与上面三个相同，只落一份补丁。
BoardEditResult boardDeleteSelection(BoardDocument &document, const QSet<QString> &cardIds,
                                     const QSet<QString> &linkIds,
                                     const QSet<QString> &frameIds);

/// 清空整块板：卡 / 连线 / 区域全部移除，只保留板的归属（goalId）与视角。
/// 与逐条删除同一个出口：一次撤回全部回来（ADR-0104）。
BoardEditResult boardClearBoard(BoardDocument &document);

/// 整份替换（打开 / 换模板 / 换数据目录 / 夹具）：一次性给出前后差量。
/// 与逐条编辑同一条出口——场景仍只按补丁增量应用（ADR-0105）。
BoardEditResult boardReplaceDocument(BoardDocument &document, const BoardDocument &next);

/// 这张卡的中心落在哪个区域（`BoardGeometry` 的 `boardCenterInFrame` 口径）。
QString boardFrameIdForRect(const BoardDocument &document, const QRectF &rect);

/// 板编辑的出口：补丁交给谁。
/// 实现方在一个 `apply` 里做完「场景增量 → 收尾刷新 → 排保存」——
/// 顺序与副作用留在实现方，板编辑只负责算补丁。
/// 为空时（测试）BoardEdit 只改文档、只回结果——纯值，不起副作用。
struct BoardEditPort
{
    std::function<void(const BoardDocumentPatch &)> apply;
};

/// 板的**主人**：一份文档 + 它的撤销历史。
///
/// 窗口持 `BoardEdit`，只读 `document()`；所有结构编辑都从下面这些意图进，
/// 每条都先算补丁，再经端口交给场景并排一次保存（ADR-0104/0105）。
/// 端口为空时它就是纯函数式的值（单测即此形状）。
class BoardEdit
{
public:
    void setPort(BoardEditPort port) { m_port = std::move(port); }

    BoardDocument &document() { return m_document; }
    const BoardDocument &document() const { return m_document; }
    BoardHistory &history() { return m_history; }
    const BoardHistory &history() const { return m_history; }

    BoardEditResult addCard(BoardCard card) { return deliver(boardAddCard(m_document, card)); }
    BoardEditResult updateCard(const BoardCard &card)
    {
        return deliver(boardUpdateCard(m_document, card));
    }
    /// 写回凭据不属于可撤销的板内容（ADR-0099）：改卡面但不落撤销栈。
    /// 仍然经过端口，让场景按同一份补丁原地更新。
    BoardEditResult updateCardWithoutHistory(const BoardCard &card)
    {
        return deliver(boardUpdateCard(m_document, card), false);
    }
    BoardEditResult deleteCards(const QSet<QString> &cardIds)
    {
        return deliver(boardDeleteCards(m_document, cardIds));
    }
    BoardEditResult addLink(const QString &from, const QString &to, BoardLinkKind kind,
                            bool bidirectional = false, bool showText = true,
                            const QString &text = QString(),
                            const QString &color = QString(),
                            qreal width = kBoardLinkDefaultWidth,
                            BoardLinkShape shape = BoardLinkShape::Curve,
                            const QString &presetId = QString())
    {
        return deliver(boardAddLink(m_document, from, to, kind, bidirectional, showText, text,
                                    color, width, shape, presetId));
    }
    BoardEditResult deleteLinks(const QSet<QString> &linkIds)
    {
        return deliver(boardDeleteLinks(m_document, linkIds));
    }
    BoardEditResult updateLink(const BoardLink &link)
    {
        return deliver(boardUpdateLink(m_document, link));
    }
    /// 滑杆拖动中的逐格预览：改文档与场景，但不落撤销；松手时由窗口合成一条历史。
    BoardEditResult updateLinkWithoutHistory(const BoardLink &link)
    {
        return deliver(boardUpdateLink(m_document, link), false);
    }
    BoardEditResult addFrame(BoardFrame frame)
    {
        return deliver(boardAddFrame(m_document, frame));
    }
    BoardEditResult updateFrame(const BoardFrame &frame)
    {
        return deliver(boardUpdateFrame(m_document, frame));
    }
    /// 新建区域后紧接着的“顺手改名/定尺寸”不另起一步撤销：改元素但不落栈。
    BoardEditResult updateFrameWithoutHistory(const BoardFrame &frame)
    {
        return deliver(boardUpdateFrame(m_document, frame), false);
    }
    BoardEditResult deleteFrames(const QSet<QString> &frameIds)
    {
        return deliver(boardDeleteFrames(m_document, frameIds));
    }
    BoardEditResult deleteSelection(const QSet<QString> &cardIds, const QSet<QString> &linkIds,
                                    const QSet<QString> &frameIds)
    {
        return deliver(boardDeleteSelection(m_document, cardIds, linkIds, frameIds));
    }
    BoardEditResult clearBoard() { return deliver(boardClearBoard(m_document)); }

    /// 整份替换（打开 / 换模板 / 换数据目录）：不走端口——调用方要整板
    /// `setDocument`，不是增量补丁。补丁本身仍落撤销栈（换模板可撤销）。
    BoardEditResult replaceDocument(const BoardDocument &next)
    {
        BoardEditResult result = boardReplaceDocument(m_document, next);
        if (result.changed()) {
            m_history.push(result.patch);
        }
        return result;
    }

private:
    BoardEditResult deliver(BoardEditResult result, bool recordHistory = true)
    {
        if (!result.changed()) {
            return result;
        }
        // 先入历史再交给端口：端口的 applyBoardPatch() 会刷新撤销/重做按钮，
        // 那一刻栈里已经要有这一条。定向补丁同时释放手势起点，后续 flush 不再 diff。
        if (recordHistory) {
            m_history.push(result.patch);
        }
        if (m_port.apply) {
            m_port.apply(result.patch);
        }
        return result;
    }

    BoardDocument m_document;
    BoardHistory m_history;
    BoardEditPort m_port;
};

} // namespace jiwei
