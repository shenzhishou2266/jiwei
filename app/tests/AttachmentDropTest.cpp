// 附件拖放的纯口径测试（票 07 / 需求第 4 条与规格第 25 条）。
//
// 它守的是**静默**错误：拖进来的东西没挂上，用户只会看到"没反应"——没有报错、界面也不变。
// 所以判定与文案都做成纯函数（事实进去、结果出来），测试直接钉住：
//
//   - 文件夹 / 零字节 / 没有读权限 / 拖进来时已经不在 四种情形各自有答案，
//     而且**优先级固定**（文件夹的大小在 Windows 上就是 0，顺序错了每个文件夹都会被说成空文件）；
//   - 收下的与被拒的**顺序都不变**（顺序 = 添加顺序，规格第 15 条）；
//   - 反馈文案逐条说清"哪个文件、为什么"，且理由文案只有一份（与判定同一个出处）；
//   - `fileFactsFor` 那一半真的读磁盘（真文件夹 / 真空文件 / 真的不在）。
#include "windows/AttachmentDrop.h"

#include <QDir>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::attachment_drop;

namespace
{
/// 一个"挂得上"的文件的事实（有内容、读得了）。
FileFacts goodFacts(qint64 size = 4096)
{
    return FileFacts{true, false, size, true};
}

QString nameOf(DropVerdict verdict)
{
    return QString::fromLatin1(verdictName(verdict));
}

/// 会被拒的那五档（`Accept` 不在里面：它没有"理由"）。
const QVector<DropVerdict> kRejectionVerdicts = {DropVerdict::Missing, DropVerdict::Directory,
                                                 DropVerdict::Empty, DropVerdict::Unreadable,
                                                 DropVerdict::UndecodableImage};
} // namespace

class AttachmentDropTest : public QObject
{
    Q_OBJECT

private slots:
    /// 四种"挂不上"各自对应一组事实（票 07 清单第 4 条）。
    void eachRejectionHasItsOwnFacts()
    {
        QCOMPARE(verdictFor(goodFacts()), DropVerdict::Accept);
        QCOMPARE(verdictFor(FileFacts{false, false, 0, false}), DropVerdict::Missing);
        QCOMPARE(verdictFor(FileFacts{true, true, 0, false}), DropVerdict::Directory);
        QCOMPARE(verdictFor(FileFacts{true, false, 0, true}), DropVerdict::Empty);
        QCOMPARE(verdictFor(FileFacts{true, false, 4096, false}), DropVerdict::Unreadable);
    }

    /// 判定的**优先级**是口径的一部分，不是实现细节：
    ///   - 文件夹在 Windows 上大小就是 0——先问"空文件"会把每个文件夹都说成空文件；
    ///   - 读不了的文件不去猜"它是不是空的"：读不了就是读不了。
    void verdictOrderIsFixed()
    {
        QCOMPARE(verdictFor(FileFacts{true, true, 0, true}), DropVerdict::Directory);
        QCOMPARE(verdictFor(FileFacts{false, false, 0, true}), DropVerdict::Missing);
        QCOMPARE(verdictFor(FileFacts{true, false, 0, false}), DropVerdict::Unreadable);
    }

    /// 只有 `Accept` 是"挂得上"。这一条挡的是"新加一个理由，调用方却漏判了"。
    void acceptableOnlyForAccept()
    {
        QVERIFY(acceptable(DropVerdict::Accept));
        for (DropVerdict verdict : kRejectionVerdicts) {
            QVERIFY2(!acceptable(verdict), qPrintable(nameOf(verdict)));
        }
    }

    /// 一批候选 → 一条一个判定（顺序由调用方按候选顺序走，所以"收下的与被拒的两边顺序都不变"
    /// 是一次遍历的自然结果；端到端报告里钉住它）。
    ///
    /// **"图片解不开"与事实那一关在同一张表里**：它不是事后补上去的，而是候选自带的一个事实
    /// （`decodable`）——所以它不会把顺序搅乱，也不会与"文件夹 / 空文件"的判定打架。
    void everyCandidateGetsItsOwnVerdict()
    {
        const QVector<CandidateFile> candidates = {
            {QStringLiteral("D:/拖/会议.mp4"), goodFacts(), true},
            {QStringLiteral("D:/拖/学习资料"), FileFacts{true, true, 0, true}, true},
            {QStringLiteral("D:/拖/复盘.docx"), goodFacts(1024), true},
            {QStringLiteral("D:/拖/坏图.png"), goodFacts(2048), false}, // 扩展名是图片，解不开
            {QStringLiteral("D:/拖/空的.txt"), FileFacts{true, false, 0, true}, true},
            {QStringLiteral("D:/拖/飞了.png"), FileFacts{false, false, 0, false}, true},
            {QStringLiteral("D:/拖/叫png的文件夹"), FileFacts{true, true, 0, true}, false},
        };
        const QVector<DropVerdict> expected = {DropVerdict::Accept,   DropVerdict::Directory,
                                              DropVerdict::Accept,   DropVerdict::UndecodableImage,
                                              DropVerdict::Empty,    DropVerdict::Missing,
                                              DropVerdict::Directory};
        for (int i = 0; i < candidates.size(); ++i) {
            const DropVerdict verdict = verdictFor(candidates.at(i));
            QVERIFY2(verdict == expected.at(i),
                     qPrintable(QStringLiteral("%1：判定 %2，期望 %3")
                                    .arg(candidates.at(i).path, nameOf(verdict),
                                         nameOf(expected.at(i)))));
        }
        // 事实那一关没过时不再看解码结果：叫 `x.png` 的**文件夹**是文件夹，不是"解不开的图片"
        QCOMPARE(verdictFor(CandidateFile{QStringLiteral("D:/拖/叫png的文件夹"),
                                          FileFacts{true, true, 0, true}, false}),
                 DropVerdict::Directory);
    }

    /// 一个都没被拒时不写任何话：界面据此决定"弹不弹那一句"。
    void rejectionTextIsEmptyWhenNothingWasRejected()
    {
        QVERIFY(rejectionText({}).isEmpty());
    }

    /// 反馈文案：**逐个文件**说清"哪个、为什么"（一句泛泛的"有些文件挂不上"没用）。
    void rejectionTextNamesEachFileAndItsReason()
    {
        const QString text = rejectionText({
            {QStringLiteral("D:/拖/学习资料"), DropVerdict::Directory},
            {QStringLiteral("D:/拖/空的.txt"), DropVerdict::Empty},
            {QStringLiteral("D:/拖/锁着的.zip"), DropVerdict::Unreadable},
            {QStringLiteral("D:/拖/坏图.png"), DropVerdict::UndecodableImage},
            {QStringLiteral("D:/拖/飞了.pdf"), DropVerdict::Missing},
        });

        QVERIFY2(text.startsWith(QStringLiteral("下列文件没能挂上")), qPrintable(text));
        // 每个被拒的文件一行（开头那一行是标题）
        QCOMPARE(text.split(QLatin1Char('\n')).size(), 6);
        for (const QString &name : {QStringLiteral("学习资料"), QStringLiteral("空的.txt"),
                                    QStringLiteral("锁着的.zip"), QStringLiteral("坏图.png"),
                                    QStringLiteral("飞了.pdf")}) {
            QVERIFY2(text.contains(name), qPrintable(name));
        }
        // 理由文案与判定同一个出处：报告里不能有第二份"为什么"
        for (DropVerdict verdict : kRejectionVerdicts) {
            QVERIFY2(text.contains(reasonText(verdict)), qPrintable(nameOf(verdict)));
        }
    }

    /// 五档理由两两不同、都不为空；`Accept` 没有"理由"（空串）。
    void reasonTextIsDistinctAndNonEmpty()
    {
        QSet<QString> seen;
        for (DropVerdict verdict : kRejectionVerdicts) {
            const QString reason = reasonText(verdict);
            QVERIFY2(!reason.isEmpty(), qPrintable(nameOf(verdict)));
            QVERIFY2(!seen.contains(reason), qPrintable(reason));
            seen.insert(reason);
        }
        QVERIFY(reasonText(DropVerdict::Accept).isEmpty());
    }

    /// **名字与文案来自同一张表**，而且表覆盖每一个判定值、一档只有一行
    /// （与 `AttachmentKindsTest` 的图标表同一条理由：加一档忘了加行，报告里的名字与给用户看的
    /// 那句话会同时变空，而不会有任何东西报错）。
    void theReasonTableCoversEveryVerdictExactlyOnce()
    {
        const QVector<DropReason> reasons = dropReasons();
        QCOMPARE(reasons.size(), 6); // 六档：Accept + 五档"挂不上"
        QSet<int> seen;
        for (const DropReason &reason : reasons) {
            QVERIFY2(!seen.contains(int(reason.verdict)),
                     qPrintable(QStringLiteral("表里重复了一档：%1").arg(nameOf(reason.verdict))));
            seen.insert(int(reason.verdict));
            QVERIFY2(reason.name != nullptr && *reason.name != '\0', reason.name);
            // 两个取值函数就是从这一行来的（表改了、它们跟着改；不会再有一份并排的 switch）
            QCOMPARE(reasonText(reason.verdict), reason.text);
            QCOMPARE(QString::fromLatin1(verdictName(reason.verdict)),
                     QString::fromLatin1(reason.name));
        }
        QCOMPARE(seen.size(), 6);
    }

    /// 报告里的**稳定名字**：探针与端到端脚本按它断言（`verdict=directory`），
    /// 不能靠中文句子的字面量——句子是给用户看的，改一个字不该让脚本红。
    void verdictNamesAreStableAndDistinct()
    {
        QCOMPARE(nameOf(DropVerdict::Accept), QStringLiteral("accept"));
        QCOMPARE(nameOf(DropVerdict::Missing), QStringLiteral("missing"));
        QCOMPARE(nameOf(DropVerdict::Directory), QStringLiteral("directory"));
        QCOMPARE(nameOf(DropVerdict::Empty), QStringLiteral("empty"));
        QCOMPARE(nameOf(DropVerdict::Unreadable), QStringLiteral("unreadable"));
        QCOMPARE(nameOf(DropVerdict::UndecodableImage), QStringLiteral("undecodableImage"));

        QSet<QString> names;
        for (DropVerdict verdict : kRejectionVerdicts) {
            names.insert(nameOf(verdict));
        }
        names.insert(nameOf(DropVerdict::Accept));
        QCOMPARE(names.size(), 6);
    }

    /// `fileFactsFor` 那一半：真的读磁盘（纯口径再对，事实量错了也白搭）。
    void fileFactsForReadsTheDisk()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const QString file = dir.filePath(QStringLiteral("有内容.txt"));
        {
            QFile out(file);
            QVERIFY(out.open(QIODevice::WriteOnly));
            QCOMPARE(out.write("hello"), qint64(5));
        }
        const QString empty = dir.filePath(QStringLiteral("空的.txt"));
        {
            QFile out(empty);
            QVERIFY(out.open(QIODevice::WriteOnly));
        }
        const QString folder = dir.filePath(QStringLiteral("一个文件夹"));
        QVERIFY(QDir().mkpath(folder));

        QCOMPARE(verdictFor(fileFactsFor(file)), DropVerdict::Accept);
        QCOMPARE(verdictFor(fileFactsFor(empty)), DropVerdict::Empty);
        QCOMPARE(verdictFor(fileFactsFor(folder)), DropVerdict::Directory);
        QCOMPARE(verdictFor(fileFactsFor(dir.filePath(QStringLiteral("不在了.txt")))),
                 DropVerdict::Missing);

        const FileFacts facts = fileFactsFor(file);
        QVERIFY(facts.exists);
        QVERIFY(!facts.isDirectory);
        QCOMPARE(facts.size, qint64(5));
        QVERIFY(facts.readable);
    }
};

QTEST_APPLESS_MAIN(AttachmentDropTest)

#include "AttachmentDropTest.moc"
