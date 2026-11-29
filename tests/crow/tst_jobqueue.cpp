// crow-files: crow-thumbd queue ordering (spec: "Priority queue").

#include "JobQueue.h"

#include <QTest>

using namespace crow;

class TestJobQueue : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void urgentFirstThenFifo()
    {
        JobQueue q;
        q.push(QStringLiteral("/w1"), LocationKind::Local, Priority::Watched, { 128 });
        q.push(QStringLiteral("/bg"), LocationKind::Local, Priority::Background, { 128 });
        q.push(QStringLiteral("/w2"), LocationKind::Local, Priority::Watched, { 128 });
        q.push(QStringLiteral("/v1"), LocationKind::Local, Priority::Visible, { 256 });
        q.push(QStringLiteral("/f1"), LocationKind::Local, Priority::OpenFolder, { 128 });
        q.push(QStringLiteral("/v2"), LocationKind::Local, Priority::Visible, { 256 });

        QStringList order;
        while (auto job = q.take(LocationKind::Local))
            order << job->path;
        QCOMPARE(order, QStringList({ "/v1", "/v2", "/f1", "/w1", "/w2", "/bg" }));
        QCOMPARE(q.size(), 0);
    }

    void lanesAreSeparatePerLocation()
    {
        JobQueue q;
        q.push(QStringLiteral("/drive/a"), LocationKind::Drive, Priority::Visible, { 128 });
        q.push(QStringLiteral("/local/a"), LocationKind::Local, Priority::Watched, { 128 });
        QCOMPARE(q.take(LocationKind::Local)->path, QStringLiteral("/local/a"));
        QVERIFY(!q.take(LocationKind::Local));
        QVERIFY(!q.take(LocationKind::Nas));
        QCOMPARE(q.take(LocationKind::Drive)->path, QStringLiteral("/drive/a"));
        QCOMPARE(q.count(LocationKind::Drive), 0);
    }

    void pushingAgainMergesAndPromotes()
    {
        JobQueue q;
        QVERIFY(q.push(QStringLiteral("/a"), LocationKind::Local, Priority::Watched, { 256 }));
        q.push(QStringLiteral("/b"), LocationKind::Local, Priority::Visible, { 128 });
        QVERIFY(!q.push(QStringLiteral("/a"), LocationKind::Local, Priority::Visible, { 128 }));
        QCOMPARE(q.size(), 2);
        // Promoted to the back of the Visible line.
        QCOMPARE(q.take(LocationKind::Local)->path, QStringLiteral("/b"));
        const auto a = q.take(LocationKind::Local);
        QCOMPARE(a->path, QStringLiteral("/a"));
        QCOMPARE(a->priority, Priority::Visible);
        QCOMPARE(a->buckets, QList<int>({ 128, 256 }));
    }

    void pushingLessUrgentNeverDemotes()
    {
        JobQueue q;
        q.push(QStringLiteral("/a"), LocationKind::Local, Priority::Visible, { 128 });
        q.push(QStringLiteral("/a"), LocationKind::Local, Priority::Background, { 512 });
        QCOMPARE(*q.priorityOf(QStringLiteral("/a")), Priority::Visible);
        QCOMPARE(q.take(LocationKind::Local)->buckets, QList<int>({ 128, 512 }));
    }

    void takeRespectsWorst()
    {
        JobQueue q;
        q.push(QStringLiteral("/w"), LocationKind::Nas, Priority::Watched, { 128 });
        QVERIFY(!q.take(LocationKind::Nas, Priority::OpenFolder)); // paused: background work waits
        QCOMPARE(q.size(), 1);
        QVERIFY(q.take(LocationKind::Nas, Priority::Watched));
    }

    void demoteAndRemove()
    {
        JobQueue q;
        q.push(QStringLiteral("/d/a"), LocationKind::Local, Priority::Visible, { 128 });
        q.push(QStringLiteral("/d/b"), LocationKind::Local, Priority::Visible, { 128 });
        q.push(QStringLiteral("/d/sub/c"), LocationKind::Local, Priority::Watched, { 128 });
        q.push(QStringLiteral("/dd/x"), LocationKind::Local, Priority::Watched, { 128 });

        q.demote(QStringLiteral("/d/a"), Priority::Watched);
        QCOMPARE(*q.priorityOf(QStringLiteral("/d/a")), Priority::Watched);
        q.demote(QStringLiteral("/d/sub/c"), Priority::Visible); // demote never raises
        QCOMPARE(*q.priorityOf(QStringLiteral("/d/sub/c")), Priority::Watched);

        QStringList direct = q.pathsIn(QStringLiteral("/d"));
        direct.sort();
        QCOMPARE(direct, QStringList({ "/d/a", "/d/b" }));

        QCOMPARE(q.count(Priority::Visible), 1);
        QCOMPARE(q.count(Priority::Watched), 3);

        QCOMPARE(q.removeUnder(QStringLiteral("/d")), 3); // not /dd/x
        QCOMPARE(q.size(), 1);
        QVERIFY(q.contains(QStringLiteral("/dd/x")));
        QVERIFY(q.remove(QStringLiteral("/dd/x")));
        QVERIFY(!q.remove(QStringLiteral("/dd/x")));
    }

    void largeQueueStaysOrdered()
    {
        JobQueue q;
        for (int i = 0; i < 50000; ++i)
            q.push(QStringLiteral("/big/%1").arg(i), LocationKind::Drive, Priority::Watched, { 128 });
        q.push(QStringLiteral("/big/urgent"), LocationKind::Drive, Priority::Visible, { 128 });
        QCOMPARE(q.take(LocationKind::Drive)->path, QStringLiteral("/big/urgent"));
        QCOMPARE(q.take(LocationKind::Drive)->path, QStringLiteral("/big/0"));
        QCOMPARE(q.size(), 49999);
    }
};

QTEST_GUILESS_MAIN(TestJobQueue)
#include "tst_jobqueue.moc"
