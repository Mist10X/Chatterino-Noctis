// SPDX-FileCopyrightText: 2025 Contributors to Chatterino <https://chatterino.com>
//
// SPDX-License-Identifier: MIT

#include "providers/homies/HomiesBadges.hpp"

#include "providers/BadgeCacheWork.hpp"
#include <QCoreApplication>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>
#include <QThread>

#include "common/Aliases.hpp"
#include "common/Literals.hpp"
#include "Test.hpp"

#include <QString>

using namespace chatterino;
using namespace literals;

TEST(HomiesBadges, EmptyAndUnknownUsersHaveNoBadges)
{
    HomiesBadges badges;
    for (const QString &user : {QString(), u"nonexistent"_s, u"123456"_s})
    {
        for (const auto &badge : badges.getBadges(user))
        {
            EXPECT_FALSE(badge);
        }
    }
}

TEST(BadgeCacheWork, ParsesOffThreadAndCommitsOnlyAcceptedPayloads)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath(u"list"_s);
    QThread *const gui = QThread::currentThread();
    int accepted = 0;
    int parses = 0;
    bool workerOnly = true;
    bool ok = false;
    bool updated = false;
    {
        QObject owner;
        BadgeCacheWork work;
        const auto run = [&](std::optional<QByteArray> bytes) {
            QEventLoop loop;
            bool finished = false;
            QTimer::singleShot(5000, &loop, &QEventLoop::quit);
            work.prepare<int>(&owner, path, 4, std::move(bytes),
                [&](const QByteArray &raw, int &value) {
                    workerOnly &= QThread::currentThread() != gui;
                    ++parses;
                    value = raw.toInt();
                    return value > 0;
                }, [&](int value) {
                    EXPECT_EQ(QThread::currentThread(), gui);
                    if (value <= accepted)
                        return false;
                    accepted = value;
                    return true;
                }, [&](bool success, bool changed) {
                    ok = success;
                    updated = changed;
                    finished = true;
                    loop.quit();
                });
            loop.exec();
            return finished;
        };
        ASSERT_TRUE(run(std::nullopt));
        EXPECT_FALSE(ok);
        ASSERT_TRUE(run(QByteArray("12345")));
        EXPECT_FALSE(ok);
        EXPECT_EQ(parses, 0);
        ASSERT_TRUE(run(QByteArray("12")));
        EXPECT_TRUE(ok && updated);
        ASSERT_TRUE(run(std::nullopt));  // queued read follows the atomic write
        EXPECT_TRUE(ok && !updated);
        ASSERT_TRUE(run(QByteArray("12")));
        EXPECT_TRUE(ok && !updated);
        EXPECT_EQ(parses, 1);
        ASSERT_TRUE(run(QByteArray("bad")));
        EXPECT_FALSE(ok);
        ASSERT_TRUE(run(QByteArray("10")));
        EXPECT_FALSE(ok);
        EXPECT_TRUE(workerOnly);
        EXPECT_EQ(accepted, 12);
    }
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.readAll(), QByteArray("12"));
}

TEST(BadgeCacheWork, DroppedReceiverDoesNotApplyOrWrite)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath(u"cache"_s);
    bool called = false;
    {
        BadgeCacheWork work;
        QObject owner;
        work.prepare<int>(&owner, path, 8, QByteArray("1"),
            [](const QByteArray &, int &) { return true; },
            [&](int) { called = true; return true; },
            [&](bool, bool) { called = true; });
    }
    QCoreApplication::processEvents();
    EXPECT_FALSE(called);
    EXPECT_FALSE(QFile::exists(path));
}
