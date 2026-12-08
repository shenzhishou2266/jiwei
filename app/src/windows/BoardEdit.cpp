#include "windows/BoardEdit.h"

#include "windows/BoardGeometry.h"
#include "windows/BoardSource.h"

namespace jiwei
{

namespace
{

const QString kReasonNotFound = QStringLiteral("notFound");
const QString kReasonDuplicate = QStringLiteral("duplicate");
const QString kReasonSelfLink = QStringLiteral("selfLink");
const QString kReasonNoChange = QStringLiteral("noChange");

// ---- 定向补丁：编辑意图自己知道改了哪一项，不再靠“整份复制 + 全量 diff”。
//
// 每个 change 都把 before/after 两份值填齐：撤销栈仍按 ADR-0104 存补丁，
// `boardDocumentInverse()` 只交换这两份。坐标/顺序只在新增时用到（afterIndex），
// 删除按 id 摘掉，所以反向遍历记录的 beforeIndex 足够。

int cardIndexById(const BoardDocument &document, const QString &id)
{
    for (int i = 0; i < document.cards.size(); ++i) {
        if (document.cards.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

int linkIndexById(const BoardDocument &document, const QString &id)
{
    for (int i = 0; i < document.links.size(); ++i) {
        if (document.links.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

int frameIndexById(const BoardDocument &document, const QString &id)
{
    for (int i = 0; i < document.frames.size(); ++i) {
        if (document.frames.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

BoardCardChange addedCard(const BoardCard &card, int index)
{
    BoardCardChange change;
    change.presentAfter = true;
    change.afterIndex = index;
    change.after = card;
    return change;
}

BoardCardChange removedCard(const BoardCard &card, int index)
{
    BoardCardChange change;
    change.presentBefore = true;
    change.beforeIndex = index;
    change.before = card;
    return change;
}

BoardCardChange updatedCard(const BoardCard &before, const BoardCard &after, int index)
{
    BoardCardChange change;
    change.presentBefore = true;
    change.presentAfter = true;
    change.beforeIndex = index;
    change.afterIndex = index;
    change.before = before;
    change.after = after;
    return change;
}

BoardLinkChange addedLink(const BoardLink &link, int index)
{
    BoardLinkChange change;
    change.presentAfter = true;
    change.afterIndex = index;
    change.after = link;
    return change;
}

BoardLinkChange removedLink(const BoardLink &link, int index)
{
    BoardLinkChange change;
    change.presentBefore = true;
    change.beforeIndex = index;
    change.before = link;
    return change;
}

BoardLinkChange updatedLink(const BoardLink &before, const BoardLink &after, int index)
{
    BoardLinkChange change;
    change.presentBefore = true;
    change.presentAfter = true;
    change.beforeIndex = index;
    change.afterIndex = index;
    change.before = before;
    change.after = after;
    return change;
}

BoardFrameChange addedFrame(const BoardFrame &frame, int index)
{
    BoardFrameChange change;
    change.presentAfter = true;
    change.afterIndex = index;
    change.after = frame;
    return change;
}

BoardFrameChange removedFrame(const BoardFrame &frame, int index)
{
    BoardFrameChange change;
    change.presentBefore = true;
    change.beforeIndex = index;
    change.before = frame;
    return change;
}

BoardFrameChange updatedFrame(const BoardFrame &before, const BoardFrame &after, int index)
{
    BoardFrameChange change;
    change.presentBefore = true;
    change.presentAfter = true;
    change.beforeIndex = index;
    change.afterIndex = index;
    change.before = before;
    change.after = after;
    return change;
}

void eraseCards(BoardDocument &document, const QSet<QString> &cardIds,
                BoardDocumentPatch *patch)
{
    if (cardIds.isEmpty()) {
        return;
    }
    // 反向遍历：删除后下标不移动，补丁里的 beforeIndex 就是原下标。
    for (int i = document.cards.size() - 1; i >= 0; --i) {
        const BoardCard &card = document.cards.at(i);
        if (cardIds.contains(card.id)) {
            patch->cards.append(removedCard(card, i));
            document.cards.removeAt(i);
        }
    }
}

void eraseLinks(BoardDocument &document, const QSet<QString> &linkIds,
                BoardDocumentPatch *patch)
{
    if (linkIds.isEmpty()) {
        return;
    }
    for (int i = document.links.size() - 1; i >= 0; --i) {
        const BoardLink &link = document.links.at(i);
        if (linkIds.contains(link.id)) {
            patch->links.append(removedLink(link, i));
            document.links.removeAt(i);
        }
    }
}

void eraseFrames(BoardDocument &document, const QSet<QString> &frameIds,
                 BoardDocumentPatch *patch, QStringList *affectedCards)
{
    if (frameIds.isEmpty()) {
        return;
    }
    for (int i = document.frames.size() - 1; i >= 0; --i) {
        const BoardFrame &frame = document.frames.at(i);
        if (frameIds.contains(frame.id)) {
            patch->frames.append(removedFrame(frame, i));
            document.frames.removeAt(i);
        }
    }
    // 删区域不删卡：只把归属清掉；每张受影响的卡落一份原位更新。
    for (int i = 0; i < document.cards.size(); ++i) {
        const BoardCard &current = document.cards.at(i);
        if (current.frameId.isEmpty() || !frameIds.contains(current.frameId)) {
            continue;
        }
        BoardCard after = current;
        after.frameId.clear();
        document.cards[i] = after;
        patch->cards.append(updatedCard(current, after, i));
        if (affectedCards != nullptr) {
            affectedCards->append(after.id);
        }
    }
}

} // namespace

QString boardFrameIdForRect(const BoardDocument &document, const QRectF &rect)
{
    for (const BoardFrame &frame : document.frames) {
        if (boardCenterInFrame(rect, frame.rect)) {
            return frame.id;
        }
    }
    return QString();
}

BoardEditResult boardAddCard(BoardDocument &document, BoardCard card)
{
    BoardEditResult result;
    if (card.id.isEmpty()) {
        card.id = newBoardId(QStringLiteral("card"));
    }
    if (cardIndexById(document, card.id) >= 0) {
        result.reason = kReasonDuplicate;
        result.affectedCardIds.append(card.id);
        return result;
    }
    if (card.frameId.isEmpty()) {
        card.frameId = boardFrameIdForRect(document, card.rect);
    }

    const int index = document.cards.size();
    document.cards.append(card);
    result.ok = true;
    result.patch.cards.append(addedCard(card, index));
    result.affectedCardIds.append(card.id);
    return result;
}

BoardEditResult boardUpdateCard(BoardDocument &document, const BoardCard &card)
{
    BoardEditResult result;
    const int index = cardIndexById(document, card.id);
    if (index < 0) {
        result.reason = kReasonNotFound;
        return result;
    }

    const BoardCard before = document.cards.at(index);
    if (before == card) {
        result.reason = kReasonNoChange;
        return result;
    }

    document.cards[index] = card;
    result.ok = true;
    result.patch.cards.append(updatedCard(before, card, index));
    result.affectedCardIds.append(card.id);
    return result;
}

BoardEditResult boardDeleteCards(BoardDocument &document, const QSet<QString> &cardIds)
{
    BoardEditResult result;
    if (cardIds.isEmpty()) {
        result.reason = kReasonNotFound;
        return result;
    }

    // 删卡连带删线：连线没有端点就不再是连线。
    QSet<QString> danglingLinks;
    for (const BoardLink &link : document.links) {
        if (cardIds.contains(link.from) || cardIds.contains(link.to)) {
            danglingLinks.insert(link.id);
        }
    }

    eraseCards(document, cardIds, &result.patch);
    eraseLinks(document, danglingLinks, &result.patch);
    result.ok = !result.patch.isEmpty();
    if (!result.ok) {
        result.reason = kReasonNotFound;
        return result;
    }
    for (const QString &id : cardIds) {
        result.affectedCardIds.append(id);
    }
    return result;
}

BoardEditResult boardAddLink(BoardDocument &document, const QString &from, const QString &to,
                             BoardLinkKind kind, bool bidirectional, bool showText,
                             const QString &text, const QString &color, qreal width,
                             BoardLinkShape shape, const QString &presetId)
{
    BoardEditResult result;
    if (from.isEmpty() || to.isEmpty() || from == to) {
        result.reason = kReasonSelfLink;
        return result;
    }
    if (cardIndexById(document, from) < 0 || cardIndexById(document, to) < 0) {
        result.reason = kReasonNotFound;
        return result;
    }
    if (boardHasLink(document, from, to, kind)) {
        result.reason = kReasonDuplicate;
        return result;
    }

    BoardLink link;
    link.id = newBoardId(QStringLiteral("link"));
    link.from = from;
    link.to = to;
    link.kind = kind;
    link.bidirectional = bidirectional;
    link.showText = showText;
    link.text = text.trimmed();
    link.color = color;
    link.width = qBound(kBoardLinkMinWidth, width, kBoardLinkMaxWidth);
    link.shape = shape;
    link.presetId = presetId;

    const int index = document.links.size();
    document.links.append(link);
    result.ok = true;
    result.patch.links.append(addedLink(link, index));
    return result;
}

BoardEditResult boardDeleteLinks(BoardDocument &document, const QSet<QString> &linkIds)
{
    BoardEditResult result;
    if (linkIds.isEmpty()) {
        result.reason = kReasonNotFound;
        return result;
    }

    eraseLinks(document, linkIds, &result.patch);
    result.ok = !result.patch.isEmpty();
    if (!result.ok) {
        result.reason = kReasonNotFound;
    }
    return result;
}

BoardEditResult boardUpdateLink(BoardDocument &document, const BoardLink &link)
{
    BoardEditResult result;
    const int index = linkIndexById(document, link.id);
    if (index < 0) {
        result.reason = kReasonNotFound;
        return result;
    }

    const BoardLink before = document.links.at(index);
    if (before == link) {
        result.reason = kReasonNoChange;
        return result;
    }

    document.links[index] = link;
    result.ok = true;
    result.patch.links.append(updatedLink(before, link, index));
    return result;
}

BoardEditResult boardAddFrame(BoardDocument &document, BoardFrame frame)
{
    BoardEditResult result;
    if (frame.id.isEmpty()) {
        frame.id = newBoardId(QStringLiteral("frame"));
    }
    if (frameIndexById(document, frame.id) >= 0) {
        result.reason = kReasonDuplicate;
        return result;
    }

    const int index = document.frames.size();
    document.frames.append(frame);
    result.ok = true;
    result.patch.frames.append(addedFrame(frame, index));
    return result;
}

BoardEditResult boardUpdateFrame(BoardDocument &document, const BoardFrame &frame)
{
    BoardEditResult result;
    const int index = frameIndexById(document, frame.id);
    if (index < 0) {
        result.reason = kReasonNotFound;
        return result;
    }

    const BoardFrame before = document.frames.at(index);
    if (before == frame) {
        result.reason = kReasonNoChange;
        return result;
    }

    document.frames[index] = frame;
    result.ok = true;
    result.patch.frames.append(updatedFrame(before, frame, index));
    return result;
}

BoardEditResult boardDeleteFrames(BoardDocument &document, const QSet<QString> &frameIds)
{
    BoardEditResult result;
    if (frameIds.isEmpty()) {
        result.reason = kReasonNotFound;
        return result;
    }

    eraseFrames(document, frameIds, &result.patch, &result.affectedCardIds);
    result.ok = !result.patch.isEmpty();
    if (!result.ok) {
        result.reason = kReasonNotFound;
    }
    return result;
}

BoardEditResult boardReplaceDocument(BoardDocument &document, const BoardDocument &next)
{
    BoardEditResult result;
    // 整份替换是“换模板 / 换数据目录”这类一次性动作：这里保留 diff，
    // 因为它本来就要比较两份文档；逐条编辑不再走这条。
    const BoardDocument before = document;
    document = next;
    result.patch = boardDocumentDiff(before, document);
    result.ok = !result.patch.isEmpty();
    if (!result.ok) {
        result.reason = kReasonNoChange;
    }
    return result;
}

BoardEditResult boardDeleteSelection(BoardDocument &document, const QSet<QString> &cardIds,
                                     const QSet<QString> &linkIds,
                                     const QSet<QString> &frameIds)
{
    BoardEditResult result;
    if (cardIds.isEmpty() && linkIds.isEmpty() && frameIds.isEmpty()) {
        result.reason = kReasonNotFound;
        return result;
    }

    QSet<QString> linksToDelete = linkIds;
    for (const BoardLink &link : document.links) {
        if (cardIds.contains(link.from) || cardIds.contains(link.to)) {
            linksToDelete.insert(link.id);
        }
    }

    eraseCards(document, cardIds, &result.patch);
    eraseLinks(document, linksToDelete, &result.patch);
    eraseFrames(document, frameIds, &result.patch, &result.affectedCardIds);
    for (const QString &id : cardIds) {
        result.affectedCardIds.append(id);
    }

    result.ok = !result.patch.isEmpty();
    if (!result.ok) {
        result.reason = kReasonNotFound;
    }
    return result;
}

BoardEditResult boardClearBoard(BoardDocument &document)
{
    BoardEditResult result;
    if (document.isEmpty()) {
        result.reason = kReasonNoChange;
        return result;
    }

    // 清空仍把三类内容逐项记进补丁，撤销一次全部回来（ADR-0104）。
    for (int i = 0; i < document.cards.size(); ++i) {
        result.patch.cards.append(removedCard(document.cards.at(i), i));
        result.affectedCardIds.append(document.cards.at(i).id);
    }
    for (int i = 0; i < document.links.size(); ++i) {
        result.patch.links.append(removedLink(document.links.at(i), i));
    }
    for (int i = 0; i < document.frames.size(); ++i) {
        result.patch.frames.append(removedFrame(document.frames.at(i), i));
    }

    document.frames.clear();
    document.cards.clear();
    document.links.clear();

    result.ok = !result.patch.isEmpty();
    return result;
}

} // namespace jiwei
