// 主题登记表"只进不出"（架构审查候选 04）。
//
// 旧实现是 `QVector<ThemeRefresher>`：`onThemeChanged` 线性扫描同一个 owner，控件销毁后
// 条目要等到下一次 `Theme::apply()` 才被 `removeIf` 清掉；行池滚过大量带附件行时，登记表
// 随"建过多少控件"增长。标题栏窗口表（`s_themeWindows`）更彻底：`unregisterThemeWindow`
// 生产里没有调用点，关掉的窗口一直留在表里。
//
// 这一条钉住新契约：
//   - 登记 N 个 owner、销毁一半 → 表大小当场减半（接 QObject::destroyed，不等换主题）；
//   - 换主题只调用存活回调，已销毁的 owner 一次都不碰；
//   - 同一 owner 重复登记仍是"覆盖"（与旧语义一致）；
//   - 回调里再登记不会被本轮遍历到（快照），也不会把遍历搞坏；
//   - 回调里销毁自己 / 别的 owner 不会在销毁之后再碰它。
//
// 全部判据都是"调用了几次 / 表里有几条"，不用墙钟。
#include "theme/Theme.h"

#include <QObject>
#include <QWidget>
#include <QtTest>

#include <memory>
#include <vector>

using namespace jiwei;

class ThemeRefresherRegistryTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_originalDark = Theme::isDark();
        Theme::apply(false);
    }

    void cleanupTestCase() { Theme::apply(m_originalDark); }

    // 登记 N 个 → 销毁一半 → 表当场回到一半；换主题只调用存活的那一半。
    void destroyingHalfTheOwnersShrinksTheTableImmediately()
    {
        const int baseline = Theme::debugRefresherCount();
        constexpr int kOwners = 32;
        std::vector<std::unique_ptr<QObject>> owners;
        owners.reserve(kOwners);
        QVector<int> hits(kOwners, 0);

        for (int i = 0; i < kOwners; ++i) {
            owners.push_back(std::make_unique<QObject>());
            Theme::onThemeChanged(owners.back().get(), [&hits, i]() { ++hits[i]; });
        }
        QCOMPARE(Theme::debugRefresherCount(), baseline + kOwners);

        // destroyed 是同步信号：delete 返回时条目已经移除，不需要转事件循环。
        for (int i = 0; i < kOwners / 2; ++i) {
            owners[i].reset();
        }
        QCOMPARE(Theme::debugRefresherCount(), baseline + kOwners / 2);

        Theme::apply(true);
        for (int i = 0; i < kOwners; ++i) {
            const int expected = i < kOwners / 2 ? 0 : 1;
            QCOMPARE(hits.at(i), expected);
        }
        // 换主题本身不该让表变大或变小（存活的那一半还在）
        QCOMPARE(Theme::debugRefresherCount(), baseline + kOwners / 2);

        owners.clear();
        QCOMPARE(Theme::debugRefresherCount(), baseline);
    }

    // 同一 owner 重复登记：仍是覆盖，不是追加。
    void registeringTheSameOwnerAgainReplacesTheCallback()
    {
        const int baseline = Theme::debugRefresherCount();
        QObject owner;
        int first = 0;
        int second = 0;

        Theme::onThemeChanged(&owner, [&first]() { ++first; });
        Theme::onThemeChanged(&owner, [&second]() { ++second; });
        QCOMPARE(Theme::debugRefresherCount(), baseline + 1);

        Theme::apply(true);
        QCOMPARE(first, 0);
        QCOMPARE(second, 1);
    }

    // 回调里再登记一个 owner：本轮不调用它（快照之外），下一轮才轮到；遍历不失效。
    void ownerRegisteredFromInsideACallbackWaitsForTheNextRound()
    {
        const int baseline = Theme::debugRefresherCount();
        {
            QObject first;
            QObject registeredLater;
            int firstHits = 0;
            int laterHits = 0;

            Theme::onThemeChanged(&first, [&]() {
                ++firstHits;
                Theme::onThemeChanged(&registeredLater, [&laterHits]() { ++laterHits; });
            });

            Theme::apply(true);
            QCOMPARE(firstHits, 1);
            QCOMPARE(laterHits, 0); // 本轮快照里没有它
            QCOMPARE(Theme::debugRefresherCount(), baseline + 2);

            Theme::apply(false);
            QCOMPARE(firstHits, 2);
            QCOMPARE(laterHits, 1); // 下一轮才调用
        }
        QCOMPARE(Theme::debugRefresherCount(), baseline);
    }

    // 回调里销毁自己：登记表当场清掉，换主题的遍历不能在销毁之后再去碰它。
    void anOwnerCanBeDestroyedFromInsideItsOwnCallback()
    {
        const int baseline = Theme::debugRefresherCount();
        QObject *owner = new QObject;
        int hits = 0;
        Theme::onThemeChanged(owner, [&hits, &owner]() {
            ++hits;
            delete owner;
            owner = nullptr;
        });
        QCOMPARE(Theme::debugRefresherCount(), baseline + 1);

        Theme::apply(true);
        QCOMPARE(hits, 1);
        QCOMPARE(owner, nullptr);
        QCOMPARE(Theme::debugRefresherCount(), baseline);
    }

    // 标题栏窗口表：register 幂等、unregister 仍有效、窗口销毁即出表。
    void themeWindowsLeaveTheRegistryWhenDestroyed()
    {
        const int baseline = Theme::debugThemeWindowCount();
        {
            QWidget first;
            QWidget second;
            QWidget third;

            Theme::registerThemeWindow(&first);
            Theme::registerThemeWindow(&second);
            Theme::registerThemeWindow(&third);
            Theme::registerThemeWindow(&second); // 重复登记不追加
            QCOMPARE(Theme::debugThemeWindowCount(), baseline + 3);

            Theme::unregisterThemeWindow(&third);
            QCOMPARE(Theme::debugThemeWindowCount(), baseline + 2);
        }
        QCOMPARE(Theme::debugThemeWindowCount(), baseline);
    }

private:
    bool m_originalDark = false;
};

QTEST_MAIN(ThemeRefresherRegistryTest)
#include "ThemeRefresherRegistryTest.moc"
