#include "windows/EditSession.h"

#include "controls/TimelineTextEdit.h"
#include "windows/AttachmentPipeline.h"

namespace jiwei
{

QString EditSession::draftText(const QString &fallback) const
{
    return m_editor != nullptr ? m_editor->toPlainText() : fallback;
}

bool EditSession::canSave(const QString &content) const
{
    return attachment_pipeline::hasAnythingToSave(content, int(m_keptAttachments.size()
                                                             + m_pendingAttachments.size()));
}

void EditSession::begin(int rowIndex, const TimelineRow &row)
{
    m_index = rowIndex;
    m_storedKey = timelineRowKey(row);
    m_keptAttachments = row.attachments;
    m_pendingAttachments.clear();
    // 守卫归会话所有：上一条记录的编辑器即使还活着（走 deleteLater），也不该把它的文字
    // 带进这一条（已确认缺陷：A 取消后同一次回调里进 B 的编辑，B 的卡片读到 A 的文字）。
    m_editor.clear();
}

EditSession::EndResult EditSession::rebindAfterReload(const QList<TimelineRow> &rows)
{
    if (!active()) {
        return EndResult();
    }
    for (const TimelineRow &candidate : rows) {
        if (timelineRowKey(candidate) == m_storedKey) {
            // 记录还在，但**下标可能已经移位**（上面删了一条、别处插入一条）：编辑态跟着它走。
            m_index = candidate.index;
            return EndResult();
        }
    }
    return end(EndReason::Gone);
}

EditSession::EndResult EditSession::afterRowRemoved(int removedIndex)
{
    if (!active()) {
        return EndResult();
    }
    if (m_index == removedIndex) {
        return end(EndReason::Gone);
    }
    if (m_index > removedIndex) {
        --m_index;
    }
    return EndResult();
}

void EditSession::rebindAfterRelocation(const TimelineRow &row,
                                        const QList<TimelineAttachment> &kept)
{
    if (!active()) {
        return;
    }
    m_index = row.index;
    m_storedKey = timelineRowKey(row);
    m_keptAttachments = kept;
}

EditSession::EndResult EditSession::end(EndReason reason)
{
    EndResult result;
    if (!active()) {
        return result;
    }
    result.rowIndex = m_index;
    if (reason == EndReason::Failed) {
        // 记录没写成：编辑态、留下的附件、待存项与编辑器里的草稿**都留着**。
        // 调用方只清这一次刚写出、还没有人引用的图片，然后让用户改完重试。
        return result;
    }
    result.ended = true;
    if (reason == EndReason::Cancelled) {
        // 取消不留文件：待存项里可能有刚录的语音（已落盘），由调用方删。
        result.releasedPendingAttachments = m_pendingAttachments;
        result.discardPendingVoiceFiles = true;
    }
    m_index = -1;
    m_storedKey.clear();
    m_keptAttachments.clear();
    m_pendingAttachments.clear();
    // 会话结束就把守卫清掉：下一条记录重建编辑卡时不再看得到这一条的文字。
    m_editor.clear();
    return result;
}

} // namespace jiwei
