// 探针目录的两向一致检查：代码里的 flag 都在目录里，目录里的 flag 都真的存在。
//
// 为什么值得一条测试：这个仓库有 60 多个探针 flag，而**没有任何地方给出完整清单**——只能翻
// `ProbeRunner::runProbes()` 那个 1200 行的分发函数，或者读 README 里零散的引用。实测
// README 提到 65 个里的 48 个，剩下 17 个（包括当时刚加的 `--debug-session-conflict`）
// 谁也不知道存在。这份目录加上这条测试之后，"有哪些探针"变成一个可回答的问题，
// 而且不会随着时间烂掉。
//
// 扫描方式与 `jiwei-ffi-c` 里那条"导出必须有人用"的闸一样，也踩过同样的坑：**C++ 源码不是
// UTF-8**（含 GBK 中文），`read_to_string` 会静默失败——所以按字节读、拿到 `String::from_utf8_lossy`。
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtTest>

#include "probes/ProbeCatalog.h"

using namespace jiwei::probes;

namespace
{
/// 找仓库根：同时含 `app/` 与 `rust/` 的那一层。
///
/// 从工作目录与 exe 所在目录各往上找一遍（ctest 从构建目录跑、手动跑通常在仓库根）。
/// 找不到就返回空——测试据此 `QSKIP`（打包环境里没有源码树，不该算失败）。
///
/// **不在编译期把源码塞进字符串字面量**：MSVC 的字面量上限是 16380 字符，而
/// `ProbeRunner.cpp` 有 90 多 KB，实测直接 `error C2026: 字符串太大`。
QString repositoryRoot()
{
    QStringList starts;
    starts << QDir::currentPath() << QCoreApplication::applicationDirPath();
    for (const QString &start : starts) {
        QDir dir(start);
        while (true) {
            if (dir.exists(QStringLiteral("app/src/probes/ProbeRunner.cpp"))
                && dir.exists(QStringLiteral("rust"))) {
                return dir.absolutePath();
            }
            if (!dir.cdUp()) {
                break;
            }
        }
    }
    return QString();
}

/// 从源码里扫出所有 `"--flag"` 字面量（flag 由小写字母、数字与连字符组成）。
///
/// 按**字节**读：本仓 C++ 源码不是 UTF-8（含 GBK 中文），`QString` 解码会失败。
QSet<QString> flagsInFile(const QString &path)
{
    QFile file(path);
    QSet<QString> flags;
    if (!file.open(QIODevice::ReadOnly)) {
        return flags;
    }
    const QByteArray bytes = file.readAll();
    int index = 0;
    while (true) {
        index = bytes.indexOf("\"--", index);
        if (index < 0) {
            break;
        }
        const int start = index + 1; // 跳过开头的引号
        int end = start;
        while (end < bytes.size()) {
            const char ch = bytes.at(end);
            const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-';
            if (!ok) {
                break;
            }
            ++end;
        }
        const QByteArray flag = bytes.mid(start, end - start);
        // "--" 本身、以及纯数字尾巴（格式串里的 "-01"）都不算
        if (flag.size() > 2 && flag.at(2) >= 'a' && flag.at(2) <= 'z') {
            flags.insert(QString::fromLatin1(flag));
        }
        index = end;
    }
    return flags;
}
} // namespace

class ProbeCatalogTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_root = repositoryRoot();
        if (m_root.isEmpty()) {
            QSKIP("找不到仓库根（需要含 app/ 与 rust/ 的那一层）——打包环境里没有源码树，跳过");
        }
    }

    void everyFlagInCodeIsCatalogued()
    {
        const QSet<QString> code = flagsInCode();
        QVERIFY2(code.size() > 40, qPrintable(QStringLiteral("只扫到 %1 个 flag，扫描逻辑有问题")
                                                  .arg(code.size())));

        QSet<QString> catalogued;
        for (const ProbeEntry &entry : probeCatalog()) {
            catalogued.insert(entry.flag);
        }

        QStringList missing;
        for (const QString &flag : code) {
            if (!catalogued.contains(flag)) {
                // 少扫一个文件会把真实存在的 flag 报成"多余"；这里顺手把候选里混进来的
                // 非 flag 尾巴（`)`、`"`) 也挡掉
                const int end = flag.indexOf(QRegularExpression(QStringLiteral("[^a-z0-9-]")));
                missing << (end > 0 ? flag.left(end) : flag);
            }
        }
        missing.removeDuplicates();
        missing.sort();
        QVERIFY2(missing.isEmpty(),
                 qPrintable(QStringLiteral("这些 flag 在代码里但不在探针目录里（加进 "
                                           "probes/ProbeCatalog.cpp）：\n%1")
                                .arg(missing.join(QLatin1Char('\n')))));
    }

    void everyCataloguedFlagExistsInCode()
    {
        const QSet<QString> code = flagsInCode();

        QStringList stale;
        for (const ProbeEntry &entry : probeCatalog()) {
            if (!code.contains(entry.flag)) {
                stale << entry.flag;
            }
        }
        stale.sort();
        QVERIFY2(stale.isEmpty(),
                 qPrintable(QStringLiteral("目录里有这些 flag，但代码里已经没有了（从 "
                                           "probes/ProbeCatalog.cpp 删掉）：\n%1")
                                .arg(stale.join(QLatin1Char('\n')))));
    }

    void catalogHasNoDuplicatesAndNoEmptyDescriptions()
    {
        QSet<QString> seen;
        for (const ProbeEntry &entry : probeCatalog()) {
            QVERIFY2(entry.flag.startsWith(QStringLiteral("--")), qPrintable(entry.flag));
            QVERIFY2(!entry.description.trimmed().isEmpty(), qPrintable(entry.flag));
            QVERIFY2(!seen.contains(entry.flag), qPrintable(entry.flag));
            seen.insert(entry.flag);
        }
    }

    void formattedCatalogIsReadable()
    {
        // `--probe-list` 的输出：每个 flag 一行、描述不为空、行数等于目录长度
        const QStringList lines = formatProbeCatalog();
        QCOMPARE(lines.size(), probeCatalog().size());
        for (const QString &line : lines) {
            QVERIFY(line.startsWith(QStringLiteral("--")));
            QVERIFY(line.contains(QStringLiteral("  "))); // 对齐后的分隔
        }
    }

private:
    /// 仓库根（`initTestCase` 里定位；找不到就跳过整条测试）。
    QString m_root;

    /// 扫出代码里所有探针 flag。
    ///
    /// 扫 `app/src/probes/` 下**所有 .cpp**，再补 `main.cpp` / `MainWindow.cpp`：
    /// 每把一个组搬出 `ProbeRunner.cpp`（甚至再拆成按窗口的多个 .cpp），这里不用维护清单，
    /// 新文件自动被扫到。此前是手写数组，每加一个探针文件就要改一次，漏改就会把真实存在的
    /// flag 判成"目录里的陈旧项"（`--autoplay` 就这么被误报过）。
    QSet<QString> flagsInCode() const
    {
        QSet<QString> code;
        QDir probeDir(m_root + QStringLiteral("/app/src/probes"));
        const QFileInfoList files =
            probeDir.entryInfoList({QStringLiteral("*.cpp")}, QDir::Files, QDir::Name);
        for (const QFileInfo &file : files) {
            code += flagsInFile(file.absoluteFilePath());
        }
        code += flagsInFile(m_root + QStringLiteral("/app/src/main.cpp"));
        code += flagsInFile(m_root + QStringLiteral("/app/src/MainWindow.cpp"));
        return code;
    }
};

QTEST_MAIN(ProbeCatalogTest)
#include "ProbeCatalogTest.moc"
