// 闹钟写失败的类别（ADR-0138）：核心中文原文 → 类别的唯一适配点。
//
// 页面只按 kind 分支；这里把已知的每一档都钉住，并确认未知文本兜底成 SaveFailed
//（而不是悄悄当成“校验失败”留在对话框里）。
#include "data/AlarmErrors.h"

#include <QtTest>

using namespace jiwei;

class AlarmErrorsTest : public QObject
{
    Q_OBJECT

private slots:
    void pageNameAndFieldValidation()
    {
        QVERIFY(alarmErrorKind(QStringLiteral("页名不能为空")) == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("页名最多 16 个字"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("已经有同名页「日常」"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("这是最后一页，不能删除。"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("时间格式应为 HH:mm: 7:00"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("未知音效: 无"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("文本最多 24 个字"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("应响日不合法: 2026-13-40"))
                == AlarmErrorKind::Validation);
        QVERIFY(alarmErrorKind(QStringLiteral("应响时分不合法: 25:00"))
                == AlarmErrorKind::Validation);
    }

    void capacityIsNotAFieldError()
    {
        QVERIFY(alarmErrorKind(QStringLiteral("最多 8 个闹钟页"))
                == AlarmErrorKind::Capacity);
        QVERIFY(alarmErrorKind(QStringLiteral("每页最多 20 条"))
                == AlarmErrorKind::Capacity);
    }

    void missingIdsAreNotFound()
    {
        QVERIFY(alarmErrorKind(QStringLiteral("闹钟页不存在: page-9"))
                == AlarmErrorKind::NotFound);
        QVERIFY(alarmErrorKind(QStringLiteral("闹钟不存在: alarm-9"))
                == AlarmErrorKind::NotFound);
    }

    void ioAndUnknownFallBackToSaveFailed()
    {
        QVERIFY(alarmErrorKind(QStringLiteral("写入 \"D:/x/alarms.json\" 失败: 拒绝访问。"))
                == AlarmErrorKind::SaveFailed);
        QVERIFY(alarmErrorKind(QString()) == AlarmErrorKind::SaveFailed);
        QVERIFY(alarmErrorKind(QStringLiteral("some future core wording"))
                == AlarmErrorKind::SaveFailed);
    }
};

QTEST_APPLESS_MAIN(AlarmErrorsTest)
#include "AlarmErrorsTest.moc"
