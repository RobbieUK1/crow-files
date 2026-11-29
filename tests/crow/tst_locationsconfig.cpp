// crow-files: locations.toml parsing. A bad file must give a line number and
// never replace the last good settings.

#include "LocationsConfig.h"

#include <QDir>
#include <QTest>

using namespace crow;

class TestLocationsConfig : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void defaultsMatchSpec()
    {
        const auto c = LocationsConfig::defaults();
        QCOMPARE(c.policy(LocationKind::Local).parallelJobs, 8);
        QCOMPARE(c.policy(LocationKind::Nas).parallelJobs, 3);
        QCOMPARE(c.policy(LocationKind::Drive).parallelJobs, 2);
        QCOMPARE(c.policy(LocationKind::Local).maxDecodeBytes, 0);
        QCOMPARE(c.policy(LocationKind::Nas).maxDecodeBytes, 200LL * 1024 * 1024);
        QCOMPARE(c.policy(LocationKind::Drive).maxDecodeBytes, 50LL * 1024 * 1024);
        QCOMPARE(c.policy(LocationKind::Nas).pollMinutes, 5);
        QCOMPARE(c.policy(LocationKind::Drive).pollMinutes, 10);
        QVERIFY(!c.policy(LocationKind::Local).precacheWatched);
        QVERIFY(c.policy(LocationKind::Nas).precacheWatched);
        QVERIFY(c.policy(LocationKind::Drive).precacheWatched);
        QVERIFY(!c.paused);
    }

    void templateParsesToDefaults()
    {
        LocationsConfig c;
        QString error;
        QVERIFY2(LocationsConfig::parse(LocationsConfig::templateText(), &c, &error), qPrintable(error));
        QVERIFY(c.watches.isEmpty());
        QCOMPARE(c.sizes, QList<int>({ 128, 256 }));
        QCOMPARE(c.policy(LocationKind::Drive).parallelJobs, 2);
    }

    void emptyFileIsDefaults()
    {
        LocationsConfig c;
        QString error;
        QVERIFY(LocationsConfig::parse(QByteArray(), &c, &error));
        QCOMPARE(c.policy(LocationKind::Local).parallelJobs, 8);
    }

    void parsesEverything()
    {
        const QByteArray text = R"(
paused = true
sizes = [512, 128, 128]

[policy.drive]
parallel_jobs = 4
max_decode_mb = 10
poll_minutes = 0

[[watch]]
path = "~/GoogleDrive/eBay Photos"

[[watch]]
path = "/mnt/nas/2024"
recursive = false
paused = true
precache = false
low_priority = true
)";
        LocationsConfig c;
        QString error;
        QVERIFY2(LocationsConfig::parse(text, &c, &error), qPrintable(error));
        QVERIFY(c.paused);
        QCOMPARE(c.sizes, QList<int>({ 128, 512 }));
        QCOMPARE(c.policy(LocationKind::Drive).parallelJobs, 4);
        QCOMPARE(c.policy(LocationKind::Drive).maxDecodeBytes, 10LL * 1024 * 1024);
        QCOMPARE(c.policy(LocationKind::Drive).pollMinutes, 0);
        QCOMPARE(c.policy(LocationKind::Drive).precacheWatched, true); // untouched keys keep defaults
        QCOMPARE(c.policy(LocationKind::Nas).parallelJobs, 3);
        QCOMPARE(c.watches.size(), 2);
        QCOMPARE(c.watches[0].path, QDir::homePath() + QStringLiteral("/GoogleDrive/eBay Photos"));
        QVERIFY(c.watches[0].recursive);
        QVERIFY(!c.watches[0].precache.has_value());
        QVERIFY(!c.watches[1].recursive);
        QVERIFY(c.watches[1].paused);
        QCOMPARE(c.watches[1].precache, std::optional<bool>(false));
        QVERIFY(c.watches[1].lowPriority);
    }

    void precacheOverride()
    {
        LocationsConfig c = LocationsConfig::defaults();
        WatchedFolder w;
        w.path = QStringLiteral("/x");
        QVERIFY(!c.crawls(w, LocationKind::Local));
        QVERIFY(c.crawls(w, LocationKind::Drive));
        w.precache = true;
        QVERIFY(c.crawls(w, LocationKind::Local));
        w.paused = true;
        QVERIFY(!c.crawls(w, LocationKind::Local));
    }

    void errors_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<QString>("expected"); // start of the message

        QTest::newRow("syntax") << QByteArray("paused = true\nsizes = [128,\n") << "line ";
        QTest::newRow("wrong type") << QByteArray("\n\npaused = \"yes\"\n") << "line 3: \"paused\" should be true or false";
        QTest::newRow("bad size") << QByteArray("sizes = [100]\n") << "line 1: each size must be";
        QTest::newRow("unknown top") << QByteArray("pasued = true\n") << "line 1: unknown setting \"pasued\"";
        QTest::newRow("unknown policy") << QByteArray("[policy.cloud]\n") << "line 1: unknown setting \"cloud\" in [policy]";
        QTest::newRow("unknown policy key")
            << QByteArray("[policy.nas]\nthreads = 3\n") << "line 2: unknown setting \"threads\" in [policy.nas]";
        QTest::newRow("out of range")
            << QByteArray("[policy.nas]\nparallel_jobs = 0\n") << "line 2: \"parallel_jobs\" must be between 1 and 32";
        QTest::newRow("watch without path") << QByteArray("[[watch]]\nrecursive = true\n") << "line 1: each [[watch]] needs a path";
        QTest::newRow("relative path") << QByteArray("[[watch]]\npath = \"Photos\"\n") << "line 2: path must start with";
        QTest::newRow("watch not array") << QByteArray("[watch]\npath = \"/x\"\n") << "line 1: watched folders are written as";
    }

    void errors()
    {
        QFETCH(QByteArray, text);
        QFETCH(QString, expected);
        LocationsConfig c = LocationsConfig::defaults();
        c.paused = true; // a marker: must survive a failed parse
        QString error;
        QVERIFY(!LocationsConfig::parse(text, &c, &error));
        QVERIFY2(error.startsWith(expected), qPrintable(error));
        QVERIFY(c.paused);
    }
};

QTEST_GUILESS_MAIN(TestLocationsConfig)
#include "tst_locationsconfig.moc"
