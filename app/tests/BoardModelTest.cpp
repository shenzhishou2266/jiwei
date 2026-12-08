// 分析板模型：枚举名字、JSON 往返、坏字段/坏版本不悄悄降级、悬空连线丢掉。
#include "data/BoardModel.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

namespace jiwei
{

namespace
{

void compareRect(const QRectF &actual, const QRectF &expected)
{
    QVERIFY2(qAbs(actual.x() - expected.x()) < 0.001, "rect.x");
    QVERIFY2(qAbs(actual.y() - expected.y()) < 0.001, "rect.y");
    QVERIFY2(qAbs(actual.width() - expected.width()) < 0.001, "rect.w");
    QVERIFY2(qAbs(actual.height() - expected.height()) < 0.001, "rect.h");
}

BoardDocument sample()
{
    BoardDocument document;
    document.goalId = QStringLiteral("goal-1");
    document.updatedAt = 123;
    document.viewportCenter = QPointF(480, 300);
    document.zoom = 0.8;
    document.viewportSaved = true;

    BoardFrame frame;
    frame.id = QStringLiteral("frame-why");
    frame.title = QStringLiteral("为什么");
    frame.hint = QStringLiteral("一条假设一张卡");
    frame.rect = QRectF(370, 140, 300, 620);
    frame.tone = BoardFrameTone::Orange;
    frame.color = QStringLiteral("#123456");
    frame.index = QStringLiteral("②");
    document.frames.append(frame);

    BoardCard note;
    note.id = QStringLiteral("card-q");
    note.kind = BoardCardKind::Note;
    note.role = BoardCardRole::Question;
    note.text = QStringLiteral("为什么只进了 1 个二面？");
    note.rect = QRectF(388, 194, 264, 80);
    note.frameId = frame.id;
    document.cards.append(note);

    BoardCard entry;
    entry.id = QStringLiteral("card-entry");
    entry.kind = BoardCardKind::Entry;
    entry.sourceGoalId = QStringLiteral("goal-1");
    entry.sourceEntryId = QStringLiteral("entry-abc");
    entry.text = QStringLiteral("面试反馈");
    entry.rect = QRectF(68, 292, 254, 112);
    entry.frameId = QStringLiteral("frame-fact");
    entry.snapshot.title = QStringLiteral("面试反馈：岗位不匹配");
    entry.snapshot.date = QStringLiteral("03-12");
    entry.snapshot.entryType = 1;
    entry.snapshot.attachmentCount = 2;
    document.cards.append(entry);

    BoardCard conclusion = note;
    conclusion.id = QStringLiteral("card-conclusion");
    conclusion.role = BoardCardRole::Conclusion;
    conclusion.text = QStringLiteral("先补作品集，再投 5 家");
    conclusion.writeBack.kind = BoardWriteBackKind::Decision;
    conclusion.writeBack.targetId = QStringLiteral("entry-decision");
    conclusion.writeBack.label = QStringLiteral("决策 · 03-18");
    conclusion.writeBack.text = conclusion.text;
    conclusion.writeBack.at = 456;
    document.cards.append(conclusion);

    BoardLink link;
    link.id = QStringLiteral("link-1");
    link.from = entry.id;
    link.to = conclusion.id;
    link.kind = BoardLinkKind::Causes;
    document.links.append(link);
    return document;
}

} // namespace

class BoardModelTest : public QObject
{
    Q_OBJECT

private slots:
    void enumNamesRoundTrip()
    {
        for (const BoardCardKind kind : {BoardCardKind::Note, BoardCardKind::Entry,
                                         BoardCardKind::Attachment, BoardCardKind::Goal}) {
            BoardCardKind parsed = BoardCardKind::Note;
            QVERIFY(boardCardKindFromName(boardCardKindName(kind), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(kind));
        }
        for (const BoardCardRole role : {BoardCardRole::Note, BoardCardRole::Question,
                                          BoardCardRole::Hypothesis, BoardCardRole::Conclusion,
                                          BoardCardRole::Action}) {
            BoardCardRole parsed = BoardCardRole::Note;
            QVERIFY(boardCardRoleFromName(boardCardRoleName(role), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(role));
        }
        for (const BoardTextAlign align : {BoardTextAlign::Left, BoardTextAlign::Center,
                                           BoardTextAlign::Right}) {
            BoardTextAlign parsed = BoardTextAlign::Left;
            QVERIFY(boardTextAlignFromName(boardTextAlignName(align), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(align));
        }
        for (const BoardLinkKind kind : {BoardLinkKind::Supports, BoardLinkKind::Refutes,
                                         BoardLinkKind::Causes, BoardLinkKind::Related}) {
            BoardLinkKind parsed = BoardLinkKind::Related;
            QVERIFY(boardLinkKindFromName(boardLinkKindName(kind), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(kind));
        }
        for (const BoardLinkShape shape : {BoardLinkShape::Curve, BoardLinkShape::Straight,
                                           BoardLinkShape::Manual}) {
            BoardLinkShape parsed = BoardLinkShape::Curve;
            QVERIFY(boardLinkShapeFromName(boardLinkShapeName(shape), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(shape));
        }
        for (const BoardFrameTone tone : {BoardFrameTone::Blue, BoardFrameTone::Orange,
                                           BoardFrameTone::Purple, BoardFrameTone::Green}) {
            BoardFrameTone parsed = BoardFrameTone::Blue;
            QVERIFY(boardFrameToneFromName(boardFrameToneName(tone), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(tone));
        }
        for (const BoardWriteBackKind kind : {BoardWriteBackKind::Decision,
                                               BoardWriteBackKind::SubGoal,
                                               BoardWriteBackKind::ProcessAnalysis}) {
            BoardWriteBackKind parsed = BoardWriteBackKind::None;
            QVERIFY(boardWriteBackKindFromName(boardWriteBackKindName(kind), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(kind));
        }

        BoardCardKind kind = BoardCardKind::Note;
        QVERIFY(!boardCardKindFromName(QStringLiteral("Bogus"), &kind));
        BoardCardRole role = BoardCardRole::Note;
        QVERIFY(!boardCardRoleFromName(QStringLiteral("Bogus"), &role));
        BoardLinkKind link = BoardLinkKind::Related;
        QVERIFY(!boardLinkKindFromName(QStringLiteral("Bogus"), &link));
        BoardLinkShape shape = BoardLinkShape::Curve;
        QVERIFY(!boardLinkShapeFromName(QStringLiteral("Bogus"), &shape));
        BoardFrameTone tone = BoardFrameTone::Blue;
        QVERIFY(!boardFrameToneFromName(QStringLiteral("Bogus"), &tone));
        BoardWriteBackKind writeBack = BoardWriteBackKind::None;
        QVERIFY(!boardWriteBackKindFromName(QStringLiteral("Bogus"), &writeBack));
        BoardTextAlign align = BoardTextAlign::Left;
        QVERIFY(!boardTextAlignFromName(QStringLiteral("Bogus"), &align));
    }

    void sourceStateNamesRoundTripAndPersist()
    {
        for (const BoardSourceState state : {BoardSourceState::Live, BoardSourceState::Deleted,
                                             BoardSourceState::Unavailable,
                                             BoardSourceState::MissingFile}) {
            BoardSourceState parsed = BoardSourceState::Live;
            QVERIFY(boardSourceStateFromName(boardSourceStateName(state), &parsed));
            QCOMPARE(static_cast<int>(parsed), static_cast<int>(state));
        }
        BoardSourceState parsed = BoardSourceState::Live;
        QVERIFY(!boardSourceStateFromName(QStringLiteral("Bogus"), &parsed));

        BoardDocument document = sample();
        document.card(QStringLiteral("card-entry"))->sourceState = BoardSourceState::Deleted;
        QString error;
        const BoardDocument read = BoardDocument::fromJson(document.toJson(), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardCard *entry = read.card(QStringLiteral("card-entry"));
        QVERIFY(entry != nullptr);
        QCOMPARE(static_cast<int>(entry->sourceState),
                 static_cast<int>(BoardSourceState::Deleted));
        // Live 是默认值，不写进文件（旧板文件读进来仍是 Live）。
        QVERIFY(!document.toJson()
                     .value(QStringLiteral("Cards"))
                     .toArray()
                     .at(0)
                     .toObject()
                     .contains(QStringLiteral("SourceState")));
    }

    void newIdIsUniqueAndPrefixed()
    {
        const QString first = newBoardId(QStringLiteral("card"));
        const QString second = newBoardId(QStringLiteral("card"));
        QVERIFY(first.startsWith(QStringLiteral("card-")));
        QVERIFY(!first.isEmpty());
        QVERIFY(first != second);
    }

    void jsonRoundTripKeepsEveryField()
    {
        const BoardDocument original = sample();
        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(original.toJson(), &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));

        QCOMPARE(parsed.version, 1);
        QCOMPARE(parsed.goalId, original.goalId);
        QCOMPARE(parsed.updatedAt, original.updatedAt);
        QVERIFY(qAbs(parsed.viewportCenter.x() - 480.0) < 0.001);
        QVERIFY(qAbs(parsed.viewportCenter.y() - 300.0) < 0.001);
        QVERIFY(qAbs(parsed.zoom - 0.8) < 0.001);
        QVERIFY(parsed.viewportSaved);
        QCOMPARE(parsed.frames.size(), 1);
        compareRect(parsed.frames.at(0).rect, original.frames.at(0).rect);
        QCOMPARE(static_cast<int>(parsed.frames.at(0).tone),
                 static_cast<int>(BoardFrameTone::Orange));
        QCOMPARE(parsed.frames.at(0).color, QStringLiteral("#123456"));

        QCOMPARE(parsed.cards.size(), 3);
        const BoardCard *note = parsed.card(QStringLiteral("card-q"));
        QVERIFY(note != nullptr);
        QCOMPARE(static_cast<int>(note->role), static_cast<int>(BoardCardRole::Question));
        QCOMPARE(note->text, QStringLiteral("为什么只进了 1 个二面？"));
        QCOMPARE(note->frameId, QStringLiteral("frame-why"));

        const BoardCard *entry = parsed.card(QStringLiteral("card-entry"));
        QVERIFY(entry != nullptr);
        QCOMPARE(static_cast<int>(entry->kind), static_cast<int>(BoardCardKind::Entry));
        QCOMPARE(entry->sourceEntryId, QStringLiteral("entry-abc"));
        QCOMPARE(entry->snapshot.attachmentCount, 2);
        QCOMPARE(entry->snapshot.entryType, 1);

        const BoardCard *conclusion = parsed.card(QStringLiteral("card-conclusion"));
        QVERIFY(conclusion != nullptr);
        QCOMPARE(static_cast<int>(conclusion->writeBack.kind),
                 static_cast<int>(BoardWriteBackKind::Decision));
        QCOMPARE(conclusion->writeBack.label, QStringLiteral("决策 · 03-18"));
        QCOMPARE(conclusion->writeBack.text, conclusion->text);
        QCOMPARE(conclusion->writeBack.at, 456);

        QCOMPARE(parsed.links.size(), 1);
        QCOMPARE(static_cast<int>(parsed.links.at(0).kind),
                 static_cast<int>(BoardLinkKind::Causes));
        QCOMPARE(parsed.links.at(0).from, QStringLiteral("card-entry"));
        QCOMPARE(parsed.links.at(0).to, QStringLiteral("card-conclusion"));
    }

    void linkShapeRoundTripsAndDefaultsToCurve()
    {
        BoardDocument document = sample();
        BoardLink *link = document.link(QStringLiteral("link-1"));
        QVERIFY(link != nullptr);
        link->shape = BoardLinkShape::Manual;
        link->bend = QPointF(18, -32);

        const QJsonObject object = document.toJson();
        const QJsonObject serialized =
            object.value(QStringLiteral("Links")).toArray().at(0).toObject();
        QCOMPARE(serialized.value(QStringLiteral("Shape")).toString(), QStringLiteral("Manual"));
        QVERIFY(qAbs(serialized.value(QStringLiteral("BendX")).toDouble() - 18.0) < 0.001);
        QVERIFY(qAbs(serialized.value(QStringLiteral("BendY")).toDouble() + 32.0) < 0.001);

        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardLink *read = parsed.link(QStringLiteral("link-1"));
        QVERIFY(read != nullptr);
        QCOMPARE(static_cast<int>(read->shape), static_cast<int>(BoardLinkShape::Manual));
        QVERIFY(qAbs(read->bend.x() - 18.0) < 0.001);
        QVERIFY(qAbs(read->bend.y() + 32.0) < 0.001);

        // 直线不写弯折；缺 Shape 的旧板文件按曲线读。
        BoardDocument straightDocument = sample();
        straightDocument.link(QStringLiteral("link-1"))->shape = BoardLinkShape::Straight;
        straightDocument.link(QStringLiteral("link-1"))->bend = QPointF(99, 99);
        const QJsonObject straightObject = straightDocument.toJson();
        const QJsonObject straightLink =
            straightObject.value(QStringLiteral("Links")).toArray().at(0).toObject();
        QCOMPARE(straightLink.value(QStringLiteral("Shape")).toString(),
                 QStringLiteral("Straight"));
        QVERIFY(!straightLink.contains(QStringLiteral("BendX")));
        const BoardDocument straightParsed =
            BoardDocument::fromJson(straightObject, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(static_cast<int>(straightParsed.link(QStringLiteral("link-1"))->shape),
                 static_cast<int>(BoardLinkShape::Straight));
        QVERIFY(straightParsed.link(QStringLiteral("link-1"))->bend.isNull());

        QJsonObject old = sample().toJson();
        QJsonArray links = old.value(QStringLiteral("Links")).toArray();
        QJsonObject oldLink = links.at(0).toObject();
        oldLink.remove(QStringLiteral("Shape"));
        oldLink.remove(QStringLiteral("BendX"));
        oldLink.remove(QStringLiteral("BendY"));
        links.replace(0, oldLink);
        old.insert(QStringLiteral("Links"), links);
        const BoardDocument oldParsed = BoardDocument::fromJson(old, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardLink *oldRead = oldParsed.link(QStringLiteral("link-1"));
        QVERIFY(oldRead != nullptr);
        QCOMPARE(static_cast<int>(oldRead->shape), static_cast<int>(BoardLinkShape::Curve));
        QVERIFY(oldRead->bend.isNull());
    }

    void linkAppearanceRoundTripsAndDefaults()
    {
        BoardDocument document = sample();
        BoardLink *link = document.link(QStringLiteral("link-1"));
        QVERIFY(link != nullptr);
        link->text = QStringLiteral("因为所以");
        link->color = QStringLiteral("#3b82f6");
        link->width = 3.6;
        link->bidirectional = true;
        link->showText = false;
        link->presetId = QStringLiteral("preset-supports");

        const QJsonObject object = document.toJson();
        const QJsonObject serialized =
            object.value(QStringLiteral("Links")).toArray().at(0).toObject();
        QCOMPARE(serialized.value(QStringLiteral("Text")).toString(),
                 QStringLiteral("因为所以"));
        QCOMPARE(serialized.value(QStringLiteral("Color")).toString(),
                 QStringLiteral("#3b82f6"));
        QVERIFY(qAbs(serialized.value(QStringLiteral("Width")).toDouble() - 3.6) < 0.001);
        QVERIFY(serialized.value(QStringLiteral("Bidirectional")).toBool(false));
        QVERIFY(serialized.contains(QStringLiteral("ShowText")));
        QCOMPARE(serialized.value(QStringLiteral("ShowText")).toBool(true), false);
        QCOMPARE(serialized.value(QStringLiteral("PresetId")).toString(),
                 QStringLiteral("preset-supports"));

        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardLink *read = parsed.link(QStringLiteral("link-1"));
        QVERIFY(read != nullptr);
        QCOMPARE(read->text, QStringLiteral("因为所以"));
        QCOMPARE(read->color, QStringLiteral("#3b82f6"));
        QVERIFY(qAbs(read->width - 3.6) < 0.001);
        QVERIFY(read->bidirectional);
        QVERIFY(!read->showText);
        QCOMPARE(read->presetId, QStringLiteral("preset-supports"));

        // 默认值不写进文件：旧板文件读进来仍是空文本 / 默认色 / 2px / 单向 / 显示文本。
        BoardDocument plain = sample();
        const QJsonObject plainLink =
            plain.toJson().value(QStringLiteral("Links")).toArray().at(0).toObject();
        QVERIFY(!plainLink.contains(QStringLiteral("Text")));
        QVERIFY(!plainLink.contains(QStringLiteral("Color")));
        QVERIFY(!plainLink.contains(QStringLiteral("Width")));
        QVERIFY(!plainLink.contains(QStringLiteral("Bidirectional")));
        QVERIFY(!plainLink.contains(QStringLiteral("ShowText")));
        QVERIFY(!plainLink.contains(QStringLiteral("PresetId")));

        QJsonObject old = sample().toJson();
        QJsonArray links = old.value(QStringLiteral("Links")).toArray();
        QJsonObject oldLink = links.at(0).toObject();
        oldLink.remove(QStringLiteral("Text"));
        oldLink.remove(QStringLiteral("Color"));
        oldLink.remove(QStringLiteral("Width"));
        oldLink.remove(QStringLiteral("Bidirectional"));
        oldLink.remove(QStringLiteral("ShowText"));
        oldLink.remove(QStringLiteral("PresetId"));
        oldLink.insert(QStringLiteral("Width"), 99.0); // 越界值夹到上限
        oldLink.insert(QStringLiteral("Color"), QStringLiteral("not-a-color"));
        links.replace(0, oldLink);
        old.insert(QStringLiteral("Links"), links);
        const BoardDocument oldParsed = BoardDocument::fromJson(old, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardLink *oldRead = oldParsed.link(QStringLiteral("link-1"));
        QVERIFY(oldRead != nullptr);
        QVERIFY(oldRead->text.isEmpty());
        QVERIFY(oldRead->color.isEmpty());
        QVERIFY(qAbs(oldRead->width - kBoardLinkMaxWidth) < 0.001);
        QVERIFY(oldRead->showText);
        QVERIFY(oldRead->presetId.isEmpty());
        QVERIFY(!oldRead->bidirectional);
    }

    void fixedSizeRoundTripsAndDefaultsToAuto()
    {        BoardDocument document = sample();
        document.card(QStringLiteral("card-q"))->fixedSize = true;
        document.card(QStringLiteral("card-q"))->expanded = true;
        const QJsonObject object = document.toJson();
        const QJsonArray cards = object.value(QStringLiteral("Cards")).toArray();
        QVERIFY(cards.at(0).toObject().value(QStringLiteral("FixedSize")).toBool(false));
        QVERIFY(cards.at(0).toObject().value(QStringLiteral("Expanded")).toBool(false));

        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(parsed.card(QStringLiteral("card-q"))->fixedSize);
        QVERIFY(parsed.card(QStringLiteral("card-q"))->expanded);
        QVERIFY(!parsed.card(QStringLiteral("card-entry"))->fixedSize);
        QVERIFY(!parsed.card(QStringLiteral("card-entry"))->expanded);

        // 旧板文件没有这两个字段：按自动高度、收起态读，不能因为缺字段报错。
        QJsonObject old = sample().toJson();
        QJsonArray oldCards = old.value(QStringLiteral("Cards")).toArray();
        QJsonObject oldNote = oldCards.at(0).toObject();
        oldNote.remove(QStringLiteral("FixedSize"));
        oldNote.remove(QStringLiteral("Expanded"));
        oldCards.replace(0, oldNote);
        old.insert(QStringLiteral("Cards"), oldCards);
        const BoardDocument oldParsed = BoardDocument::fromJson(old, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(!oldParsed.card(QStringLiteral("card-q"))->fixedSize);
        QVERIFY(!oldParsed.card(QStringLiteral("card-q"))->expanded);
    }

    void cardTextStyleRoundTripsAndDefaults()
    {
        BoardDocument document = sample();
        BoardCard *note = document.card(QStringLiteral("card-q"));
        QVERIFY(note != nullptr);
        note->textSize = 16;
        note->textColor = QStringLiteral("#ef4444");
        note->textBold = true;
        note->textItalic = true;
        note->textAlign = BoardTextAlign::Center;

        const QJsonObject object = document.toJson();
        const QJsonObject serialized =
            object.value(QStringLiteral("Cards")).toArray().at(0).toObject();
        QCOMPARE(serialized.value(QStringLiteral("TextSize")).toInt(), 16);
        QCOMPARE(serialized.value(QStringLiteral("TextColor")).toString(),
                 QStringLiteral("#ef4444"));
        QVERIFY(serialized.value(QStringLiteral("TextBold")).toBool(false));
        QVERIFY(serialized.value(QStringLiteral("TextItalic")).toBool(false));
        QCOMPARE(serialized.value(QStringLiteral("TextAlign")).toString(),
                 QStringLiteral("Center"));

        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardCard *read = parsed.card(QStringLiteral("card-q"));
        QVERIFY(read != nullptr);
        QCOMPARE(read->textSize, 16);
        QCOMPARE(read->textColor, QStringLiteral("#ef4444"));
        QVERIFY(read->textBold);
        QVERIFY(read->textItalic);
        QCOMPARE(static_cast<int>(read->textAlign), static_cast<int>(BoardTextAlign::Center));

        // 默认值不写进文件：旧板文件读进来仍是 0 / 空 / 不粗 / 斜体关 / 左对齐。
        BoardDocument plain = sample();
        const QJsonObject plainCard =
            plain.toJson().value(QStringLiteral("Cards")).toArray().at(0).toObject();
        QVERIFY(!plainCard.contains(QStringLiteral("TextSize")));
        QVERIFY(!plainCard.contains(QStringLiteral("TextColor")));
        QVERIFY(!plainCard.contains(QStringLiteral("TextBold")));
        QVERIFY(!plainCard.contains(QStringLiteral("TextItalic")));
        QVERIFY(!plainCard.contains(QStringLiteral("TextAlign")));

        QJsonObject old = sample().toJson();
        QJsonArray cards = old.value(QStringLiteral("Cards")).toArray();
        QJsonObject oldCard = cards.at(0).toObject();
        oldCard.remove(QStringLiteral("TextSize"));
        oldCard.remove(QStringLiteral("TextColor"));
        oldCard.remove(QStringLiteral("TextBold"));
        oldCard.remove(QStringLiteral("TextItalic"));
        oldCard.remove(QStringLiteral("TextAlign"));
        oldCard.insert(QStringLiteral("TextSize"), 99);            // 越界夹到上限
        oldCard.insert(QStringLiteral("TextColor"), QStringLiteral("not-a-color"));
        cards.replace(0, oldCard);
        old.insert(QStringLiteral("Cards"), cards);
        const BoardDocument oldParsed = BoardDocument::fromJson(old, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const BoardCard *oldRead = oldParsed.card(QStringLiteral("card-q"));
        QVERIFY(oldRead != nullptr);
        QCOMPARE(oldRead->textSize, kBoardCardMaxTextSize);
        QVERIFY(oldRead->textColor.isEmpty());
        QVERIFY(!oldRead->textBold);
        QVERIFY(!oldRead->textItalic);
        QCOMPARE(static_cast<int>(oldRead->textAlign),
                 static_cast<int>(BoardTextAlign::Left));
    }

    void futureVersionIsAnErrorNotASilentRead()
    {
        QJsonObject object = sample().toJson();
        object.insert(QStringLiteral("Version"), 2);
        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY(!error.isEmpty());
        QVERIFY(parsed.goalId.isEmpty());
    }

    void unknownEnumsAreErrors()
    {
        {
            QJsonObject object = sample().toJson();
            QJsonArray cards = object.value(QStringLiteral("Cards")).toArray();
            QJsonObject card = cards.at(0).toObject();
            card.insert(QStringLiteral("Kind"), QStringLiteral("Bogus"));
            cards.replace(0, card);
            object.insert(QStringLiteral("Cards"), cards);
            QString error;
            BoardDocument::fromJson(object, &error);
            QVERIFY(!error.isEmpty());
        }
        {
            QJsonObject object = sample().toJson();
            QJsonArray frames = object.value(QStringLiteral("Frames")).toArray();
            QJsonObject frame = frames.at(0).toObject();
            frame.insert(QStringLiteral("Tone"), QStringLiteral("Bogus"));
            frames.replace(0, frame);
            object.insert(QStringLiteral("Frames"), frames);
            QString error;
            BoardDocument::fromJson(object, &error);
            QVERIFY(!error.isEmpty());
        }
        {
            QJsonObject object = sample().toJson();
            QJsonArray links = object.value(QStringLiteral("Links")).toArray();
            QJsonObject link = links.at(0).toObject();
            link.insert(QStringLiteral("Kind"), QStringLiteral("Bogus"));
            links.replace(0, link);
            object.insert(QStringLiteral("Links"), links);
            QString error;
            BoardDocument::fromJson(object, &error);
            QVERIFY(!error.isEmpty());
        }
        {
            QJsonObject object = sample().toJson();
            QJsonArray links = object.value(QStringLiteral("Links")).toArray();
            QJsonObject link = links.at(0).toObject();
            link.insert(QStringLiteral("Shape"), QStringLiteral("Bogus"));
            links.replace(0, link);
            object.insert(QStringLiteral("Links"), links);
            QString error;
            BoardDocument::fromJson(object, &error);
            QVERIFY(!error.isEmpty());
        }
        {
            QJsonObject object = sample().toJson();
            QJsonArray cards = object.value(QStringLiteral("Cards")).toArray();
            QJsonObject card = cards.at(0).toObject();
            card.insert(QStringLiteral("TextAlign"), QStringLiteral("Bogus"));
            cards.replace(0, card);
            object.insert(QStringLiteral("Cards"), cards);
            QString error;
            BoardDocument::fromJson(object, &error);
            QVERIFY(!error.isEmpty());
        }
    }

    void danglingLinksAreDropped()
    {
        QJsonObject object = sample().toJson();
        QJsonArray links = object.value(QStringLiteral("Links")).toArray();
        QJsonObject link = links.at(0).toObject();
        link.insert(QStringLiteral("To"), QStringLiteral("card-missing"));
        links.replace(0, link);
        object.insert(QStringLiteral("Links"), links);
        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QVERIFY(parsed.links.isEmpty());
    }

    void duplicateCardIdsAreErrors()
    {
        QJsonObject object = sample().toJson();
        QJsonArray cards = object.value(QStringLiteral("Cards")).toArray();
        QJsonObject duplicate = cards.at(0).toObject();
        cards.append(duplicate);
        object.insert(QStringLiteral("Cards"), cards);
        QString error;
        BoardDocument::fromJson(object, &error);
        QVERIFY(!error.isEmpty());
    }

    void unknownFieldsAreIgnored()
    {
        QJsonObject object = sample().toJson();
        object.insert(QStringLiteral("FutureField"), QStringLiteral("ignore me"));
        QString error;
        const BoardDocument parsed = BoardDocument::fromJson(object, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(parsed.cards.size(), 3);
    }
};

} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::BoardModelTest)

#include "BoardModelTest.moc"
