// "扩展名 → 附件类别"这条纯口径的测试（票 05 立起来的模块，规格第 20 条）。
//
// 它守的是**静默**错误：把一个视频判成图片，用户会看到"挑了一个视频，卡片上什么都没有"
// （图片那条路会去解码它、解不出就跳过）；把图片判成视频，会去抽帧、抽不出就回落成图标，
// 于是图片永远显示成图标。两种都不会报错，只能靠断言。
//
// 另外钉住两件事：
//   - **语音挑不出来**：`kindForPath` 永远不返回 kVoice（音频文件是"其它文件"，票 06 那一行）；
//   - 表与判定一致：`imageExtensions()` / `videoExtensions()` 里每一条都必须被认成对应类别
//     （否则"对话框列得出来、却归类错"）。
#include "windows/AttachmentKinds.h"

#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QVector>
#include <QtTest>

using namespace jiwei;
using namespace jiwei::attachment_kinds;

class AttachmentKindsTest : public QObject
{
    Q_OBJECT

private slots:
    void imageExtensionsClassifyAsImage()
    {
        QCOMPARE(kindForPath(QStringLiteral("images/a.png")), AttachmentKind::kImage);
        QCOMPARE(kindForPath(QStringLiteral("images/a.jpg")), AttachmentKind::kImage);
        QCOMPARE(kindForPath(QStringLiteral("images/a.jpeg")), AttachmentKind::kImage);
        QCOMPARE(kindForPath(QStringLiteral("images/a.bmp")), AttachmentKind::kImage);
        QCOMPARE(kindForPath(QStringLiteral("images/a.gif")), AttachmentKind::kImage);
        QVERIFY(isImagePath(QStringLiteral("images/a.png")));

        // 大小写不敏感，反斜杠路径一样认（写出来的就是反斜杠）
        QCOMPARE(kindForPath(QStringLiteral("images/A.PNG")), AttachmentKind::kImage);
        QCOMPARE(kindForPath(QStringLiteral("images\\A.JpEg")), AttachmentKind::kImage);
        // 真实路径里带点、带空格也不影响：只看最后一段的最后一个点
        QCOMPARE(kindForPath(QStringLiteral("D:/我的 图片/2026.10 截图.png")),
                 AttachmentKind::kImage);
    }

    void videoExtensionsClassifyAsVideo()
    {
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/出差.mp4")), AttachmentKind::kVideo);
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/movie.MKV")), AttachmentKind::kVideo);
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/a.mov")), AttachmentKind::kVideo);
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/a.avi")), AttachmentKind::kVideo);
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/a.webm")), AttachmentKind::kVideo);
        QCOMPARE(kindForPath(QStringLiteral("D:/影片/a.m4v")), AttachmentKind::kVideo);
        QVERIFY(!isImagePath(QStringLiteral("D:/影片/a.mp4")));
    }

    /// 认不出的一律"其它文件"——**有答案**（不返回 -1、不返回"未知"），
    /// 因为挂上来的东西必须有呈现（票 06 给它图标 + 文件名 + 大小）。
    void unknownAndExtensionlessAreOther()
    {
        QCOMPARE(kindForPath(QStringLiteral("D:/文档/报告.docx")), AttachmentKind::kOther);
        QCOMPARE(kindForPath(QStringLiteral("D:/导图/学习计划.mm")), AttachmentKind::kOther); // Freeplane
        QCOMPARE(kindForPath(QStringLiteral("D:/表格/账.xlsx")), AttachmentKind::kOther);
        QCOMPARE(kindForPath(QStringLiteral("D:/包/东西.zip")), AttachmentKind::kOther);
        QCOMPARE(kindForPath(QStringLiteral("D:/没有扩展名")), AttachmentKind::kOther);
        QCOMPARE(kindForPath(QString()), AttachmentKind::kOther);
        QCOMPARE(kindForPath(QStringLiteral("a.")), AttachmentKind::kOther);
    }

    /// 类别的**稳定名字**：探针报告与端到端脚本按它断言（`kind=other` 这种），
    /// 所以它也得被钉住——名字写错不会报错，只会让脚本读到一句假话。
    void kindNamesAreStableAndDistinct()
    {
        QCOMPARE(QString::fromLatin1(kindName(AttachmentKind::kImage)), QStringLiteral("image"));
        QCOMPARE(QString::fromLatin1(kindName(AttachmentKind::kVideo)), QStringLiteral("video"));
        QCOMPARE(QString::fromLatin1(kindName(AttachmentKind::kVoice)), QStringLiteral("voice"));
        QCOMPARE(QString::fromLatin1(kindName(AttachmentKind::kOther)), QStringLiteral("other"));

        QSet<QString> names;
        for (int kind : {AttachmentKind::kImage, AttachmentKind::kVideo, AttachmentKind::kVoice,
                         AttachmentKind::kOther}) {
            names.insert(QString::fromLatin1(kindName(kind)));
        }
        QCOMPARE(names.size(), 4);
        // 四类的判定与名字**同一套编号**：名字对得上 `kindForPath` 的答案（不然报告里那一行
        // 说的类别与卡片上画的东西可以互相矛盾）
        QCOMPARE(QString::fromLatin1(kindName(kindForPath(QStringLiteral("a.png")))),
                 QStringLiteral("image"));
        QCOMPARE(QString::fromLatin1(kindName(kindForPath(QStringLiteral("a.mp4")))),
                 QStringLiteral("video"));
        QCOMPARE(QString::fromLatin1(kindName(kindForPath(QStringLiteral("a.docx")))),
                 QStringLiteral("other"));
    }

    /// **点落在目录上时不算扩展名**：`C:/我的.目录/报告` 没有扩展名。
    /// 反过来（把目录名当成扩展名）会让这类文件被当成图片去解码，然后静默消失。
    void dotsInDirectoryNamesAreNotExtensions()
    {
        QCOMPARE(extensionOf(QStringLiteral("C:/我的.目录/报告")), QString());
        QCOMPARE(extensionOf(QStringLiteral("C:/我的.目录/报告.docx")), QStringLiteral(".docx"));
        QCOMPARE(extensionOf(QStringLiteral("C:\\v1.2\\clip.mp4")), QStringLiteral(".mp4"));
        QCOMPARE(extensionOf(QStringLiteral("a.PNG")), QStringLiteral(".png")); // 统一小写
    }

    /// **语音挑不出来**：音频文件挑/拖进来是"其它文件"（规格第 43 行那一格），
    /// 语音只能由应用内录音产生（票 09）。这条钉住的是"别把 mp3 顺手归成语音"——
    /// 归成语音之后卡片会长出一条内联播放条，而它其实是个外部文件。
    void pickedAudioIsOtherAndVoiceIsNeverProduced()
    {
        for (const QString &path : {QStringLiteral("D:/音乐/song.mp3"),
                                    QStringLiteral("recordings/v.m4a"),
                                    QStringLiteral("D:/音乐/a.wav"),
                                    QStringLiteral("D:/音乐/a.aac"),
                                    QStringLiteral("D:/音乐/a.flac")}) {
            QCOMPARE(kindForPath(path), AttachmentKind::kOther);
            QVERIFY2(kindForPath(path) != AttachmentKind::kVoice,
                     qPrintable(QStringLiteral("挑进来的音频不该是语音：%1").arg(path)));
        }

        // 表里也没有音频扩展名（"哪些能挑"与"挑进来算什么"是同一张表）
        for (const QString &extension : imageExtensions() + videoExtensions()) {
            QVERIFY2(!QStringList({QStringLiteral(".mp3"), QStringLiteral(".m4a"),
                                   QStringLiteral(".wav"), QStringLiteral(".aac")})
                          .contains(extension),
                     qPrintable(extension));
        }
    }

    /// 表与判定**必须一致**：列进 `imageExtensions()` 的每一条都要判成图片，
    /// `videoExtensions()` 同理。否则会出现"对话框里挑得到、归类却错"这种半截支持。
    void extensionTablesAndTheJudgementAgree()
    {
        // 先落到具名变量：两个临时量各取一次 begin()/end() 会指着两个不同的副本（UB，实测崩）
        const QStringList images = imageExtensions();
        const QStringList videos = videoExtensions();
        QVERIFY(!images.isEmpty());
        QVERIFY(!videos.isEmpty());
        // 两张表不能重叠（同一个扩展名不能既是图片又是视频）
        QSet<QString> imageSet(images.begin(), images.end());
        for (const QString &extension : videos) {
            QVERIFY2(!imageSet.contains(extension), qPrintable(extension));
        }
        for (const QString &extension : images) {
            QVERIFY2(kindForPath(QStringLiteral("x") + extension) == AttachmentKind::kImage,
                     qPrintable(extension));
            QVERIFY2(extension.startsWith(QLatin1Char('.')), qPrintable(extension));
            QCOMPARE(extension, extension.toLower());
        }
        for (const QString &extension : videos) {
            QVERIFY2(kindForPath(QStringLiteral("x") + extension) == AttachmentKind::kVideo,
                     qPrintable(extension));
            QVERIFY2(extension.startsWith(QLatin1Char('.')), qPrintable(extension));
            QCOMPARE(extension, extension.toLower());
        }
    }

    /// 文件对话框的过滤器由同一份表拼出来（"挑得到"与"认得出"因此不会分家）。
    ///
    /// 第二档（其它文件）里**音频也在**：挑来的音频归"其它文件"，它就该在这一档里找得到——
    /// 只靠"所有文件"去翻，用户不会知道 mp3 其实挂得上（需求第 1 条把挑来的音频算在其它文件里）。
    void dialogFilterListsTheSameExtensions()
    {
        const QString filter = fileDialogFilter();
        for (const QString &extension : imageExtensions() + videoExtensions()
                                           + otherFileExtensions() + pickedAudioExtensions()) {
            QVERIFY2(filter.contains(QLatin1Char('*') + extension), qPrintable(extension));
        }
        QVERIFY(filter.contains(QStringLiteral("其它文件(")));
        QVERIFY(filter.contains(QStringLiteral("所有文件(*.*)")));
    }

    /// **第一档是"全部支持的格式"**（票 07 清单第 3 条："添加附件"一次多选**混合格式**）。
    ///
    /// 只有"图片和视频 / 其它文件"两档时，想一次选"一张图 + 一个 docx"必须切到"所有文件"——
    /// 那时列表里会出现一堆本应用根本挂不上的东西，而"挑得到"这件事就白搭了。
    ///
    /// 期望值**不是把同一串表达式再拼一遍**（那是拿自己给自己背书）：从**其余三档**里把
    /// `*.扩展名` 抓出来求并集，"全部支持的格式"必须恰好等于它。这样"改了表却忘了改第一档"
    /// （或反过来）都会被抓住。
    void firstFilterClassCoversEverySupportedExtensionAtOnce()
    {
        const QStringList sections = fileDialogFilter().split(QStringLiteral(";;"));
        QCOMPARE(sections.size(), 4); // 全部支持的格式 / 图片和视频 / 其它文件 / 所有文件
        QVERIFY2(sections.at(0).startsWith(QStringLiteral("全部支持的格式(")),
                 qPrintable(sections.at(0)));

        const auto globsIn = [](const QString &section) {
            QSet<QString> globs;
            const QRegularExpression pattern(QStringLiteral("\\*(\\.[a-z0-9]+)"));
            QRegularExpressionMatchIterator it = pattern.globalMatch(section);
            while (it.hasNext()) {
                globs.insert(it.next().captured(1));
            }
            return globs;
        };
        QSet<QString> fromOtherSections; // 第 0 档是被测的那一档，期望值只能来自其余几档
        for (int i = 1; i < sections.size(); ++i) {
            fromOtherSections += globsIn(sections.at(i));
        }
        QVERIFY2(fromOtherSections.size() > 20, // 夹具太薄的话这条测试没有意义
                 qPrintable(QString::number(fromOtherSections.size())));
        QCOMPARE(globsIn(sections.at(0)), fromOtherSections);
    }

    // ---- 扩展名 → 图标（票 06 / 规格第 20 条）----

    /// 表里点名的六类各自落对图标。**每一类都要有一条**：漏一类不会报错，
    /// 只会让那一类文件与"认不出来"长得一模一样（用户点开前分不出是 Word 还是压缩包）。
    void fileIconCoversTheSixNamedFamilies()
    {
        QCOMPARE(fileIconForPath(QStringLiteral("D:/文档/报告.docx")), FileIcon::Word);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/文档/报告.doc")), FileIcon::Word);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/表格/账.xlsx")), FileIcon::Excel);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/表格/账.csv")), FileIcon::Excel);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/讲稿/汇报.pptx")), FileIcon::Slide);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/讲稿/汇报.ppt")), FileIcon::Slide);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/文档/说明.pdf")), FileIcon::Pdf);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/文档/笔记.txt")), FileIcon::Text);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/文档/说明.md")), FileIcon::Text);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/包/东西.zip")), FileIcon::Archive);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/包/东西.tar")), FileIcon::Archive);

        // 大小写与反斜杠路径一样认（与类别表同一条扩展名口径）
        QCOMPARE(fileIconForPath(QStringLiteral("D:\\文档\\报告.DOCX")), FileIcon::Word);
        QCOMPARE(fileIconForPath(QStringLiteral("D:\\包\\东西.ZIP")), FileIcon::Archive);
    }

    /// **Freeplane 的 `.mm` 落兜底**（需求第 9 条：专属图标在讨论时明确去掉了）。
    ///
    /// 这条单独钉住是刻意的：它防的是"以后有人顺手给它补一个"——补上之后没有任何测试会红，
    /// 只有这一条会。同一格里还有"认不出的扩展名"与"没有扩展名"，它们与 `.mm` 是同一条判据。
    void freeplaneAndUnknownExtensionsFallBackToTheDefaultIcon()
    {
        QCOMPARE(fileIconForPath(QStringLiteral("D:/导图/学习计划.mm")), FileIcon::Unknown);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/导图/学习计划.MM")), FileIcon::Unknown);
        for (const QString &extension : otherFileExtensions()) {
            QVERIFY2(extension != QStringLiteral(".mm"),
                     "Freeplane 的 .mm 不该进图标表：它走兜底");
        }
        // 认不出的扩展名与没有扩展名的文件：一律兜底（**有答案**，不是"未知错误"）
        QCOMPARE(fileIconForPath(QStringLiteral("D:/库/模型.stl")), FileIcon::Unknown);
        QCOMPARE(fileIconForPath(QStringLiteral("D:/没有扩展名")), FileIcon::Unknown);
        QCOMPARE(fileIconForPath(QString()), FileIcon::Unknown);
        QCOMPARE(fileIconForPath(QStringLiteral("a.")), FileIcon::Unknown);
        // 音频（挑进来是"其它文件"）也没有专属图标：它是兜底
        QCOMPARE(fileIconForPath(QStringLiteral("D:/音乐/song.mp3")), FileIcon::Unknown);
    }

    /// 图标以**主题色角色**表达，且七类两两不同。
    ///
    /// 断言角色而不是颜色：换主题不会让这条测试变红（与统计页"与昨天相比"同一手法）。
    /// 两两不同也是判据的一部分——两个类别共用一个角色，那一行的图标就分不出来了。
    void iconsAreExpressedAsThemeColorRoles()
    {
        const QVector<FileIcon> all = {FileIcon::Word, FileIcon::Excel,  FileIcon::Slide,
                                       FileIcon::Pdf,  FileIcon::Text,   FileIcon::Archive,
                                       FileIcon::Unknown};
        QCOMPARE(iconRoleFor(FileIcon::Word), ThemeColor::StatusBlue);
        QCOMPARE(iconRoleFor(FileIcon::Excel), ThemeColor::StatusGreen);
        QCOMPARE(iconRoleFor(FileIcon::Slide), ThemeColor::StatusOrange);
        QCOMPARE(iconRoleFor(FileIcon::Pdf), ThemeColor::StatusRed);
        QCOMPARE(iconRoleFor(FileIcon::Text), ThemeColor::TextSecondary);
        QCOMPARE(iconRoleFor(FileIcon::Archive), ThemeColor::Purple);
        QCOMPARE(iconRoleFor(FileIcon::Unknown), ThemeColor::TextTertiary);

        QSet<int> roles;
        for (FileIcon icon : all) {
            roles.insert(int(iconRoleFor(icon)));
            QVERIFY2(iconRoleFor(icon) != ThemeColor::None, iconName(icon));
        }
        QCOMPARE(roles.size(), all.size());

        // 角色名与角色本身必须一致（探针报告读的是名字，表改了名字忘改就漏不过去）
        QCOMPARE(QString::fromLatin1(iconRoleName(FileIcon::Word)), QStringLiteral("StatusBlue"));
        QCOMPARE(QString::fromLatin1(iconRoleName(FileIcon::Pdf)), QStringLiteral("StatusRed"));
        QCOMPARE(QString::fromLatin1(iconRoleName(FileIcon::Unknown)),
                 QStringLiteral("TextTertiary"));
    }

    /// 图标表是**一张表**：六个家族各出现一次、扩展名两两不重叠、每一条都落对图标，
    /// 而且表里的角色与名字确实就是判定函数给出的那些（表与判定同一个出处）。
    void fileIconTableIsOneTableWithNoOverlaps()
    {
        const QVector<FileIconFamily> families = fileIconFamilies();
        QCOMPARE(families.size(), 6); // 六个家族；兜底不在表里
        QSet<QString> seen;
        QSet<int> icons;
        int total = 0;
        for (const FileIconFamily &family : families) {
            QVERIFY(!family.extensions.isEmpty());
            QVERIFY2(family.name != nullptr && *family.name != '\0',
                     qPrintable(QString::fromLatin1(iconName(family.icon))));
            // 一类只能出现一次：同一类拆成两行，"角色/名字"就会有两个出处
            QVERIFY2(!icons.contains(int(family.icon)),
                     qPrintable(QString::fromLatin1(iconName(family.icon))));
            icons.insert(int(family.icon));
            QCOMPARE(iconRoleFor(family.icon), family.role);
            QCOMPARE(QString::fromLatin1(iconName(family.icon)),
                     QString::fromLatin1(family.name));
            for (const QString &extension : family.extensions) {
                QVERIFY2(extension.startsWith(QLatin1Char('.')), qPrintable(extension));
                QCOMPARE(extension, extension.toLower());
                QVERIFY2(!seen.contains(extension),
                         qPrintable(QStringLiteral("同一个扩展名出现在两行里：%1").arg(extension)));
                seen.insert(extension);
                QCOMPARE(fileIconForExtension(extension), family.icon);
                ++total;
            }
        }
        // 六个家族把 `FileIcon` 除兜底之外的值用全了（漏一个就是"这一类没有图标"）
        QCOMPARE(icons.size(), 6);

        // `otherFileExtensions()` 就是这张表的并集（文件对话框那一档由它拼出来）
        const QStringList all = otherFileExtensions();
        QCOMPARE(all.size(), total);
        for (const QString &extension : all) {
            QVERIFY2(seen.contains(extension), qPrintable(extension));
        }
        // 类别表与图标表的两档不能撞：图片/视频扩展名不该被图标表收进去
        // （它们走缩略图那一排，不会有"图标 + 文件名"那一行）
        // 先落到具名变量：两个临时量各取一次 begin()/end() 会指着两个不同的副本（UB，实测崩）
        const QStringList images = imageExtensions();
        const QStringList videos = videoExtensions();
        QSet<QString> kinds(images.begin(), images.end());
        for (const QString &extension : videos) {
            QVERIFY(!seen.contains(extension));
            QVERIFY(!kinds.contains(extension));
        }
        for (const QString &extension : images) {
            QVERIFY(!seen.contains(extension));
        }
        // 挑来的音频也不进表（认不出扩展名 → 兜底图标），但它们挑得到（对话框那一档里）
        for (const QString &extension : pickedAudioExtensions()) {
            QVERIFY(!seen.contains(extension));
        }
    }

    /// `fileIconForExtension` 与 `fileIconForPath` 是同一条（路径只多一步取扩展名）。
    void extensionAndPathAgree()
    {
        for (const QString &extension : otherFileExtensions()) {
            QCOMPARE(fileIconForPath(QStringLiteral("D:/某目录/文件") + extension),
                     fileIconForExtension(extension));
        }
    }
};

QTEST_APPLESS_MAIN(AttachmentKindsTest)

#include "AttachmentKindsTest.moc"
