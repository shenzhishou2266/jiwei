// 设置页表单模型的单测：只测「哪一格脏 / 只交哪几格 / 外部修订覆盖谁 / 失败回退」，
// 不碰 QWidget、不碰 settings.json。写盘语义由 SettingsTest 覆盖。
#include <QtTest>

#include "data/SettingsForm.h"

using namespace jiwei;

class SettingsFormTest : public QObject
{
    Q_OBJECT

private:
    static SettingsFormSnapshot snapshot(quint64 revision, int work, int brk)
    {
        SettingsFormSnapshot result;
        result.revision = revision;
        result.values.workMinutes = work;
        result.values.breakMinutes = brk;
        result.values.longBreakMinutes = 15;
        result.values.sessionsBeforeLongBreak = 4;
        result.values.notificationVolume = 80;
        result.values.notificationPreset = QStringLiteral("音效一");
        result.values.whiteNoiseStates = QStringLiteral("雨声,false,50");
        result.values.dataStoragePath = QStringLiteral("D:/data");
        return result;
    }

private slots:
    void initialLoadIsClean()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        QCOMPARE(form.revision(), quint64(1));
        QCOMPARE(form.values().workMinutes, 25);
        QCOMPARE(form.dirtyMask(), quint32(0));
    }

    void settingAValueDirtyOnlyThatField()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));

        form.setInt(SettingsField::BreakMinutes, 8);
        QVERIFY(form.isDirty(SettingsField::BreakMinutes));
        QVERIFY(!form.isDirty(SettingsField::WorkMinutes));
        QCOMPARE(form.dirtyMask(SettingsGroup::Durations),
                 SettingsForm::fieldBit(SettingsField::BreakMinutes));

        // 改回已保存值：本来就不脏的字段不该被弄脏。
        form.setInt(SettingsField::BreakMinutes, 5);
        QVERIFY(!form.isDirty(SettingsField::BreakMinutes));
    }

    void commitWritesOnlyDirtyFields()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        form.setInt(SettingsField::WorkMinutes, 30);
        form.setInt(SettingsField::BreakMinutes, 7);

        quint32 seen = 0;
        SettingsFormValues written;
        const auto result = form.commit(
            SettingsGroup::Durations,
            [&](const SettingsFormValues &values, quint32 mask) {
                seen = mask;
                written = values;
                return true;
            });
        QCOMPARE(result, SettingsForm::CommitResult::Saved);
        QCOMPARE(seen, SettingsForm::fieldBit(SettingsField::WorkMinutes)
                           | SettingsForm::fieldBit(SettingsField::BreakMinutes));
        QCOMPARE(written.workMinutes, 30);
        QCOMPARE(written.breakMinutes, 7);
        QCOMPARE(form.dirtyMask(), quint32(0));
        QCOMPARE(form.savedValues().workMinutes, 30);
        QCOMPARE(form.savedValues().breakMinutes, 7);
    }

    void commitWithoutDirtyFieldsDoesNotCallWriter()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        bool called = false;
        const auto result = form.commit(SettingsGroup::Durations,
                                        [&](const SettingsFormValues &, quint32) {
                                            called = true;
                                            return true;
                                        });
        QCOMPARE(result, SettingsForm::CommitResult::NoChanges);
        QVERIFY(!called);
    }

    void applyRevisionOverwritesCleanFieldsOnly()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        form.setInt(SettingsField::BreakMinutes, 8); // 用户正在改休息

        // 另一个实例把专注改成 30、休息也改成了 9。
        SettingsFormSnapshot next = snapshot(2, 30, 9);
        QVERIFY(form.applyRevision(next));
        QCOMPARE(form.values().workMinutes, 30);  // 干净字段跟上了外部改动
        QCOMPARE(form.values().breakMinutes, 8);  // 脏字段保留用户的值
        QCOMPARE(form.savedValues().workMinutes, 30);
        QCOMPARE(form.savedValues().breakMinutes, 9);
        QVERIFY(form.isDirty(SettingsField::BreakMinutes));
    }

    void failedCommitRevertsDisplayAndKeepsDirty()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        form.setInt(SettingsField::BreakMinutes, 8);

        const auto result = form.commit(SettingsGroup::Durations,
                                        [](const SettingsFormValues &, quint32) { return false; });
        QCOMPARE(result, SettingsForm::CommitResult::Failed);
        // 显示值回到已保存值（不再停在"看起来保存了"的新值上）……
        QCOMPARE(form.values().breakMinutes, 5);
        // ……但脏标记保留：下一次重试/修订更新仍知道这格没落盘。
        QVERIFY(form.isDirty(SettingsField::BreakMinutes));

        // 失败后外部修订到达：脏字段仍不覆盖（显示停在已保存值，等用户再处理）。
        QVERIFY(form.applyRevision(snapshot(2, 30, 9)));
        QCOMPARE(form.values().workMinutes, 30);
        QCOMPARE(form.values().breakMinutes, 5);
        QCOMPARE(form.savedValues().breakMinutes, 9);
        QVERIFY(form.isDirty(SettingsField::BreakMinutes));
    }

    void draftIsNotDirtyUntilCommitted()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        form.setDraftText(SettingsField::DataStoragePath, QStringLiteral("D:/half-typed"));
        QVERIFY(form.isEditing(SettingsField::DataStoragePath));
        QVERIFY(!form.isDirty(SettingsField::DataStoragePath));

        // 编辑中的值也不该被外部修订覆盖。
        QVERIFY(form.applyRevision(snapshot(2, 25, 5)));
        QCOMPARE(form.values().dataStoragePath, QStringLiteral("D:/half-typed"));

        form.commitDraft(SettingsField::DataStoragePath);
        QVERIFY(!form.isEditing(SettingsField::DataStoragePath));
        QVERIFY(form.isDirty(SettingsField::DataStoragePath));
    }

    void revertingAFieldDropsDraftAndDirty()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        form.setDraftText(SettingsField::DataStoragePath, QStringLiteral("D:/bad"));
        form.commitDraft(SettingsField::DataStoragePath);
        QVERIFY(form.isDirty(SettingsField::DataStoragePath));

        form.revertField(SettingsField::DataStoragePath);
        QCOMPARE(form.values().dataStoragePath, QStringLiteral("D:/data"));
        QVERIFY(!form.isDirty(SettingsField::DataStoragePath));
        QVERIFY(!form.isEditing(SettingsField::DataStoragePath));
    }

    void sameRevisionIsANoOp()
    {
        SettingsForm form;
        form.reset(snapshot(1, 25, 5));
        SettingsFormSnapshot same = snapshot(1, 99, 99);
        QVERIFY(!form.applyRevision(same));
        QCOMPARE(form.values().workMinutes, 25);
    }
};

QTEST_MAIN(SettingsFormTest)
#include "SettingsFormTest.moc"
