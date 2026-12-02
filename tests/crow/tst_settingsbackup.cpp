// crow-files: all settings as one file (phase 6 step 2). Everything is
// done in a temporary folder.

#include "SettingsBackup.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using crow::SettingsBackup;

class TestSettingsBackup : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;

    QHash<QString, QString> files(const QString &under) const
    {
        const QString base = m_dir.filePath(under);
        return {
            { QStringLiteral("crow-files/settings.toml"), base + QStringLiteral("/crow-files/settings.toml") },
            { QStringLiteral("crow-files/menus.toml"), base + QStringLiteral("/crow-files/menus.toml") },
            { QStringLiteral("crow-files/sidebar.toml"), base + QStringLiteral("/crow-files/sidebar.toml") },
            { QStringLiteral("crow-files/locations.toml"), base + QStringLiteral("/crow-files/locations.toml") },
            { QStringLiteral("omanta/settings"), base + QStringLiteral("/omanta/settings") },
            { QStringLiteral("gtk-3.0/bookmarks"), base + QStringLiteral("/gtk-3.0/bookmarks") },
        };
    }

    static void write(const QString &path, const QByteArray &text)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(text);
    }

    static QByteArray read(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    const QByteArray sidebar = "# my sidebar notes\n[[entry]]\nmatch = \"trash\"\nname = \"Bin\"\n";
    const QByteArray settings = "[appearance]\nzoom = 120\n";
    const QByteArray locations = "# watched by hand\n[[watch]]\npath = \"/srv/photos\"\n";

private Q_SLOTS:
    void roundTrip()
    {
        const auto from = files(QStringLiteral("a"));
        write(from.value(QStringLiteral("crow-files/sidebar.toml")), sidebar);
        write(from.value(QStringLiteral("crow-files/settings.toml")), settings);
        write(from.value(QStringLiteral("crow-files/locations.toml")), locations);
        write(from.value(QStringLiteral("omanta/settings")), "listZoom=64\n");
        write(from.value(QStringLiteral("gtk-3.0/bookmarks")), "file:///srv/photos Photos\n");
        QString error;
        const QByteArray bundle = SettingsBackup::makeExport(from, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        const QJsonObject root = QJsonDocument::fromJson(bundle).object();
        QCOMPARE(root.value(QStringLiteral("format")).toString(), QStringLiteral("crow-files-settings"));
        QCOMPARE(root.value(QStringLiteral("files")).toObject().size(), 5); // menus.toml was never made

        // Another computer, with a sidebar of its own.
        const auto to = files(QStringLiteral("b"));
        write(to.value(QStringLiteral("crow-files/sidebar.toml")), "# theirs\n");
        write(to.value(QStringLiteral("crow-files/menus.toml")), "# their menus\n");
        const QStringList written = SettingsBackup::applyImport(bundle, to, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(written.size(), 5);
        QCOMPARE(read(to.value(QStringLiteral("crow-files/sidebar.toml"))), sidebar); // comments and all
        QCOMPARE(read(to.value(QStringLiteral("crow-files/locations.toml"))), locations);
        QCOMPARE(read(to.value(QStringLiteral("gtk-3.0/bookmarks"))), QByteArray("file:///srv/photos Photos\n"));
        QCOMPARE(read(to.value(QStringLiteral("crow-files/sidebar.toml")) + QStringLiteral(".before-import")), QByteArray("# theirs\n"));
        QCOMPARE(read(to.value(QStringLiteral("crow-files/menus.toml"))), QByteArray("# their menus\n")); // not in the file: left alone

        // Again: nothing to do.
        QVERIFY(SettingsBackup::applyImport(bundle, to, &error).isEmpty());
        QVERIFY(error.isEmpty());
    }

    void aMistakeChangesNothing()
    {
        const auto from = files(QStringLiteral("c"));
        write(from.value(QStringLiteral("crow-files/settings.toml")), settings);
        write(from.value(QStringLiteral("crow-files/sidebar.toml")), "[[entry]]\nmatch = \"trash\"\nnmae = \"Bin\"\n");
        QString error;
        const QByteArray bundle = SettingsBackup::makeExport(from, &error);
        const auto to = files(QStringLiteral("d"));
        write(to.value(QStringLiteral("crow-files/settings.toml")), "[appearance]\nzoom = 90\n");
        QVERIFY(SettingsBackup::applyImport(bundle, to, &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("sidebar.toml")));
        QVERIFY(error.contains(QStringLiteral("nothing was changed")));
        QCOMPARE(read(to.value(QStringLiteral("crow-files/settings.toml"))), QByteArray("[appearance]\nzoom = 90\n"));
        QVERIFY(!QFile::exists(to.value(QStringLiteral("crow-files/settings.toml")) + QStringLiteral(".before-import")));
    }

    void notASettingsFile()
    {
        QString error;
        QVERIFY(SettingsBackup::applyImport("{\"hello\": 1}", files(QStringLiteral("e")), &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("isn't a Crow Files settings file")));
        QVERIFY(SettingsBackup::applyImport("not json", files(QStringLiteral("e")), &error).isEmpty());
        QVERIFY(SettingsBackup::applyImport(R"({"format":"crow-files-settings","version":9,"files":{}})",
                                            files(QStringLiteral("e")), &error).isEmpty());
        QVERIFY(error.contains(QStringLiteral("newer")));
        QVERIFY(!QDir(m_dir.filePath(QStringLiteral("e"))).exists());
    }

    void exportAndImportOffTheUiThread()
    {
        const auto mine = files(QStringLiteral("f"));
        write(mine.value(QStringLiteral("crow-files/sidebar.toml")), sidebar);
        SettingsBackup backup(mine);
        QSignalSpy done(&backup, &SettingsBackup::finished);
        const QString where = m_dir.filePath(QStringLiteral("Crow Files settings test.json"));
        backup.exportTo(where);
        QVERIFY(backup.busy());
        QTRY_COMPARE(done.count(), 1);
        QVERIFY(done.at(0).at(0).toBool());
        QVERIFY(done.at(0).at(1).toString().contains(where));
        QVERIFY(!backup.busy());

        write(mine.value(QStringLiteral("crow-files/sidebar.toml")), "# changed since\n");
        backup.importFrom(where);
        QTRY_COMPARE(done.count(), 2);
        QVERIFY2(done.at(1).at(0).toBool(), qPrintable(done.at(1).at(1).toString()));
        QCOMPARE(read(mine.value(QStringLiteral("crow-files/sidebar.toml"))), sidebar);

        backup.importFrom(m_dir.filePath(QStringLiteral("missing.json")));
        QTRY_COMPARE(done.count(), 3);
        QVERIFY(!done.at(2).at(0).toBool());
    }
};

QTEST_GUILESS_MAIN(TestSettingsBackup)
#include "tst_settingsbackup.moc"
