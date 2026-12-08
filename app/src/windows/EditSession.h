// 时间线**行内编辑会话**：把"我在编辑哪一条、手上还留着哪些附件、这一次新加了哪些、
// 编辑器里的草稿在哪"收成一个值对象。
//
// 为什么要有它：这几样此前散在 `TimelineWindow` 的五个成员上（`m_editingRow` /
// `m_editStoredKey` / `m_editKeptAttachments` / `m_editNewAttachments` / `m_editTextEditGuard`），
// 而"退出编辑"的收尾在四处各抄了一遍：整份 reload 发现对象没了、单行删除补丁发现删的是它、
// 保存成功/失败、取消。四份收尾必然分家——已确认的缺陷正是这样来的：
//
//   - 保存失败那一份**无条件**清掉了编辑态与草稿（用户以为存下了，其实什么都没写）；
//   - reload 那一份只判断"记录还在"，不把 `index` 重新绑到按身份找到的那一行；
//   - 编辑器守卫（`m_editTextEditGuard`）不归会话所有，A 取消、同一次回调里又进 B 的编辑时，
//     B 的编辑卡会读到 A 编辑器里的文字；
//   - "什么算有内容可存"在添加面板 / 快速记录窗有一份、编辑保存没有，于是编辑允许存空条目。
//
// 现在会话自己拥有这五样，并且只有四种结束理由：
//
//   - `Saved`：写成了 → 清空；
//   - `Cancelled`：用户取消 → 清空，并把待存项交回去（录音文件要跟着删）；
//   - `Gone`：记录已经不在了（reload / 单行删除补丁）→ 清空；
//   - `Failed`：这一次没写成 → **什么都不清**（编辑态、附件、草稿都留着），调用方只丢掉
//     这一次刚写出、还没有人引用的图片。
//
// 它是**值对象**（不继承 QObject、不碰控件树、不碰磁盘）：`editor` 只是 `QPointer` 守卫，
// 旧编辑器走 `deleteLater()` 时自动置空；换卡的瞬间"沿用用户已输入的文字"也由它回答
// （`draftText()`）。这样 A→B 不会带出 A 的文字——`begin()` / `end()` 都会把守卫清掉。
#pragma once

#include <QList>
#include <QPointer>
#include <QString>

#include "windows/TimelineRows.h"

namespace jiwei
{

class TimelineTextEdit;

class EditSession
{
public:
    enum class EndReason
    {
        Saved,     // 写成了：清空
        Cancelled, // 用户取消：清空，待存项交给调用方删文件
        Gone,      // 编辑对象已经不在了：清空
        Failed,    // 这一次没写成：保留编辑态、附件与草稿
    };

    /// `end()` 的结果。`ended == false` 有两种：本来就不在编辑；或者 `Failed`（会话仍在）。
    struct EndResult
    {
        bool ended = false;
        /// `Cancelled` 时交回的待存项：调用方负责删掉它们里面的录音文件。
        QList<PendingAttachment> releasedPendingAttachments;
        bool discardPendingVoiceFiles = false;
        /// 结束前正在编辑的行下标（`Cancelled` 用它把计划里那一行换回普通卡）。
        int rowIndex = -1;
    };

    bool active() const { return m_index >= 0; }
    int index() const { return m_index; }
    const QString &storedKey() const { return m_storedKey; }

    /// 这一行是不是**这一次编辑**的对象（按核心给的位置下标）。
    bool ownsRow(int rowIndex) const { return m_index >= 0 && rowIndex == m_index; }
    /// 存储态身份是不是这一条（重新定位附件时用它认"改的是不是编辑中的那一行"）。
    bool matchesStoredKey(const QString &key) const
    {
        return m_index >= 0 && m_storedKey == key;
    }

    const QList<TimelineAttachment> &keptAttachments() const { return m_keptAttachments; }
    const QList<PendingAttachment> &pendingAttachments() const { return m_pendingAttachments; }
    QList<TimelineAttachment> &mutableKeptAttachments() { return m_keptAttachments; }
    QList<PendingAttachment> &mutablePendingAttachments() { return m_pendingAttachments; }

    /// 编辑卡上那个编辑器（会话的**守卫**副本：控件被换掉时自动置空）。
    TimelineTextEdit *editor() const { return m_editor.data(); }
    void setEditor(TimelineTextEdit *editor) { m_editor = editor; }

    /// 重建编辑卡时沿用的文字：编辑器还在就用它的（用户可能刚打了字），否则用记录里的原内容。
    /// 会话一结束（`begin` / `end`）守卫就清掉，所以上一条记录的文字不会被带进下一条。
    QString draftText(const QString &fallback) const;

    /// **有没有东西可存**：正文非空 **或** 至少一项附件（留下的已存项 + 本次待存项）。
    /// 判据本身只有一处（`attachment_pipeline::hasAnythingToSave`），添加面板 / 快速记录窗 /
    /// 行内编辑保存都读它——编辑不再能存出一条空记录。
    bool canSave(const QString &content) const;

    /// 进入编辑：记下对象、它的存储态身份与"还留着的已存附件"，清掉上一条的草稿与待存项。
    void begin(int rowIndex, const TimelineRow &row);

    /// 整份 reload 之后按**存储态身份**把 `index` 重新绑到那一行（删掉上面一条会让下标整体前移）。
    /// 找不到就按 `Gone` 结束；返回 `ended == true` 时调用方要退役编辑池行。
    EndResult rebindAfterReload(const QList<TimelineRow> &rows);

    /// 单行删除补丁之后修正下标：删的是编辑中的那一行 → `Gone`；删在它上面 → `index - 1`。
    EndResult afterRowRemoved(int removedIndex);

    /// 重新定位附件之后：存储态身份与"还留着的已存附件"跟着换
    /// （附件是行的身份的一部分，不换的话下一次保存按旧身份找不到这一行）。
    void rebindAfterRelocation(const TimelineRow &row, const QList<TimelineAttachment> &kept);

    EndResult end(EndReason reason);

private:
    int m_index = -1;
    QString m_storedKey;
    QList<TimelineAttachment> m_keptAttachments;
    QList<PendingAttachment> m_pendingAttachments;
    QPointer<TimelineTextEdit> m_editor;
};

} // namespace jiwei
