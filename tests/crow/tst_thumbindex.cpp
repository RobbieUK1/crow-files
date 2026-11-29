// crow-files: the SQLite index's bookkeeping (spec: "Cache").

#include "Index.h"

#include <QTemporaryDir>
#include <QTest>

using namespace crow;

class TestThumbIndex : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString db() const { return m_dir.filePath(QStringLiteral("index.sqlite")); }

private Q_SLOTS:
    void init() { QFile::remove(db()); }

    void unknownFilesNeedWork()
    {
        Index index(db());
        QVERIFY2(index.isOpen(), qPrintable(index.errorString()));
        QVERIFY(index.needsWork(QStringLiteral("/a.jpg"), 1000, 10, { 128 }, 0));
    }

    void doneCoversItsSizesOnly()
    {
        Index index(db());
        index.recordDone(QStringLiteral("/a.jpg"), 1000, 10, { 128 });
        QVERIFY(!index.needsWork(QStringLiteral("/a.jpg"), 1000, 10, { 128 }, 0));
        QVERIFY(index.needsWork(QStringLiteral("/a.jpg"), 1000, 10, { 128, 256 }, 0));
        // Sizes accumulate for the same version.
        index.recordDone(QStringLiteral("/a.jpg"), 1000, 10, { 256 });
        QVERIFY(!index.needsWork(QStringLiteral("/a.jpg"), 1000, 10, { 128, 256 }, 0));
        // A changed file starts over.
        QVERIFY(index.needsWork(QStringLiteral("/a.jpg"), 2000, 10, { 128 }, 0));
        QVERIFY(index.needsWork(QStringLiteral("/a.jpg"), 1000, 11, { 128 }, 0));
        index.recordDone(QStringLiteral("/a.jpg"), 2000, 10, { 512 });
        QVERIFY(index.needsWork(QStringLiteral("/a.jpg"), 2000, 10, { 128 }, 0));
    }

    void permanentFailuresWaitForAChange()
    {
        Index index(db());
        index.recordFailure(QStringLiteral("/bad.jpg"), 1000, 10, true, QStringLiteral("could not decode"), 100);
        QVERIFY(!index.needsWork(QStringLiteral("/bad.jpg"), 1000, 10, { 128 }, 1'000'000'000));
        QVERIFY(index.needsWork(QStringLiteral("/bad.jpg"), 1001, 10, { 128 }, 100));
        QCOMPARE(index.count(Index::State::Failed), 1);
    }

    void errorsBackOff()
    {
        QCOMPARE(Index::backoffSeconds(1), 60);
        QCOMPARE(Index::backoffSeconds(2), 120);
        QCOMPARE(Index::backoffSeconds(3), 240);
        QCOMPARE(Index::backoffSeconds(50), 24 * 60 * 60);

        Index index(db());
        const QString f = QStringLiteral("/nas/a.jpg");
        index.recordFailure(f, 1000, 10, false, QStringLiteral("EIO"), 100);
        QVERIFY(!index.needsWork(f, 1000, 10, { 128 }, 159));
        QVERIFY(index.needsWork(f, 1000, 10, { 128 }, 160));
        index.recordFailure(f, 1000, 10, false, QStringLiteral("EIO"), 160);
        QVERIFY(!index.needsWork(f, 1000, 10, { 128 }, 279));
        QVERIFY(index.needsWork(f, 1000, 10, { 128 }, 280));
        // Success clears it.
        index.recordDone(f, 1000, 10, { 128 });
        QCOMPARE(index.count(Index::State::Error), 0);
    }

    void skippedUntilLimitsChange()
    {
        Index index(db());
        index.recordSkipped(QStringLiteral("/huge.tif"), 1000, 10, QStringLiteral("too big"));
        QVERIFY(!index.needsWork(QStringLiteral("/huge.tif"), 1000, 10, { 128 }, 0));
        index.clearSkipped();
        QVERIFY(index.needsWork(QStringLiteral("/huge.tif"), 1000, 10, { 128 }, 0));
    }

    void scansAndPersistence()
    {
        {
            Index index(db());
            QCOMPARE(index.lastScan(QStringLiteral("/w")), 0);
            index.recordScan(QStringLiteral("/w"), 12345, 60, QString());
            index.recordDone(QStringLiteral("/w/a.jpg"), 1, 1, { 128 });
        } // destructor flushes
        Index again(db());
        QCOMPARE(again.lastScan(QStringLiteral("/w")), 12345);
        QCOMPARE(again.scannedFiles(QStringLiteral("/w")), 60);
        QVERIFY(!again.needsWork(QStringLiteral("/w/a.jpg"), 1, 1, { 128 }, 0));
        again.forget(QStringLiteral("/w/a.jpg"));
        QVERIFY(again.needsWork(QStringLiteral("/w/a.jpg"), 1, 1, { 128 }, 0));
    }

    void badLocationDoesNotCrash()
    {
        Index index(QStringLiteral("/proc/no/such/place/index.sqlite"));
        QVERIFY(!index.isOpen());
        QVERIFY(index.needsWork(QStringLiteral("/a"), 1, 1, { 128 }, 0));
        index.recordDone(QStringLiteral("/a"), 1, 1, { 128 });
        index.flush();
    }
};

QTEST_GUILESS_MAIN(TestThumbIndex)
#include "tst_thumbindex.moc"
