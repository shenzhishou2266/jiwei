// 详情编辑会话（`pages/GoalDetailForm.h`）的纯逻辑测试（ADR-0164）。
//
// 详情窗保存时只该交回**用户改过**的字段：这一层不碰控件、不碰 FFI，所以"哪几格算
// 改过"可以脱离对话框直接钉住。位值本身也是核心/FFI 的 ABI 约定，一并在这里对一遍。
#include <QtTest>

#include "pages/GoalDetailForm.h"

using namespace jiwei;

class GoalDetailFormTest : public QObject
{
    Q_OBJECT

private slots:
    /// 五个字段各自比较：没动的位不置、动了的位才置；保存成功后基线跟上。
    void marksOnlyChangedFields()
    {
        GoalDetailValues saved;
        saved.title = QStringLiteral("标题");
        saved.description = QStringLiteral("描述");
        saved.processAnalysis = QStringLiteral("过程");
        saved.resultFeedback = QStringLiteral("结果");
        saved.goalType = 1;
        GoalDetailForm form(saved);

        QCOMPARE(form.dirtyMask(saved), quint32(0));
        QVERIFY(!form.anyDirty(saved));

        GoalDetailValues current = saved;
        current.description = QStringLiteral("新描述");
        QCOMPARE(form.dirtyMask(current), goalFieldBit(GoalField::Description));

        current.title = QStringLiteral("新标题");
        current.goalType = 2;
        QCOMPARE(form.dirtyMask(current),
                 goalFieldBit(GoalField::Title) | goalFieldBit(GoalField::Description)
                     | goalFieldBit(GoalField::GoalType));
        // 过程 / 结果没动，不能顺手带上（否则就是整组覆盖）。
        QCOMPARE(form.dirtyMask(current) & goalFieldBit(GoalField::ProcessAnalysis), quint32(0));
        QCOMPARE(form.dirtyMask(current) & goalFieldBit(GoalField::ResultFeedback), quint32(0));

        form.markSaved(current);
        QCOMPARE(form.dirtyMask(current), quint32(0));
        QVERIFY(form.savedValues() == current);
    }

    /// 详情允许空标题：空 → 空不是脏；空 → 有字只置标题位。
    void allowsAnEmptyTitle()
    {
        GoalDetailValues saved;
        saved.title = QString();
        GoalDetailForm form(saved);
        QCOMPARE(form.dirtyMask(saved), quint32(0));

        GoalDetailValues current = saved;
        current.title = QStringLiteral("补上的标题");
        QCOMPARE(form.dirtyMask(current), goalFieldBit(GoalField::Title));
    }

    /// 掩码位与 FFI 契约一致：五个字段 = 0b11111（与 Rust `fields::ALL` 同值）。
    void fieldBitsMatchTheFfiMask()
    {
        QCOMPARE(goalFieldBit(GoalField::Title), quint32(1u << 0));
        QCOMPARE(goalFieldBit(GoalField::Description), quint32(1u << 1));
        QCOMPARE(goalFieldBit(GoalField::ProcessAnalysis), quint32(1u << 2));
        QCOMPARE(goalFieldBit(GoalField::ResultFeedback), quint32(1u << 3));
        QCOMPARE(goalFieldBit(GoalField::GoalType), quint32(1u << 4));
        QCOMPARE(kAllGoalFields, quint32(0b11111));
    }
};

QTEST_APPLESS_MAIN(GoalDetailFormTest)
#include "GoalDetailFormTest.moc"
