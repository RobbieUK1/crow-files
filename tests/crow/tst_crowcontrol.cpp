// crow-files: Preferences → Crow Files' changes to locations.toml (phase 6
// step 1). Each change touches only its own lines, keeps the owner's
// comments, and never writes a file crow-thumbd would reject.

#include "CrowControl.h"
#include "LocationsConfig.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using crow::CrowControl;
using crow::LocationsConfig;

class TestCrowControl : public QObject
{
    Q_OBJECT

private:
    static LocationsConfig parsed(const QByteArray &text)
    {
        LocationsConfig c;
        QString error;
        if (!LocationsConfig::parse(text, &c, &error))
            qWarning() << error;
        return c;
    }

    const QByteArray owners = "# my notes\n"
                              "paused = false\n"
                              "sizes = [128, 256]\n"
                              "\n"
                              "# eBay photos (added by hand)\n"
                              "[[watch]]\n"
                              "path = \"~/Drive/Ebay\"   # the big one\n"
                              "\n"
                              "[[watch]]\n"
                              "path = \"/srv/photos\"\n"
                              "recursive = false\n"
                              "\n"
                              "[policy.drive]\n"
                              "parallel_jobs = 2\n";

private Q_SLOTS:
    void versionAndBuild()
    {
        // Crow Files' own number (MAJOR.PHASE), not omanta's; the build is
        // "build N · commit" when built from the git tree.
        QVERIFY(QRegularExpression(QStringLiteral("^\\d+\\.\\d+$")).match(CrowControl::version()).hasMatch());
        QVERIFY(CrowControl::version() != QLatin1String("0.1.33"));
        const QString build = CrowControl::build();
        QVERIFY2(build.isEmpty() || QRegularExpression(QStringLiteral("^build \\d+( · [0-9a-f]+)?$")).match(build).hasMatch(), qPrintable(build));
    }

    void addKeepsEverythingElse()
    {
        QByteArray text = owners;
        QString error;
        QVERIFY(CrowControl::addWatchText(text, QDir::homePath() + QStringLiteral("/Pictures/New"), &error));
        QVERIFY(text.startsWith(owners.left(owners.size() - 1)));
        QVERIFY(text.contains("path = \"~/Pictures/New\""));
        const LocationsConfig c = parsed(text);
        QCOMPARE(c.watches.size(), 3);
        QCOMPARE(c.watches.at(2).path, QDir::homePath() + QStringLiteral("/Pictures/New"));
        QCOMPARE(c.policy(crow::LocationKind::Drive).parallelJobs, 2); // the [policy] stayed its own
    }

    void addRefusesDuplicatesAndRelativePaths()
    {
        QByteArray text = owners;
        QString error;
        QVERIFY(!CrowControl::addWatchText(text, QStringLiteral("~/Drive/Ebay"), &error));
        QVERIFY(error.contains(QStringLiteral("already watched")));
        QVERIFY(!CrowControl::addWatchText(text, QStringLiteral("Pictures"), &error));
        QVERIFY(!CrowControl::addWatchText(text, QStringLiteral("~/a \"quoted\" name"), &error) || parsed(text).watches.size() == 3);
        QCOMPARE(text.left(owners.size()), owners);
    }

    void removeTakesOnlyItsBlock()
    {
        QByteArray text = owners;
        QString error;
        QVERIFY(CrowControl::removeWatchText(text, QStringLiteral("~/Drive/Ebay"), &error));
        QVERIFY(!text.contains("Ebay"));
        QVERIFY(text.contains("# my notes"));
        QVERIFY(text.contains("# eBay photos (added by hand)")); // a comment above isn't the block's
        const LocationsConfig c = parsed(text);
        QCOMPARE(c.watches.size(), 1);
        QCOMPARE(c.watches.at(0).path, QStringLiteral("/srv/photos"));
        QCOMPARE(c.watches.at(0).recursive, false);
        QVERIFY(!CrowControl::removeWatchText(text, QStringLiteral("~/Drive/Ebay"), &error));
    }

    void pausingOneFolder()
    {
        QByteArray text = owners;
        QString error;
        QVERIFY(CrowControl::setWatchPausedText(text, QDir::homePath() + QStringLiteral("/Drive/Ebay"), true, &error));
        LocationsConfig c = parsed(text);
        QCOMPARE(c.watches.at(0).paused, true);
        QCOMPARE(c.watches.at(1).paused, false);
        QVERIFY(text.contains("# the big one"));
        QVERIFY(CrowControl::setWatchPausedText(text, QStringLiteral("~/Drive/Ebay"), false, &error));
        QCOMPARE(text.count("paused = "), 2); // the same line, changed back
        QCOMPARE(parsed(text).watches.at(0).paused, false);
    }

    void pausingEverything()
    {
        QByteArray text = owners;
        QString error;
        QVERIFY(CrowControl::setPausedText(text, true, &error));
        QCOMPARE(parsed(text).paused, true);
        QCOMPARE(text.count("paused = "), 1);
        // A file with no top-level line yet: it goes before the first table.
        QByteArray bare = "[[watch]]\npath = \"/a\"\n";
        QVERIFY(CrowControl::setPausedText(bare, true, &error));
        QCOMPARE(parsed(bare).paused, true);
        QCOMPARE(parsed(bare).watches.at(0).paused, false);
    }

    void theObjectWritesTheFile()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("crow-files/locations.toml"));
        CrowControl control(path);
        QSignalSpy changed(&control, &CrowControl::statusChanged);
        // No file yet: it starts from the commented template.
        QCOMPARE(control.addWatch(dir.filePath(QStringLiteral("pics"))), QString());
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray text = f.readAll();
        QVERIFY(text.contains("# Crow Files: background thumbnails"));
        QCOMPARE(control.watches().size(), 1);
        QCOMPARE(control.watches().at(0).toMap().value(QStringLiteral("path")).toString(), dir.filePath(QStringLiteral("pics")));
        QVERIFY(changed.count() >= 1);
        QVERIFY(!control.removeWatch(QStringLiteral("/not/there")).isEmpty());
        QVERIFY(!control.problem().isEmpty());
        QCOMPARE(control.removeWatch(dir.filePath(QStringLiteral("pics"))), QString());
        QVERIFY(control.problem().isEmpty());
        QCOMPARE(control.watches().size(), 0);
    }

    void serviceNumbers()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("locations.toml"));
        CrowControl control(path);
        QCOMPARE(control.addWatch(QStringLiteral("/srv/a")), QString());
        control.applyStatus(R"({"paused":false,"queued":7,"watches":[{"path":"/srv/a","files":120,"queued":7,"offline":false}]})");
        QVERIFY(control.serviceRunning());
        QVERIFY(control.summary().contains(QStringLiteral("7 waiting")));
        const QVariantMap w = control.watches().at(0).toMap();
        QCOMPARE(w.value(QStringLiteral("files")).toInt(), 120);
        QCOMPARE(w.value(QStringLiteral("queued")).toInt(), 7);
        control.applyStatus(R"({"paused":true,"queued":0,"watches":[]})");
        QVERIFY(control.paused());
        QCOMPARE(control.summary(), QStringLiteral("Paused"));
        QVERIFY(!control.barAvailable()); // never the real bar under test
    }
};

QTEST_GUILESS_MAIN(TestCrowControl)
#include "tst_crowcontrol.moc"
