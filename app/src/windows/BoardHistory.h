// 分析板历史（ADR-0104）：一次手势只压一份“变更前”的文档，落栈时算差量。
//
// 历史栈里存的是 `BoardDocumentPatch`（只含变了的卡/线/区域），不是六十份整板。
// 纯口径：不碰控件、不读磁盘；`QTEST_APPLESS` 直接测。
#pragma once

#include <QString>
#include <QVector>

#include "data/BoardModel.h"
#include "windows/BoardDocumentPatch.h"

namespace jiwei
{

class BoardHistory
{
public:
    explicit BoardHistory(int maxSteps = 60);

    /// 变更开始：记住这一拍之前的文档（值拷贝；QVector/QString 隐式共享）。
    /// 只给**自由手势**（拖动 / 改大小 / 编辑正文）用——它们无法预先知道差量。
    void begin(const BoardDocument &document);
    /// 变更结束：把 `before → document` 的差量落进撤销栈；没有变化返回 false。
    bool finish(const BoardDocument &document);
    /// 直接收一份已经算好的补丁（API 编辑的定向补丁）。
    /// 它会释放 `begin()` 留下的起点：同一次编辑不要再靠 `finish()` 算一遍差量。
    void push(const BoardDocumentPatch &patch);
    /// 丢掉一次还没结束的变更起点（不落栈、不动 redo/undo）。
    /// 用在“正在编辑的那张卡被撤销/删除，`editFinished` 再也不会来”的收尾：
    /// 不丢的话 `m_armed` 一直挂着，之后 `scheduleSave()` 都不再落历史。
    void discardPending();

    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    int undoCount() const { return m_undo.size(); }
    int redoCount() const { return m_redo.size(); }
    /// 栈顶补丁有多大（只含变更项）；探针/测试用来钉“不是整块板”。
    int lastUndoCardCount() const
    {
        return m_undo.isEmpty() ? 0 : m_undo.constLast().cards.size();
    }
    int lastUndoLinkCount() const
    {
        return m_undo.isEmpty() ? 0 : m_undo.constLast().links.size();
    }
    int lastUndoFrameCount() const
    {
        return m_undo.isEmpty() ? 0 : m_undo.constLast().frames.size();
    }

    /// 把文档退到上一步 / 再走一步。调用方负责把 `applied`（真正改变了文档的
    /// 那一份补丁）交给场景做增量变更，然后保存；为空指针时只看文档。
    bool undo(BoardDocument &document, BoardDocumentPatch *applied = nullptr);
    bool redo(BoardDocument &document, BoardDocumentPatch *applied = nullptr);

    void clear();

    /// 写回凭据不属于可撤销的板内容：历史里的同一张卡同步带上凭据（ADR-0099）。
    /// 调用方应在写回前先 `finish()` 掉挂起的变更（BoardWindow 会先 flush）。
    void updateWriteBack(const QString &cardId, const BoardWriteBack &writeBack);

private:
    BoardDocument m_before;
    bool m_armed = false;
    QVector<BoardDocumentPatch> m_undo;
    QVector<BoardDocumentPatch> m_redo;
    int m_maxSteps = 60;
};

} // namespace jiwei
