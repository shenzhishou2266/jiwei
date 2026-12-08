// 分析板探针夹具：500 卡 / 1000 线的压力板必须自洽（id 唯一、端点存在、无重复关系）。
#include "probes/BoardProbeFixtures.h"

#include <QSet>
#include <QTest>

#include "data/TimelineAttachments.h"

namespace jiwei
{
namespace probes
{

class BoardProbeFixturesTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultSpecIsFiveHundredCardsAndOneThousandLinks()
    {
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), StressBoardSpec{});

        QCOMPARE(document.goalId, QStringLiteral("goal-1"));
        QCOMPARE(document.frames.size(), 6);
        QCOMPARE(document.cards.size(), 500);
        QCOMPARE(document.links.size(), 1000);
    }

    void cardIdsAreUniqueAndFollowTheNamingScheme()
    {
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), StressBoardSpec{});

        QSet<QString> ids;
        for (const BoardCard &card : document.cards) {
            QVERIFY(card.id.startsWith(QStringLiteral("stress-card-")));
            QVERIFY2(!ids.contains(card.id), qPrintable(card.id));
            ids.insert(card.id);
        }
        QCOMPARE(ids.size(), document.cards.size());
    }

    void everyLinkHasBothEndpointsAndNoDuplicateTriple()
    {
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), StressBoardSpec{});
        QSet<QString> cardIds;
        for (const BoardCard &card : document.cards) {
            cardIds.insert(card.id);
        }

        QSet<QString> triples;
        for (const BoardLink &link : document.links) {
            QVERIFY(cardIds.contains(link.from));
            QVERIFY(cardIds.contains(link.to));
            QVERIFY(link.from != link.to);
            const QString triple = link.from + QChar(0x1f) + link.to + QChar(0x1f)
                + QString::number(static_cast<int>(link.kind));
            QVERIFY2(!triples.contains(triple), qPrintable(triple));
            triples.insert(triple);
        }
    }

    void imageCardsComeFirstAndCarryTheThumbnailPath()
    {
        StressBoardSpec spec;
        spec.thumbnailPath = QStringLiteral("D:/data/boards/stress-thumb.png");
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), spec);

        int attachments = 0;
        for (const BoardCard &card : document.cards) {
            if (card.kind != BoardCardKind::Attachment) {
                continue;
            }
            ++attachments;
            QVERIFY(card.sourceKind == AttachmentKind::kImage);
            QCOMPARE(card.sourcePath, spec.thumbnailPath);
            QVERIFY(card.sourceState == BoardSourceState::Live);
        }
        QCOMPARE(attachments, 20);
    }

    /// 候选 09：每张附件卡可以指向**不同**图片；旧的单张口径（`thumbnailPath`）仍然保留
    /// 给没给 `thumbnailPaths` 的调用方。
    void distinctThumbnailPathsAreUsedPerCard()
    {
        StressBoardSpec spec;
        spec.thumbnailPath = QStringLiteral("D:/data/boards/fallback.png");
        for (int i = 0; i < spec.imageCards; ++i) {
            spec.thumbnailPaths.append(
                QStringLiteral("D:/data/boards/stress-thumb-%1.png").arg(i, 2, 10, QLatin1Char('0')));
        }
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), spec);

        int index = 0;
        QSet<QString> unique;
        for (const BoardCard &card : document.cards) {
            if (card.kind != BoardCardKind::Attachment) {
                continue;
            }
            QCOMPARE(card.sourcePath, spec.thumbnailPaths.at(index));
            QVERIFY(card.sourceState == BoardSourceState::Live);
            unique.insert(card.sourcePath);
            ++index;
        }
        QCOMPARE(index, spec.imageCards);
        QCOMPARE(unique.size(), spec.imageCards);
    }

    /// 只给一部分 `thumbnailPaths`：超出的按下标回落到 `thumbnailPath`，不越界、不空路径。
    void partialThumbnailPathsFallBackToTheSharedOne()
    {
        StressBoardSpec spec;
        spec.thumbnailPath = QStringLiteral("D:/data/boards/shared.png");
        spec.thumbnailPaths = {QStringLiteral("D:/data/boards/only-one.png")};
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), spec);

        int index = 0;
        for (const BoardCard &card : document.cards) {
            if (card.kind != BoardCardKind::Attachment) {
                continue;
            }
            const QString expected = index == 0 ? spec.thumbnailPaths.constFirst()
                                                : spec.thumbnailPath;
            QCOMPARE(card.sourcePath, expected);
            ++index;
        }
        QCOMPARE(index, spec.imageCards);
    }

    void roleMixShowsEveryKind()
    {
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), StressBoardSpec{});
        QSet<int> roles;
        for (const BoardCard &card : document.cards) {
            if (card.kind == BoardCardKind::Note) {
                roles.insert(static_cast<int>(card.role));
            }
        }
        QCOMPARE(roles.size(), 5);
    }

    void aSmallSpecStaysConsistent()
    {
        StressBoardSpec spec;
        spec.frames = 1;
        spec.imageCards = 2;
        spec.notes = 3;
        spec.columns = 2;
        const BoardDocument document = makeStressBoard(QStringLiteral("goal-1"), spec);

        QCOMPARE(document.frames.size(), 1);
        QCOMPARE(document.cards.size(), 5);
        QCOMPARE(document.links.size(), 10);
    }
};

} // namespace probes
} // namespace jiwei

QTEST_APPLESS_MAIN(jiwei::probes::BoardProbeFixturesTest)

#include "BoardProbeFixturesTest.moc"
