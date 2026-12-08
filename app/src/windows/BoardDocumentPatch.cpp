#include "windows/BoardDocumentPatch.h"

#include <QHash>
#include <QSet>

#include <algorithm>

namespace jiwei
{

namespace
{

template <typename Item, typename Change>
void applyChanges(QVector<Item> &items, const QVector<Change> &changes)
{
    QSet<QString> removed;
    QHash<QString, QPair<int, Item>> replacements;
    QVector<QPair<int, Item>> additions;
    for (const Change &change : changes) {
        if (!change.presentAfter) {
            if (change.presentBefore) {
                removed.insert(change.before.id);
            }
            continue;
        }
        if (change.presentBefore) {
            replacements.insert(change.after.id, qMakePair(change.afterIndex, change.after));
        } else {
            additions.append(qMakePair(change.afterIndex, change.after));
        }
    }

    QVector<Item> result;
    result.reserve(items.size() + additions.size());
    QSet<QString> applied;
    for (const Item &item : items) {
        if (removed.contains(item.id)) {
            continue;
        }
        const auto found = replacements.constFind(item.id);
        if (found != replacements.constEnd()) {
            result.append(found.value().second);
            applied.insert(item.id);
        } else {
            result.append(item);
        }
    }
    for (auto it = replacements.constBegin(); it != replacements.constEnd(); ++it) {
        if (!applied.contains(it.key())) {
            additions.append(qMakePair(it.value().first, it.value().second));
        }
    }
    std::stable_sort(additions.begin(), additions.end(),
                     [](const QPair<int, Item> &left, const QPair<int, Item> &right) {
                         return left.first < right.first;
                     });
    for (const QPair<int, Item> &addition : additions) {
        const int index = addition.first < 0
            ? result.size()
            : qBound(0, addition.first, result.size());
        result.insert(index, addition.second);
    }
    items = result;
}

} // namespace

BoardDocumentPatch boardDocumentDiff(const BoardDocument &before, const BoardDocument &after)
{
    BoardDocumentPatch patch;

    QHash<QString, int> beforeCards;
    QHash<QString, int> afterCards;
    for (int i = 0; i < before.cards.size(); ++i) {
        beforeCards.insert(before.cards.at(i).id, i);
    }
    for (int i = 0; i < after.cards.size(); ++i) {
        afterCards.insert(after.cards.at(i).id, i);
    }
    for (int i = 0; i < before.cards.size(); ++i) {
        const BoardCard &card = before.cards.at(i);
        const auto found = afterCards.constFind(card.id);
        if (found == afterCards.constEnd()) {
            BoardCardChange change;
            change.presentBefore = true;
            change.beforeIndex = i;
            change.before = card;
            patch.cards.append(change);
        } else if (card != after.cards.at(found.value())) {
            BoardCardChange change;
            change.presentBefore = true;
            change.presentAfter = true;
            change.beforeIndex = i;
            change.afterIndex = found.value();
            change.before = card;
            change.after = after.cards.at(found.value());
            patch.cards.append(change);
        }
    }
    for (int i = 0; i < after.cards.size(); ++i) {
        if (!beforeCards.contains(after.cards.at(i).id)) {
            BoardCardChange change;
            change.presentAfter = true;
            change.afterIndex = i;
            change.after = after.cards.at(i);
            patch.cards.append(change);
        }
    }

    QHash<QString, int> beforeLinks;
    QHash<QString, int> afterLinks;
    for (int i = 0; i < before.links.size(); ++i) {
        beforeLinks.insert(before.links.at(i).id, i);
    }
    for (int i = 0; i < after.links.size(); ++i) {
        afterLinks.insert(after.links.at(i).id, i);
    }
    for (int i = 0; i < before.links.size(); ++i) {
        const BoardLink &link = before.links.at(i);
        const auto found = afterLinks.constFind(link.id);
        if (found == afterLinks.constEnd()) {
            BoardLinkChange change;
            change.presentBefore = true;
            change.beforeIndex = i;
            change.before = link;
            patch.links.append(change);
        } else if (link != after.links.at(found.value())) {
            BoardLinkChange change;
            change.presentBefore = true;
            change.presentAfter = true;
            change.beforeIndex = i;
            change.afterIndex = found.value();
            change.before = link;
            change.after = after.links.at(found.value());
            patch.links.append(change);
        }
    }
    for (int i = 0; i < after.links.size(); ++i) {
        if (!beforeLinks.contains(after.links.at(i).id)) {
            BoardLinkChange change;
            change.presentAfter = true;
            change.afterIndex = i;
            change.after = after.links.at(i);
            patch.links.append(change);
        }
    }

    QHash<QString, int> beforeFrames;
    QHash<QString, int> afterFrames;
    for (int i = 0; i < before.frames.size(); ++i) {
        beforeFrames.insert(before.frames.at(i).id, i);
    }
    for (int i = 0; i < after.frames.size(); ++i) {
        afterFrames.insert(after.frames.at(i).id, i);
    }
    for (int i = 0; i < before.frames.size(); ++i) {
        const BoardFrame &frame = before.frames.at(i);
        const auto found = afterFrames.constFind(frame.id);
        if (found == afterFrames.constEnd()) {
            BoardFrameChange change;
            change.presentBefore = true;
            change.beforeIndex = i;
            change.before = frame;
            patch.frames.append(change);
        } else if (frame != after.frames.at(found.value())) {
            BoardFrameChange change;
            change.presentBefore = true;
            change.presentAfter = true;
            change.beforeIndex = i;
            change.afterIndex = found.value();
            change.before = frame;
            change.after = after.frames.at(found.value());
            patch.frames.append(change);
        }
    }
    for (int i = 0; i < after.frames.size(); ++i) {
        if (!beforeFrames.contains(after.frames.at(i).id)) {
            BoardFrameChange change;
            change.presentAfter = true;
            change.afterIndex = i;
            change.after = after.frames.at(i);
            patch.frames.append(change);
        }
    }

    return patch;
}

BoardDocumentPatch boardDocumentInverse(const BoardDocumentPatch &patch)
{
    BoardDocumentPatch inverse;
    inverse.cards.reserve(patch.cards.size());
    for (const BoardCardChange &change : patch.cards) {
        BoardCardChange reversed;
        reversed.presentBefore = change.presentAfter;
        reversed.presentAfter = change.presentBefore;
        reversed.beforeIndex = change.afterIndex;
        reversed.afterIndex = change.beforeIndex;
        reversed.before = change.after;
        reversed.after = change.before;
        inverse.cards.append(reversed);
    }
    inverse.links.reserve(patch.links.size());
    for (const BoardLinkChange &change : patch.links) {
        BoardLinkChange reversed;
        reversed.presentBefore = change.presentAfter;
        reversed.presentAfter = change.presentBefore;
        reversed.beforeIndex = change.afterIndex;
        reversed.afterIndex = change.beforeIndex;
        reversed.before = change.after;
        reversed.after = change.before;
        inverse.links.append(reversed);
    }
    inverse.frames.reserve(patch.frames.size());
    for (const BoardFrameChange &change : patch.frames) {
        BoardFrameChange reversed;
        reversed.presentBefore = change.presentAfter;
        reversed.presentAfter = change.presentBefore;
        reversed.beforeIndex = change.afterIndex;
        reversed.afterIndex = change.beforeIndex;
        reversed.before = change.after;
        reversed.after = change.before;
        inverse.frames.append(reversed);
    }
    return inverse;
}

void boardApplyPatch(BoardDocument &document, const BoardDocumentPatch &patch)
{
    applyChanges(document.cards, patch.cards);
    applyChanges(document.links, patch.links);
    applyChanges(document.frames, patch.frames);
}

void boardPatchSetWriteBack(BoardDocumentPatch &patch, const QString &cardId,
                            const BoardWriteBack &writeBack)
{
    for (BoardCardChange &change : patch.cards) {
        if (change.presentBefore && change.before.id == cardId) {
            change.before.writeBack = writeBack;
        }
        if (change.presentAfter && change.after.id == cardId) {
            change.after.writeBack = writeBack;
        }
    }
}

} // namespace jiwei
