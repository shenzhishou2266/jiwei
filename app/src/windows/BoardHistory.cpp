#include "windows/BoardHistory.h"

namespace jiwei
{

BoardHistory::BoardHistory(int maxSteps)
    : m_maxSteps(qMax(1, maxSteps))
{
}

void BoardHistory::begin(const BoardDocument &document)
{
    m_before = document;
    m_armed = true;
}

bool BoardHistory::finish(const BoardDocument &document)
{
    if (!m_armed) {
        return false;
    }
    const BoardDocumentPatch patch = boardDocumentDiff(m_before, document);
    m_armed = false;
    m_before = BoardDocument();
    if (patch.isEmpty()) {
        return false;
    }
    m_undo.append(patch);
    while (m_undo.size() > m_maxSteps) {
        m_undo.removeFirst();
    }
    m_redo.clear();
    return true;
}

void BoardHistory::push(const BoardDocumentPatch &patch)
{
    if (patch.isEmpty()) {
        return;
    }
    // 定向补丁就是这一拍的全部变化：释放 begin() 的起点，避免随后
    // scheduleSave() 里的 finish() 再算一遍差量、叠出第二条历史。
    m_before = BoardDocument();
    m_armed = false;
    m_undo.append(patch);
    while (m_undo.size() > m_maxSteps) {
        m_undo.removeFirst();
    }
    m_redo.clear();
}

void BoardHistory::discardPending()
{
    m_before = BoardDocument();
    m_armed = false;
}

bool BoardHistory::undo(BoardDocument &document, BoardDocumentPatch *applied)
{
    finish(document);
    if (m_undo.isEmpty()) {
        return false;
    }
    const BoardDocumentPatch patch = m_undo.takeLast();
    const BoardDocumentPatch inverse = boardDocumentInverse(patch);
    boardApplyPatch(document, inverse);
    m_redo.append(patch);
    if (applied != nullptr) {
        *applied = inverse;
    }
    return true;
}

bool BoardHistory::redo(BoardDocument &document, BoardDocumentPatch *applied)
{
    finish(document);
    if (m_redo.isEmpty()) {
        return false;
    }
    const BoardDocumentPatch patch = m_redo.takeLast();
    boardApplyPatch(document, patch);
    m_undo.append(patch);
    while (m_undo.size() > m_maxSteps) {
        m_undo.removeFirst();
    }
    if (applied != nullptr) {
        *applied = patch;
    }
    return true;
}

void BoardHistory::clear()
{
    m_before = BoardDocument();
    m_armed = false;
    m_undo.clear();
    m_redo.clear();
}

void BoardHistory::updateWriteBack(const QString &cardId, const BoardWriteBack &writeBack)
{
    for (BoardDocumentPatch &patch : m_undo) {
        boardPatchSetWriteBack(patch, cardId, writeBack);
    }
    for (BoardDocumentPatch &patch : m_redo) {
        boardPatchSetWriteBack(patch, cardId, writeBack);
    }
}

} // namespace jiwei
