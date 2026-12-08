// "其它文件"那一行要写什么、点一下该给什么反馈（票 06 的纯口径模块）。
//
// 这三样都**没有测试以外的观测手段**：
//   - 名字取错（拿整条路径当名字、或者名字里带上了目录）不会报错，只会让"搜不着"；
//   - 大小文案写错只是难看；
//   - 反馈判错会让用户"点了没反应"（文件明明不在，却什么都不说），也不会报错。
// 所以做成纯函数，这里把口径逐条钉住。
#include "windows/AttachmentDisplay.h"

#include <QtTest>

#include <limits>

using namespace jiwei;
using namespace jiwei::attachment_display;

class AttachmentDisplayTest : public QObject
{
    Q_OBJECT

private slots:
    /// 附件的名字 = 路径的**最后一段**（`/` 与 `\` 都认）；拿不到名字时是**空串**——
    /// 这里**不**退回整条路径（写给用户看的那一份在隔壁 `attachmentDisplayName`）。
    ///
    /// 这一份有**四个用户**（票 11 收成一处）：卡片那一行写的名字、拖放被拒那句提示里的名字、
    /// "重新定位附件：…"标题里的名字，以及**搜索匹配的名字**。谁自己写一份取法（或自己切路径），
    /// "写着却搜不出来"就会悄悄发生。
    void attachmentFileNameIsTheLastPathSegment()
    {
        QCOMPARE(attachmentFileName(QStringLiteral("D:/文档/报告.docx")), QStringLiteral("报告.docx"));
        QCOMPARE(attachmentFileName(QStringLiteral("D:\\文档\\报告.docx")), QStringLiteral("报告.docx"));
        // 数据目录里的自产附件（图片 / 录音）记的是相对路径——名字同样是最后一段
        QCOMPARE(attachmentFileName(QStringLiteral("images/a.png")), QStringLiteral("a.png"));
        QCOMPARE(attachmentFileName(QStringLiteral("recordings/v.m4a")), QStringLiteral("v.m4a"));
        // 没有分隔符 = 它自己就是名字
        QCOMPARE(attachmentFileName(QStringLiteral("报告.docx")), QStringLiteral("报告.docx"));

        // 拿不到名字的那一档：空路径 / 以分隔符结尾 / 盘根。**空串**——目录名不是名字，
        // 拿它当名字会让搜索命中的是目录（见 `TimelineRowsTest` 那条"只搜名字不搜路径"）。
        QVERIFY(attachmentFileName(QString()).isEmpty());
        QVERIFY(attachmentFileName(QStringLiteral("D:/文档/")).isEmpty());
        QVERIFY(attachmentFileName(QStringLiteral("images/")).isEmpty());
        QVERIFY(attachmentFileName(QStringLiteral("D:/")).isEmpty());
    }

    /// 写给用户看的那一份：**名字，拿不到才退回整条路径**（绝不写一个空名字）。
    ///
    /// 它与 `attachmentFileName` 的差别**只有**那一档，而那一档是有意的：卡片那一行得写出点
    /// 东西来，而**搜索不拿整条路径去比**（不然搜一个盘符 / 目录名会捞出一堆记录）。
    void attachmentDisplayNameFallsBackToTheWholePath()
    {
        QCOMPARE(attachmentDisplayName(QStringLiteral("D:/文档/报告.docx")),
                 QStringLiteral("报告.docx"));
        QCOMPARE(attachmentDisplayName(QStringLiteral("D:\\文档\\报告.docx")),
                 QStringLiteral("报告.docx"));
        QCOMPARE(attachmentDisplayName(QStringLiteral("images/a.png")), QStringLiteral("a.png"));
        // 拿不到名字：退回传进来的那一条（这两例就是"卡片上写着整条路径、但搜不到"的那一档）
        QCOMPARE(attachmentDisplayName(QStringLiteral("D:/")), QStringLiteral("D:/"));
        QCOMPARE(attachmentDisplayName(QStringLiteral("D:/文档/")), QStringLiteral("D:/文档/"));
        QVERIFY(attachmentDisplayName(QString()).isEmpty());
    }

    /// 1024 以下按字节写，单位与数字之间一个空格。
    void bytesBelowOneKilobyteAreWrittenAsBytes()
    {
        QCOMPARE(fileSizeText(0), QStringLiteral("0 B")); // 真的是空文件，与"量不到"不同
        QCOMPARE(fileSizeText(1), QStringLiteral("1 B"));
        QCOMPARE(fileSizeText(512), QStringLiteral("512 B"));
        QCOMPARE(fileSizeText(1023), QStringLiteral("1023 B"));
    }

    /// 一个单位内小于 10 时留一位小数（区分"1 KB 还是 9 KB"），大于等于 10 时取整。
    void kilobytesAndAboveKeepOneDecimalOnlyWhenSmall()
    {
        QCOMPARE(fileSizeText(1024), QStringLiteral("1.0 KB"));
        QCOMPARE(fileSizeText(1536), QStringLiteral("1.5 KB"));
        QCOMPARE(fileSizeText(9 * 1024 + 512), QStringLiteral("9.5 KB"));
        QCOMPARE(fileSizeText(10240), QStringLiteral("10 KB"));
        QCOMPARE(fileSizeText(20 * 1024), QStringLiteral("20 KB"));
        QCOMPARE(fileSizeText(1024 * 1024), QStringLiteral("1.0 MB"));
        QCOMPARE(fileSizeText(367001600), QStringLiteral("350 MB")); // 350 MiB
        QCOMPARE(fileSizeText(qint64(1024) * 1024 * 1024), QStringLiteral("1.0 GB"));
        QCOMPARE(fileSizeText(qint64(1024) * 1024 * 1024 * 1024), QStringLiteral("1.0 TB"));
    }

    /// **未知大小是 `--`，不是 `0 B`**：0 字节是"这个文件真的是空的"，
    /// 与"根本没量到"（文件不在）是两件事，写成一样会骗人（视频的 `--:--` 是同一条口径）。
    void unknownSizeIsDashesInsteadOfZero()
    {
        QCOMPARE(fileSizeText(-1), QStringLiteral("--"));
        QCOMPARE(fileSizeText(std::numeric_limits<qint64>::min()), QStringLiteral("--"));
        QVERIFY(fileSizeText(-1) != fileSizeText(0));
    }

    /// 反馈判据：三条路径各一条，且**"文件不在"优先于"没有关联程序"**
    /// （两种都失败时该说"文件找不到了"——让用户去装程序解决不了问题）。
    void openFeedbackTellsTheThreeOutcomesApart()
    {
        QCOMPARE(openFeedbackFor(true, true), AttachmentOpenFeedback::None);
        QCOMPARE(openFeedbackFor(false, true), AttachmentOpenFeedback::FileMissing);
        QCOMPARE(openFeedbackFor(true, false), AttachmentOpenFeedback::NoAssociatedProgram);
        QCOMPARE(openFeedbackFor(false, false), AttachmentOpenFeedback::FileMissing);
    }
};

QTEST_APPLESS_MAIN(AttachmentDisplayTest)

#include "AttachmentDisplayTest.moc"
