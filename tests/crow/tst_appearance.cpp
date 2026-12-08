// crow-files: ~/.config/crow-files/settings.toml, the look settings (spec:
// "Sizing and zoom", "Configuration files"). A temp file only.

#include "Appearance.h"

#include <QFile>
#include <QGuiApplication>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>

using crow::Appearance;
using crow::AppearanceValues;

class TestAppearance : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    QString path(const char *name) const { return m_dir.filePath(QString::fromLatin1(name)); }

    static void write(const QString &file, const QByteArray &text)
    {
        QFile f(file);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    }

    static QByteArray read(const QString &file)
    {
        QFile f(file);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

private Q_SLOTS:
    void parsing()
    {
        AppearanceValues v;
        QString error;
        QVERIFY(AppearanceValues::parse("", &v, &error));
        QCOMPARE(v.zoomPercent, 100);
        QVERIFY(AppearanceValues::parse("[appearance]\nzoom = 150\n", &v, &error));
        QCOMPARE(v.zoomPercent, 150);

        AppearanceValues kept = v;
        QVERIFY(!AppearanceValues::parse("[appearance]\nzoom = 400\n", &kept, &error));
        QVERIFY2(error.startsWith(QStringLiteral("line 2:")), qPrintable(error));
        QCOMPARE(kept.zoomPercent, 150); // untouched
        QVERIFY(!AppearanceValues::parse("[appearance]\nzoom = \"big\"\n", &kept, &error));
        QVERIFY(!AppearanceValues::parse("[appearance]\nzom = 120\n", &kept, &error));
        QVERIFY2(error.contains(QStringLiteral("zom")), qPrintable(error));
        QVERIFY(!AppearanceValues::parse("[appearance\n", &kept, &error));
        QVERIFY2(error.startsWith(QStringLiteral("line 1:")), qPrintable(error));

        QVERIFY(AppearanceValues::parse("[appearance]\nsidebar_width = 260\n", &v, &error));
        QCOMPARE(v.sidebarWidth, 260);
        QVERIFY(!AppearanceValues::parse("[appearance]\nsidebar_width = 20\n", &kept, &error));
        QVERIFY2(error.contains(QStringLiteral("sidebar_width")), qPrintable(error));

        QVERIFY(AppearanceValues::parse("[appearance]\noled = true\n", &v, &error));
        QVERIFY(v.oled);
        QVERIFY(!AppearanceValues::parse("[appearance]\noled = \"yes\"\n", &kept, &error));
        QVERIFY2(error.contains(QStringLiteral("oled")), qPrintable(error));

        // The file chooser's preview: off unless switched on (owner, 2026-12-08).
        QVERIFY(AppearanceValues::parse("[appearance]\n", &v, &error));
        QVERIFY(!v.pickerPreview);
        QVERIFY(AppearanceValues::parse("[appearance]\npicker_preview = true\n", &v, &error));
        QVERIFY(v.pickerPreview);
        QVERIFY(!AppearanceValues::parse("[appearance]\npicker_preview = 1\n", &kept, &error));
        QVERIFY2(error.contains(QStringLiteral("picker_preview")), qPrintable(error));

        // What the app writes reads back the same.
        AppearanceValues round;
        v.zoomPercent = 230;
        v.sidebarWidth = 333;
        v.oled = true;
        v.pickerPreview = true;
        QVERIFY(AppearanceValues::parse(v.render(), &round, &error));
        QCOMPARE(round, v);
    }

    void zoomStepsAndLimits()
    {
        Appearance look(path("steps.toml"));
        QCOMPARE(look.zoomPercent(), 100);
        look.zoomIn();
        QCOMPARE(look.zoomPercent(), 110);
        for (int i = 0; i < 40; ++i)
            look.zoomIn();
        QCOMPARE(look.zoomPercent(), 300);
        for (int i = 0; i < 40; ++i)
            look.zoomOut();
        QCOMPARE(look.zoomPercent(), 50);
        look.setZoomPercent(123); // a hand-edited odd value: steps carry on from the nearest 10
        look.zoomIn();
        QCOMPARE(look.zoomPercent(), 130);
        look.resetZoom();
        QCOMPARE(look.zoomPercent(), 100);
        QCOMPARE(look.zoom(), 1.0);

        // The sidebar's width: its own signal (the zoom badge stays away).
        QSignalSpy zoomed(&look, &Appearance::zoomChanged);
        QSignalSpy widened(&look, &Appearance::sidebarWidthChanged);
        look.setSidebarWidth(5000);
        QCOMPARE(look.sidebarWidth(), Appearance::kMaxSidebar);
        look.setSidebarWidth(1);
        QCOMPARE(look.sidebarWidth(), Appearance::kMinSidebar);
        QCOMPARE(widened.count(), 2);
        QCOMPARE(zoomed.count(), 0);

        // OLED mode: its own signal too.
        QSignalSpy blackened(&look, &Appearance::oledChanged);
        look.setOled(true);
        look.setOled(true);
        QVERIFY(look.oled());
        QCOMPARE(blackened.count(), 1);
        QCOMPARE(zoomed.count(), 0);
    }

    void savedAndRemembered()
    {
        const QString file = path("saved.toml");
        {
            Appearance look(file);
            look.setZoomPercent(140);
            look.flush();
            QThreadPool::globalInstance()->waitForDone();
        }
        QVERIFY(read(file).contains("zoom = 140"));
        QVERIFY(read(file).startsWith("# Crow Files settings")); // the comments are kept
        Appearance again(file);
        QCOMPARE(again.zoomPercent(), 140);
    }

    void handEditsApplyAtOnce()
    {
        const QString file = path("live.toml");
        write(file, "[appearance]\nzoom = 120\n");
        Appearance look(file);
        QCOMPARE(look.zoomPercent(), 120);
        QSignalSpy changed(&look, &Appearance::changed);

        write(file, "[appearance]\nzoom = 180\n");
        QTRY_COMPARE(look.zoomPercent(), 180);
        QVERIFY(look.problem().isEmpty());

        // A mistake: the last good settings stay, and it says which line.
        write(file, "[appearance]\n\nzoom = 900\n");
        QTRY_VERIFY(!look.problem().isEmpty());
        QVERIFY2(look.problem().contains(QStringLiteral("line 3")), qPrintable(look.problem()));
        QCOMPARE(look.zoomPercent(), 180);

        // Fixed: the notice goes.
        write(file, "[appearance]\nzoom = 90\n");
        QTRY_COMPARE(look.zoomPercent(), 90);
        QTRY_VERIFY(look.problem().isEmpty());

        // Deleted and written again (how many editors save).
        QFile::remove(file);
        QTest::qWait(300);
        write(file, "[appearance]\nzoom = 200\n");
        QTRY_COMPARE(look.zoomPercent(), 200);
    }

    void noFileMeansDefaults()
    {
        Appearance look(path("missing/settings.toml"));
        QCOMPARE(look.zoomPercent(), 100);
        QVERIFY(look.problem().isEmpty());
        look.setZoomPercent(70); // makes the folder and the file
        look.flush();
        QThreadPool::globalInstance()->waitForDone();
        QVERIFY(read(path("missing/settings.toml")).contains("zoom = 70"));
    }
};

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);
    TestAppearance test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_appearance.moc"
