// "打开所在目录"的判定（`windows/file_reveal.h`）。
//
// "选中它"那一步要真的拉起资源管理器（`SHOpenFolderAndSelectItems`），不能进单测——那会弹窗。
// 所以这里只钉住**不碰桌面**的那一档：文件与目录都不在 = `NothingFound`（调用方据此说各自那句
// 提示，图片查看窗 / 视频播放窗 / 附件行的文案各不相同）。
//
// 为什么这条口径需要单测：它此前拼的是 explorer 的命令行，路径带空格时整段被 Qt 加上引号，
// explorer 不报错、直接打开"文档"——返回值与日志都正常，只有用户看得见（"打开的是个固定目录"）。
// 现在实现换成 Shell API（没有命令行可拼错），而"三档分错"仍会让用户"点了没反应"或"打开错地方"，
// 所以判定本身照旧钉住。
#include "windows/file_reveal.h"

#include <QDir>
#include <QTemporaryDir>
#include <QtTest>

using namespace jiwei;

class FileRevealTest : public QObject
{
    Q_OBJECT

private slots:
    /// 文件与目录都不在：什么都不做（提示文案留在各自的窗里）。
    /// 用一个**父目录也不存在**的路径——目录还在那一档会真的拉起资源管理器，不能进单测。
    void missingFileAndFolderIsNothingFound()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("missing-dir/gone.mp4"));
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!QDir(QFileInfo(path).absolutePath()).exists());
        QCOMPARE(file_reveal::revealInExplorer(path), file_reveal::RevealOutcome::NothingFound);
    }
};

QTEST_MAIN(FileRevealTest)
#include "FileRevealTest.moc"
