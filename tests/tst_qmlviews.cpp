#include "Application.h"
#include "Clipboard.h"
#include "DirectoryModel.h"
#include "DragCardProvider.h"
#include "FileOperations.h"
#include "FileSortFilterModel.h"
#include "IconImageProvider.h"
#include "Mounter.h"
#include "Platform.h"
#include "ServerStore.h"
#include "Settings.h"
#include "StarredStore.h"
#include "SystemTheme.h"
#include "ThumbnailProvider.h"
#include "TestFixture.h"

#include <QFont> // crow-files
#include <QQmlEngine> // crow-files
#include <QJsonDocument> // crow-files
#include <QJsonObject> // crow-files
#include <QUrl> // crow-files
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QGuiApplication>
#include <QPointer>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QJSValue> // crow-files
#include <QStandardPaths>
#include <QStyleHints>
#include <QTest>

#include <algorithm>
#include <functional>
#include <memory>

// Stands in for Sushi 50 on the session bus under a private name, so Space
// can be driven end to end without a preview window ever opening. Like the
// real one it takes (ssbs) and announces only Visible=false.
class FakePreviewer : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.gnome.NautilusPreviewer2")
    Q_PROPERTY(bool Visible READ visible)

public:
    struct Call { QString uri; bool toggle; };
    QList<Call> calls;
    bool shown = false;

    bool visible() const { return shown; }

public Q_SLOTS:
    void ShowFile(const QString &uri, const QString &, bool closeIfShown, const QString &)
    {
        calls.append({uri, closeIfShown});
        setShown(!(closeIfShown && shown));
    }
    void Close() { setShown(false); }

public:
    // An arrow key pressed inside the preview window. Sushi 50 sends it as
    // (u) although it introspects as (q); both must work.
    template <typename Direction>
    void pressInPreview(Direction direction)
    {
        QDBusMessage event = QDBusMessage::createSignal(
            QStringLiteral("/org/gnome/NautilusPreviewer"),
            QStringLiteral("org.gnome.NautilusPreviewer2"), QStringLiteral("SelectionEvent"));
        event << QVariant::fromValue(direction);
        QDBusConnection::sessionBus().send(event);
    }

private:
    void setShown(bool value)
    {
        if (shown == value)
            return;
        shown = value;
        if (value)
            return; // Sushi 50 never announces an open
        QDBusMessage changed = QDBusMessage::createSignal(
            QStringLiteral("/org/gnome/NautilusPreviewer"),
            QStringLiteral("org.freedesktop.DBus.Properties"), QStringLiteral("PropertiesChanged"));
        changed << QStringLiteral("org.gnome.NautilusPreviewer2")
                << QVariantMap{{QStringLiteral("Visible"), value}} << QStringList();
        QDBusConnection::sessionBus().send(changed);
    }
};

class TestQmlViews : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase();
    void selectionAndVirtualDelegates();
    void emptyTrashRefreshesOpenViews();
    void pasteKeepsCopiedFilesOnClipboard();
    void moveAndCopyToPickedFolder();
    void copyPathPutsSelectionOnClipboard();
    void crowMenusRearrangeTheContextMenu(); // crow-files
    void crowGithubDownloadFromTheMenu(); // crow-files
    void crowMenusArrangeTheSidebarAndTabMenus(); // crow-files
    void crowMenuEditorHidesMovesAndRestores(); // crow-files
    void crowSidebarFollowsSidebarToml(); // crow-files
    void crowSidebarEditorDoneWhen(); // crow-files
    void crowPreferencesSection(); // crow-files
    void crowNetworkDriveAddAndRemove(); // crow-files
    void crowGridBandSelectsTheRowsUnderIt(); // crow-files
    void thumbnailsFollowInPlaceEdits();
    void dragPreviewSurvivesItsOwner();
    void dragCardKeepsEveryCharacter();
    void spacePreviewsInSushi();
    void typeAheadStartsFreshInAnOpenedFolder();
    void tabCloseButtonClosesTab();
    void tabTitlesFollowNavigation();
    void dropHintAndSidebarBookmarkDrop();
    void bookmarksReorderByHolding();
    void pickerBookmarksDoNotReorder();
    void filePickerAnswers();

private:
    QTemporaryDir m_cache;
};

void TestQmlViews::initTestCase()
{
    // Thumbnails are generated here, and must never land in the real
    // ~/.cache/thumbnails shared with every other application.
    QVERIFY(m_cache.isValid());
    qputenv("XDG_CACHE_HOME", m_cache.path().toUtf8());
    // crow-files: every run starts at 100% zoom (CROW_SETTINGS_FILE is a
    // file in the build folder, set by crow/CMakeLists.txt).
    if (!qEnvironmentVariableIsEmpty("CROW_SETTINGS_FILE"))
        QFile::remove(qEnvironmentVariable("CROW_SETTINGS_FILE"));
    if (!qEnvironmentVariableIsEmpty("CROW_MENUS_FILE"))
        QFile::remove(qEnvironmentVariable("CROW_MENUS_FILE"));
    // Every window offers the Omarchy Toggle-menu row on first launch; these
    // suites must never edit the real desktop's menu or bindings.
    qputenv("OMANTA_SWITCH", "/nonexistent/omanta-switch");
    // crow-files: never the real crow-netdrive (it would read /etc/fstab).
    static QTemporaryDir netdrive;
    qputenv("FAKE_NETDRIVE_DIR", netdrive.path().toUtf8());
    qputenv("CROW_NETDRIVE_BIN", CROW_FAKE_NETDRIVE);
    // Space must never reach the real Sushi from a test run.
    qputenv("OMANTA_PREVIEWER_SERVICE",
            QByteArray("org.omarchy.omanta.TestPreviewer") + QByteArray::number(QCoreApplication::applicationPid()));
}

static QVariant invoke(QObject *object, const char *method)
{
    QVariant result;
    QMetaObject::invokeMethod(object, method, Q_RETURN_ARG(QVariant, result));
    return result.value<QJSValue>().toVariant();
}

// The visual tree includes instantiated view delegates, unlike QObject's
// ownership tree where a Loader or the view can keep them elsewhere.
static QQuickItem *findItem(QQuickItem *item, const char *property, const QVariant &value)
{
    if (item->property(property) == value)
        return item;
    for (QQuickItem *child : item->childItems()) {
        if (auto *found = findItem(child, property, value))
            return found;
    }
    return nullptr;
}

static QQuickItem *findFileRow(QQuickItem *item, const QString &path)
{
    return findItem(item, "filePath", path);
}

static void checkListIconSizing(QQuickWindow *window, QQuickItem *tab,
                                const TempTree &tree, const QStringList &names)
{
    QVERIFY(window);
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    tab->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("viewMode").toString(), QStringLiteral("list"));
    const QString path = tree.filePath(names.first());
    QTRY_VERIFY(findItem(tab, "previewPath", path));
    auto *preview = findItem(tab, "previewPath", path);
    QCOMPARE(preview->width(), 18);
    QCOMPARE(findFileRow(tab, path)->height(), 30);

    // crow-files: Ctrl +/− now zoom the whole window (Appearance); the icon
    // size alone is the tab's zoomIn/zoomOut (the View options −/+ buttons).
    invoke(tab, "zoomIn");
    QTRY_COMPARE(preview->width(), 24);
    invoke(tab, "zoomIn");
    QTRY_COMPARE(preview->width(), 32);
    QCOMPARE(preview->property("sourceSize").toSize(), QSize(32, 32));
    QTRY_COMPARE(findFileRow(tab, path)->height(), 44);
    for (int i = 0; i < 8; ++i)
        invoke(tab, "zoomIn"); // crow-files
    QTRY_COMPARE(preview->width(), 64);

    QList<QQuickItem *> rows;
    for (const QString &name : names) {
        auto *row = findFileRow(tab, tree.filePath(name));
        QVERIFY(row);
        rows << row;
    }
    std::sort(rows.begin(), rows.end(), [](auto *a, auto *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    for (int i = 1; i < rows.size(); ++i)
        QTRY_COMPARE(rows[i]->y() - rows[i - 1]->y(), rows[i - 1]->height());

    // Clicking an enlarged row and drawing a band from below the list must
    // still operate on precisely the files under the pointer.
    const QPoint target = rows[2]->mapToScene(QPointF(100, rows[2]->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, target);
    QTRY_COMPARE(invoke(tab, "selectedPaths").toStringList(),
                 QStringList{rows[2]->property("filePath").toString()});
    const QPoint below = rows.last()->mapToScene(QPointF(200, rows.last()->height() + 20)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, below);
    QTest::mouseMove(window, target, 30);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, target);
    const QStringList lastTwo{rows[2]->property("filePath").toString(),
                              rows[3]->property("filePath").toString()};
    QTRY_COMPARE(invoke(tab, "selectedPaths").toStringList(), lastTwo);

    const QString screenshot = qEnvironmentVariable("OMANTA_TEST_SCREENSHOT");
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot));

    auto *options = findItem(window->contentItem(), "tip", QStringLiteral("View options"));
    QVERIFY(options);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        options->mapToScene(QPointF(options->width() / 2, options->height() / 2)).toPoint());
    QTRY_VERIFY(findItem(window->contentItem(), "tip", QStringLiteral("Smaller icons"))); // crow-files
    auto *smaller = findItem(window->contentItem(), "tip", QStringLiteral("Smaller icons"));
    QTRY_VERIFY(smaller->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        smaller->mapToScene(QPointF(smaller->width() / 2, smaller->height() / 2)).toPoint());
    QTRY_COMPARE(preview->width(), 48);
    QTest::keyClick(window, Qt::Key_Escape);

    // List and grid sizes survive switching independently.
    QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 64);
    invoke(tab, "zoomIn"); // crow-files
    QTRY_COMPARE(tab->property("zoom").toInt(), 80);
    QTest::keyClick(window, Qt::Key_1, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 48);
    for (int i = 0; i < 8; ++i)
        invoke(tab, "zoomOut"); // crow-files
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 16);
    invoke(tab, "resetZoom"); // crow-files
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 18);

    // crow-files: Ctrl +/−/0 zoom text and icons together, in every window.
    const int bodyAt100 = window->property("font").value<QFont>().pixelSize();
    QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
    QTest::keyClick(window, Qt::Key_Plus, Qt::ControlModifier);
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 22); // 18 px at 120%
    QTRY_COMPARE(window->property("font").value<QFont>().pixelSize(), qRound(bodyAt100 * 1.2));
    QTRY_COMPARE(findFileRow(tab, path)->height(), 36);            // 30 px row at 120%
    QTest::keyClick(window, Qt::Key_Minus, Qt::ControlModifier);
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 20); // 110%
    QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
    QTRY_COMPARE(findItem(tab, "previewPath", path)->width(), 18);
    QTRY_COMPARE(window->property("font").value<QFont>().pixelSize(), bodyAt100);

    // crow-files: dragging the sidebar's edge resizes it, it's remembered
    // at 100% (so zoom still scales it), and a double-click restores it.
    auto *resizer = findItem(window->contentItem(), "objectName", QStringLiteral("sidebarResizer"));
    QVERIFY(resizer);
    auto *bar = resizer->property("sidebar").value<QQuickItem *>();
    QVERIFY(bar);
    QTRY_VERIFY(resizer->isVisible());
    QCOMPARE(bar->width(), 200);
    const QPoint grip = resizer->mapToScene(QPointF(resizer->width() / 2, resizer->height() / 2)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grip);
    QTest::mouseMove(window, grip + QPoint(40, 0), 20);
    QTest::mouseMove(window, grip + QPoint(80, 0), 20);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grip + QPoint(80, 0));
    QTRY_COMPARE(bar->width(), 280);
    QTest::keyClick(window, Qt::Key_Equal, Qt::ControlModifier);
    QTRY_COMPARE(bar->width(), 308); // 280 at 110%
    QTest::keyClick(window, Qt::Key_0, Qt::ControlModifier);
    QTRY_COMPARE(bar->width(), 280);
    const QPoint moved = resizer->mapToScene(QPointF(resizer->width() / 2, resizer->height() / 2)).toPoint();
    QTest::mouseDClick(window, Qt::LeftButton, Qt::NoModifier, moved);
    QTRY_COMPARE(bar->width(), 200);

    // crow-files: OLED mode makes both background colours true black, live,
    // and leaves the theme's other colours alone.
    QQmlEngine *engine = qmlEngine(window);
    QVERIFY(engine);
    auto *colors = engine->singletonInstance<QObject *>("Omanta", "Colors");
    auto *platformObject = engine->singletonInstance<QObject *>("Omanta.Runtime", "Platform");
    QVERIFY(colors && platformObject);
    auto *look = platformObject->property("crowAppearance").value<QObject *>();
    QVERIFY(look);
    const bool dark = colors->property("dark").toBool();
    const QColor accent = colors->property("accent").value<QColor>();
    const QColor windowBefore = colors->property("window").value<QColor>();
    look->setProperty("oled", true);
    if (dark) {
        QTRY_COMPARE(colors->property("window").value<QColor>().rgb(), qRgb(0, 0, 0));
        QCOMPARE(colors->property("chrome").value<QColor>().rgb(), qRgb(0, 0, 0));
    } else {
        QCOMPARE(colors->property("window").value<QColor>(), windowBefore); // light theme: no effect
    }
    QCOMPARE(colors->property("accent").value<QColor>(), accent);
    look->setProperty("oled", false);
    QTRY_COMPARE(colors->property("window").value<QColor>(), windowBefore);
    QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("zoom").toInt(), 80);

    // Sizes are remembered: saved to the settings file, and a new tab (as a
    // new window or a restart would) opens at them rather than the default.
    const auto saved = [] {
        QFile settings(qEnvironmentVariable("OMANTA_SETTINGS_FILE"));
        return settings.open(QIODevice::ReadOnly) ? settings.readAll() : QByteArray();
    };
    QTRY_VERIFY(saved().contains("iconZoom=80"));
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != tab);
    auto *second = window->property("currentTab").value<QObject *>();
    QTRY_COMPARE(second->property("zoom").toInt(), 80);
    QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() == tab);

    invoke(tab, "resetZoom"); // crow-files
    QTRY_COMPARE(tab->property("zoom").toInt(), 64);
}

// The drag card as Drag.imageSource loads it: the id QQuickPixmap derives
// from the URL, handed to the engine's dragcard provider.
static QImage dragCard(QQuickWindow *window, QQuickItem *drag)
{
    const QUrl url = drag->property("previewUrl").toUrl();
    if (url.scheme() != QLatin1String("image") || url.host() != QLatin1String("dragcard"))
        return {};
    auto *provider = static_cast<QQuickImageProvider *>(
        qmlEngine(drag)->imageProvider(QStringLiteral("dragcard")));
    const QString id = url.toString(QUrl::RemoveScheme | QUrl::RemoveAuthority).mid(1);
    QSize size;
    QImage image = provider->requestPixmap(id, &size, QSize()).toImage();
    if (image.size() != size)
        return {};
    // Drawn for the window's scale, as the grab it replaced was.
    if (!qFuzzyCompare(image.devicePixelRatio(), window->devicePixelRatio()))
        return {};
    return image;
}

static void checkDragPreviews(QQuickWindow *window, QQuickItem *tab,
                              const TempTree &tree, const QStringList &names,
                              const QColor &thumbnailColor = {})
{
    const QString path = tree.filePath(names.first());
    const int pressDelay = QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1;
    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon")}) {
        tab->setProperty("viewMode", mode);
        if (thumbnailColor.isValid()) {
            // Match the drag's thumbnail request so it can reuse a ready
            // image, avoiding dependence on the decoder's scheduling speed.
            QVERIFY(QMetaObject::invokeMethod(tab, "setZoom", Q_ARG(QVariant, 36)));
        }
        QTRY_VERIFY(findFileRow(tab, path));
        auto *row = findFileRow(tab, path);
        if (thumbnailColor.isValid()) {
            QTRY_VERIFY(findItem(row, "previewPath", path));
            QTRY_COMPARE(findItem(row, "previewPath", path)->property("status").toInt(), 1);
        }
        QTRY_VERIFY(findItem(row, "ready", false));
        auto *drag = findItem(row, "ready", false);
        for (bool multiple : {false, true}) {
            QVERIFY(QMetaObject::invokeMethod(tab, multiple ? "selectAll" : "clearSelection"));
            // In grid view the centre is within the icon/label hit area;
            // in list view it lands in the row, away from its expander.
            const QPoint point = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point, pressDelay);
            QTRY_VERIFY(drag->property("ready").toBool());
            QCOMPARE(drag->property("itemCount").toInt(), multiple ? names.size() : 1);
            const auto data = drag->property("mimeData").value<QJSValue>().toVariant().toMap();
            Platform platform;
            const QStringList paths = invoke(tab, "selectedPaths").toStringList();
            QCOMPARE(data.value("text/uri-list").toString(), platform.uriList(paths));
            QCOMPARE(paths.size(), multiple ? names.size() : 1);

            const QImage image = dragCard(window, drag);
            QVERIFY(!image.isNull());
            const qreal scale = window->devicePixelRatio();
            QVERIFY(image.width() <= 300 * scale);
            QCOMPARE(image.height(), qRound(56 * scale));
            // The card itself is painted, not left transparent.
            QVERIFY(image.pixelColor(image.width() / 2, image.height() / 2).alpha() > 0);
            if (thumbnailColor.isValid())
                QCOMPARE(image.pixelColor(qRound(28 * scale), qRound(28 * scale)), thumbnailColor);
            const QString screenshot = qEnvironmentVariable("OMANTA_TEST_DRAG_SCREENSHOT");
            if (!screenshot.isEmpty())
                QVERIFY(image.save(screenshot + "-" + mode + (multiple ? "-multi.png" : "-single.png")));

            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point);
            QTRY_VERIFY(!drag->property("ready").toBool());
            QVERIFY(drag->property("previewUrl").toUrl().isEmpty());
        }

        // A press released without a drag must not leave a stale preview
        // ready for the next press (or start a late drag).
        const QPoint point = row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point, pressDelay);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point);
        QTest::qWait(100);
        QVERIFY(!drag->property("ready").toBool());
    }
}


static void checkLiveSelection(QQuickWindow *window, QQuickItem *tab, Settings *settings)
{
    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon"), QStringLiteral("tree")}) {
        TempTree tree;
        tree.writeFile("a");
        tree.writeFile("__proto__");
        tree.writeFile("z");
        settings->setUseTreeView(mode == "tree");
        tab->setProperty("viewMode", mode == "icon" ? "icon" : "list");
        tab->setProperty("path", tree.path());
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, "a")));
        tab->setProperty("currentIndex", tab->property("anchorIndex"));
        const auto currentName = [&] {
            auto *files = tab->property("files").value<QObject *>();
            QVariant value;
            QMetaObject::invokeMethod(files, "valueAt", Q_RETURN_ARG(QVariant, value),
                Q_ARG(int, tab->property("currentIndex").toInt()), Q_ARG(QString, QString("name")));
            return value.toString();
        };
        QCOMPARE(currentName(), QStringLiteral("a"));
        tab->setProperty("sortDescending", true);
        QTRY_COMPARE(currentName(), QStringLiteral("a"));
        tree.writeFile("b");
        QTRY_COMPARE(window->property("visibleCount").toInt(), 4);
        QCOMPARE(currentName(), QStringLiteral("a"));
        QVERIFY(QFile::remove(tree.filePath("z")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
        QCOMPARE(currentName(), QStringLiteral("a"));
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath("a")});
        QVERIFY(QMetaObject::invokeMethod(tab, "toggleSelection", Q_ARG(QVariant, "__proto__")));
        QCOMPARE(tab->property("selectionCount").toInt(), 2);
        QVERIFY(QFile::remove(tree.filePath("a")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 1);
        QCOMPARE(tab->property("currentIndex").toInt(), -1);
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath("__proto__")});
        QVERIFY(QFile::remove(tree.filePath("__proto__")));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 1);
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 0);
        QCOMPARE(tab->property("anchorIndex").toInt(), -1);
        QCOMPARE(tab->property("statusText").toString(), QStringLiteral("1 item"));
        tab->setProperty("sortDescending", false);
    }
    settings->setUseTreeView(false);
}

static void checkTrashFallback(QQmlApplicationEngine &engine, QObject *window, QQuickItem *tab)
{
    TempTree tree;
    const QString selected = tree.writeFile("selected");
    const QString copying = tree.writeFile("copying");
    tab->setProperty("path", tree.path());
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, "selected")));
    QObject *dialog = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->property("message").toString() == "These files can't be moved to the trash.")
            dialog = child;
    }
    QVERIFY(dialog);
    auto *ops = engine.singletonInstance<FileOperations *>("Omanta", "FileOperations");
    QVERIFY(ops);
    ops->copy({copying}, "omanta-test-unsupported://host/destination");
    QTRY_VERIFY(!ops->busy());
    QVERIFY(!ops->lastError().isEmpty());
    QVERIFY(!dialog->property("visible").toBool());
    const QString unsupported = "omanta-test-unsupported://host/original";
    QObject otherWindow;
    ops->trash({unsupported}, &otherWindow);
    QTRY_VERIFY(!ops->busy());
    QVERIFY(!dialog->property("visible").toBool());
    ops->trash({unsupported}, window);
    QTRY_VERIFY(!ops->busy());
    QTRY_VERIFY(dialog->property("visible").toBool());
    const QVariant pending = dialog->property("pending");
    QCOMPARE(pending.metaType() == QMetaType::fromType<QJSValue>()
        ? pending.value<QJSValue>().toVariant().toStringList() : pending.toStringList(),
        QStringList{unsupported});
    QVERIFY(QMetaObject::invokeMethod(dialog, "close"));
    QVERIFY(QFileInfo::exists(selected));
    QVERIFY(QFileInfo::exists(copying));
}

// GitHub #6: the information and settings dialogs close from the mouse too —
// their ✕, or a press on the dimmed window around them. A dialog that takes
// input keeps Escape and its own buttons, so a stray click can't discard it.
static QObject *findDialog(QObject *window, const char *type)
{
    for (QObject *child : window->findChildren<QObject *>()) {
        if (QByteArray(child->metaObject()->className()).startsWith(type))
            return child;
    }
    return nullptr;
}

static void checkDialogsCloseByMouse(QQuickWindow *window)
{
    const QPoint outside(4, window->height() - 4);
    for (const char *type : {"AboutDialog", "PreferencesDialog", "ShortcutsDialog",
                             "VisibleColumnsDialog"}) {
        QObject *dialog = findDialog(window, type);
        QVERIFY2(dialog, type);
        auto *close = qobject_cast<QQuickItem *>(dialog->property("closeButton").value<QObject *>());
        QVERIFY2(close, type);

        QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
        QTRY_VERIFY2(dialog->property("opened").toBool(), type);
        QVERIFY2(close->isVisible(), type);
        const QPointF corner = close->mapToScene(QPointF(close->width() / 2, close->height() / 2));
        auto *background = qobject_cast<QQuickItem *>(dialog->property("background").value<QObject *>());
        const QRectF frame(background->mapToScene(QPointF(0, 0)), background->size());
        QVERIFY2(frame.contains(corner), type); // inside the dialog, not off in the dim
        QVERIFY2(corner.x() > frame.center().x() && corner.y() < frame.center().y(), type);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, corner.toPoint());
        QTRY_VERIFY2(!dialog->property("visible").toBool(), type);

        QVERIFY(QMetaObject::invokeMethod(dialog, "open"));
        QTRY_VERIFY2(dialog->property("opened").toBool(), type);
        QVERIFY2(!frame.contains(outside), type);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, outside);
        QTRY_VERIFY2(!dialog->property("visible").toBool(), type);
    }

    QObject *confirm = findDialog(window, "ConfirmDialog");
    QVERIFY(confirm);
    QVERIFY(QMetaObject::invokeMethod(confirm, "open"));
    QTRY_VERIFY(confirm->property("opened").toBool());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, outside);
    QTest::qWait(50);
    QVERIFY(confirm->property("visible").toBool());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!confirm->property("visible").toBool());
}

// GitHub #5: wide, F9 (toggleSidebar) flips the saved setting; narrow, the
// sidebar hides itself and toggling slides it over the files without touching
// the setting, and picking a place, a press on the dimmed files or Escape
// slides it away again.
static void checkSidebarNarrowing(QQuickWindow *window, Settings *settings)
{
    const auto visible = [window] { return window->property("sidebarVisible").toBool(); };
    const auto overlay = [window] { return window->property("sidebarOverlayOpen").toBool(); };
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    const QSize wide = window->size();
    QVERIFY(wide.width() >= 720);
    QVERIFY(visible());
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(!visible());
    QCOMPARE(settings->showSidebar(), false);
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(visible());
    QCOMPARE(settings->showSidebar(), true);

    window->resize(600, wide.height());
    QTRY_VERIFY(window->property("sidebarNarrow").toBool());
    QVERIFY(!visible());
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(visible() && overlay());
    QCOMPARE(settings->showSidebar(), true);
    const QString path = window->property("currentPath").toString();
    QVERIFY(QMetaObject::invokeMethod(sidebar, "navigateRequested", Q_ARG(QString, path)));
    QVERIFY(!overlay());

    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(overlay());
    QTest::qWait(250); // let the slide finish
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      QPoint(window->width() - 40, window->height() / 2));
    QTRY_VERIFY(!overlay());

    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(overlay());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!overlay());

    // Opened while narrow, then widened: back to the saved setting.
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    window->resize(wide);
    QTRY_VERIFY(!window->property("sidebarNarrow").toBool());
    QVERIFY(!overlay());
    QVERIFY(visible());
}

static void checkSortRemembered(QObject *window, QQuickItem *tab, Settings *settings)
{
    // The sort chosen in a tab (view-options menu, column headers) is saved,
    // so a new tab and the next run start with it instead of A-Z.
    QCOMPARE(tab->property("sortKey").toInt(), int(FileSortFilterModel::ByName));
    QCOMPARE(tab->property("sortDescending").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByModified))));
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByModified))));
    QCOMPARE(tab->property("sortDescending").toBool(), true);
    QCOMPARE(settings->sortOrder(), QStringLiteral("modified"));
    QCOMPARE(settings->sortReversed(), true);

    const QString path = window->property("currentPath").toString();
    QVERIFY(QMetaObject::invokeMethod(window, "addTab", Q_ARG(QVariant, path), Q_ARG(QVariant, QString())));
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != tab);
    QCOMPARE(window->property("sortKey").toInt(), int(FileSortFilterModel::ByModified));
    QCOMPARE(window->property("sortDescending").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, 1)));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);

    // Back to the default so later checks see A-Z.
    QVERIFY(QMetaObject::invokeMethod(tab, "setSort", Q_ARG(QVariant, int(FileSortFilterModel::ByName))));
    QCOMPARE(settings->sortOrder(), QStringLiteral("name"));
    QCOMPARE(settings->sortReversed(), false);
}

static void collectItems(QQuickItem *item, const char *property, const QVariant &value,
                         QList<QQuickItem *> &found)
{
    if (item->property(property) == value)
        found.append(item);
    for (QQuickItem *child : item->childItems())
        collectItems(child, property, value, found);
}

// Disabled menu entries must look disabled: with nothing selected, Cut is
// off and New Folder is on, and the two must not share a text colour.
static void checkDisabledMenuItemsDim(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);
    const QString before = tab->property("path").toString();
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, folder)));
    QTRY_COMPARE(tab->property("path").toString(), folder);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());

    auto entry = [menu](const QString &text) -> QQuickItem * {
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->property("text").toString() == text)
                return item;
        }
        return nullptr;
    };
    QQuickItem *cut = entry(QStringLiteral("Cut"));
    QQuickItem *newFolder = entry(QStringLiteral("New Folder"));
    QVERIFY(cut && newFolder);
    QVERIFY(!cut->isEnabled());
    QVERIFY(newFolder->isEnabled());
    auto colour = [](QQuickItem *item) {
        auto *label = item->property("contentItem").value<QQuickItem *>();
        return label ? label->property("color").value<QColor>() : QColor();
    };
    const QColor on = colour(newFolder);
    const QColor off = colour(cut);
    QVERIFY(on.isValid() && off.isValid());
    QVERIFY2(on != off, qPrintable(off.name()));

    QVERIFY(QMetaObject::invokeMethod(menu, "close"));
    QTRY_VERIFY(!menu->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(tab->property("path").toString(), before);
}

// GitHub #28: the header's + button asks for a new folder's name, and
// greys out where New Folder would do nothing (the virtual views).
static void checkNewFolderButton(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    auto *button = findItem(window->contentItem(), "objectName", QStringLiteral("newFolderButton"));
    QVERIFY(button);
    QObject *prompt = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (QByteArray(child->metaObject()->className()).startsWith("PromptDialog")
            && child->property("prompt").toString() == QStringLiteral("Name for the new folder"))
            prompt = child;
    }
    QVERIFY(prompt);

    const QString before = tab->property("path").toString();
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, folder)));
    QTRY_VERIFY(button->isEnabled());
    const QPointF centre = button->mapToScene(QPointF(button->width() / 2, button->height() / 2));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QTRY_VERIFY(prompt->property("opened").toBool());
    QCOMPARE(prompt->property("initialText").toString(), QStringLiteral("New Folder"));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!prompt->property("visible").toBool());

    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, QStringLiteral("starred:///"))));
    QTRY_VERIFY(!button->isEnabled());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QTest::qWait(100);
    QVERIFY(!prompt->property("visible").toBool());

    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(tab->property("path").toString(), before);
}

// GitHub #10: clicking the path bar's empty space types a path — in a folder
// and in Starred, where the one crumb leaves the bar nearly all empty.
static void checkPathBarClickEdits(QQuickWindow *window, QQuickItem *tab, const QString &folder)
{
    auto *bar = findItem(window->contentItem(), "objectName", QStringLiteral("pathBar"));
    QVERIFY(bar);
    auto *blank = findItem(bar, "objectName", QStringLiteral("pathBarBlank"));
    QVERIFY(blank);
    const QString before = tab->property("path").toString();
    for (const QString &place : {folder, QStringLiteral("starred:///")}) {
        QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, place)));
        QTRY_COMPARE(bar->property("path").toString(), place);
        QVERIFY(!bar->property("editing").toBool());
        // Just inside the bar's right end, left of the kebab: past the crumbs.
        const QPointF end = bar->mapToScene(QPointF(bar->width() - 40, bar->height() / 2));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, end.toPoint());
        QTRY_VERIFY2(bar->property("editing").toBool(), qPrintable(place));
        QCOMPARE(tab->property("path").toString(), place); // edited, not navigated
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!bar->property("editing").toBool());
    }
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, before)));
    QTRY_COMPARE(bar->property("path").toString(), before);
}

// Reported by email 2026-09-27: a long name and its copy were
// indistinguishable. One selected item is named in the status line, and in
// the icon view its whole name is shown over the cells below; a
// multi-selection keeps the count and shows no overlay.
static void checkSelectedNameShown(QQuickItem *tab, const QString &longName, const QString &other)
{
    const auto fullNames = [tab] {
        QList<QQuickItem *> all;
        collectItems(tab, "objectName", QStringLiteral("fullName"), all);
        QList<QQuickItem *> shown;
        for (QQuickItem *item : all) {
            if (item->isVisible())
                shown.append(item);
        }
        return shown;
    };
    tab->setProperty("viewMode", "icon");
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, longName)));
    const QString status = tab->property("statusText").toString();
    QVERIFY2(status.startsWith(QStringLiteral("“") + longName + QStringLiteral("” selected (")),
             qPrintable(status));
    QTRY_COMPARE(fullNames().size(), 1);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, other)));
    QTRY_COMPARE(fullNames().size(), 0); // short name: nothing to expand
    QVERIFY(tab->property("statusText").toString().startsWith(QStringLiteral("“") + other));

    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QVERIFY(tab->property("statusText").toString().endsWith(QStringLiteral(" selected")));
    QTRY_COMPARE(fullNames().size(), 0);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    tab->setProperty("viewMode", "list");
}

static void checkMountQuestion(QQuickWindow *window)
{
    auto *mounter = window->findChild<Mounter *>();
    QVERIFY(mounter);
    GMountOperation *operation = mounter->createOperation();
    int reply = -1;
    const auto cleanup = qScopeGuard([&] {
        g_signal_handlers_disconnect_by_data(operation, &reply);
        g_object_unref(operation);
    });
    g_signal_connect(operation, "reply", G_CALLBACK(+[](GMountOperation *, GMountOperationResult result,
                                                        gpointer data) {
        *static_cast<int *>(data) = int(result);
    }), &reply);
    const char *choices[] = {"Reject test host", "Trust test host", nullptr};
    g_signal_emit_by_name(operation, "ask-question", "Verify <untrusted> host fingerprint", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    auto *button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    QTest::qWait(20);
    QCOMPARE(reply, -1); // no trust decision until the user acts
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_ABORTED));
    QTRY_VERIFY(!button->isVisible());
    reply = -1;
    g_signal_emit_by_name(operation, "ask-question", "Verify <untrusted> host fingerprint", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
        button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_HANDLED));
    QCOMPARE(g_mount_operation_get_choice(operation), 1);
    QTRY_VERIFY(!button->isVisible());

    reply = -1;
    g_signal_emit_by_name(operation, "ask-question", "Device disappeared", choices);
    QTRY_VERIFY(findItem(window->contentItem(), "text", QString("Trust test host")));
    button = findItem(window->contentItem(), "text", QString("Trust test host"));
    QTRY_VERIFY(button->isVisible());
    g_signal_emit_by_name(operation, "aborted");
    QTRY_VERIFY(!button->isVisible());
    QCOMPARE(reply, -1);

    g_signal_emit_by_name(operation, "ask-password", "Password", "user", "", G_ASK_PASSWORD_NEED_PASSWORD);
    auto *password = findItem(window->contentItem(), "placeholderText", QString("Password"));
    QVERIFY(password);
    QTRY_VERIFY(password->isVisible());
    password->setProperty("text", "temporary-secret");
    g_signal_emit_by_name(operation, "aborted");
    QTRY_VERIFY(!password->isVisible());
    QCOMPARE(password->property("text").toString(), QString());
    QCOMPARE(reply, -1);
    // Both aborts release the state, allowing the next real prompt to work.
    g_signal_emit_by_name(operation, "ask-password", "Password", "user", "", G_ASK_PASSWORD_NEED_PASSWORD);
    QTRY_VERIFY(password->isVisible());
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(reply, int(G_MOUNT_OPERATION_ABORTED));
}

void TestQmlViews::selectionAndVirtualDelegates()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QStringList names{QStringLiteral("selected-") + QString(160, QLatin1Char('a')) + ".txt",
                            "constructor", "toString", "__proto__"};
    for (const QString &name : names)
        tree.writeFile(name);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 4);
    for (const QString &name : names) {
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, name)));
        QCOMPARE(tab->property("selectionCount").toInt(), 1);
        QCOMPARE(invoke(tab, "selectedPaths").toStringList(), QStringList{tree.filePath(name)});
        QCOMPARE(invoke(tab, "selectedItems").toList().size(), 1);
        QVERIFY(QMetaObject::invokeMethod(tab, "toggleSelection", Q_ARG(QVariant, name)));
        QCOMPARE(tab->property("selectionCount").toInt(), 0);
        QVERIFY(invoke(tab, "selectedPaths").toStringList().isEmpty());
    }
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QCOMPARE(tab->property("selectionCount").toInt(), 4);
    QCOMPARE(invoke(tab, "selectedPaths").toStringList().size(), 4);
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(invoke(tab, "selectedPaths").toStringList().isEmpty());

    checkSelectedNameShown(tab, names.first(), names.at(1));
    if (QTest::currentTestFailed())
        return;
    checkListIconSizing(qobject_cast<QQuickWindow *>(window), tab, tree, names);
    if (QTest::currentTestFailed())
        return;
    checkDragPreviews(qobject_cast<QQuickWindow *>(window), tab, tree, names);
    if (QTest::currentTestFailed())
        return;

    TempTree photos;
    const QColor thumbnailColor("#31c983");
    QImage photo(80, 40, QImage::Format_RGB32);
    photo.fill(thumbnailColor);
    QVERIFY(photo.save(photos.filePath("photo.png")));
    photos.writeFile("other.txt");
    tab->setProperty("path", photos.path());
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    checkDragPreviews(qobject_cast<QQuickWindow *>(window), tab, photos,
                      {"photo.png", "other.txt"}, thumbnailColor);
    if (QTest::currentTestFailed())
        return;

    const QString selected = tree.filePath(names.first());
    auto *stars = engine.singletonInstance<StarredStore *>("Omanta", "StarredStore");
    auto *servers = engine.singletonInstance<ServerStore *>("Omanta", "ServerStore");
    QVERIFY(stars);
    QVERIFY(servers);
    stars->star({selected});
    const QString server = QStringLiteral("sftp://example.invalid/share");
    servers->add(server);
    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        tab->setProperty("path", tree.path());
        tab->setProperty("searchQuery", "selected");
        QTRY_VERIFY_WITH_TIMEOUT(!tab->property("searching").toBool()
            && window->property("visibleCount").toInt() == 1, 10000);
        QTRY_VERIFY(findFileRow(tab, selected));
        tab->setProperty("searchQuery", "");
        tab->setProperty("path", "starred:///");
        QTRY_COMPARE(window->property("visibleCount").toInt(), 1);
        QTRY_VERIFY(findFileRow(tab, selected));
        tab->setProperty("path", "network:///");
        QTRY_VERIFY(window->property("visibleCount").toInt() >= 1);
        QTRY_VERIFY(findFileRow(tab, server));
    }
    tab->setProperty("searchQuery", "");
    // Show-hidden is a setting (#3): the tab follows it, and a toggle in the
    // tab (Ctrl+H, the menus) writes it back for every tab and the next run.
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(settings);
    QCOMPARE(tab->property("showHidden").toBool(), false);
    settings->setShowHiddenFiles(true);
    QTRY_COMPARE(tab->property("showHidden").toBool(), true);
    tab->setProperty("showHidden", false);
    QCOMPARE(settings->showHiddenFiles(), false);
    settings->setShowHiddenFiles(true); // still following after its own write
    QTRY_COMPARE(tab->property("showHidden").toBool(), true);
    settings->setShowHiddenFiles(false);
    QTRY_COMPARE(tab->property("showHidden").toBool(), false);
    checkSidebarNarrowing(qobject_cast<QQuickWindow *>(window), settings);
    if (QTest::currentTestFailed())
        return;
    checkSortRemembered(window, tab, settings);
    if (QTest::currentTestFailed())
        return;
    checkDialogsCloseByMouse(qobject_cast<QQuickWindow *>(window));
    if (QTest::currentTestFailed())
        return;
    checkPathBarClickEdits(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkNewFolderButton(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkDisabledMenuItemsDim(qobject_cast<QQuickWindow *>(window), tab, tree.path());
    if (QTest::currentTestFailed())
        return;
    checkMountQuestion(qobject_cast<QQuickWindow *>(window));
    if (QTest::currentTestFailed())
        return;
    checkTrashFallback(engine, window, tab);
    if (QTest::currentTestFailed())
        return;
    checkLiveSelection(qobject_cast<QQuickWindow *>(window), tab,
                       engine.singletonInstance<Settings *>("Omanta", "Settings"));

}

void TestQmlViews::emptyTrashRefreshesOpenViews()
{
    if (qEnvironmentVariable("OMANTA_TEST_TRASH_SANDBOX") != QLatin1String("1")) {
        const QString bwrap = QStandardPaths::findExecutable("bwrap");
        if (bwrap.isEmpty() || !QFileInfo::exists("/usr/lib/gvfsd-trash"))
            QSKIP("The isolated Trash integration test requires bubblewrap and gvfs");

        // Empty Trash must never touch the developer's files. The child gets
        // a fresh filesystem, home, runtime directory and private D-Bus/GVfs.
        QProcess child;
        child.setProcessChannelMode(QProcess::MergedChannels);
        child.start(bwrap, {
            "--unshare-all", "--die-with-parent",
            "--ro-bind", "/usr", "/usr", "--ro-bind", "/etc", "/etc",
            "--symlink", "usr/bin", "/bin", "--symlink", "usr/lib", "/lib",
            "--symlink", "usr/lib", "/lib64", "--proc", "/proc", "--dev", "/dev",
            "--tmpfs", "/tmp", "--dir", "/omanta-test-home", "--dir", "/run/test",
            "--setenv", "HOME", "/omanta-test-home",
            "--setenv", "XDG_DATA_HOME", "/omanta-test-home/.local/share",
            "--setenv", "XDG_CONFIG_HOME", "/omanta-test-home/.config",
            "--setenv", "XDG_CACHE_HOME", "/omanta-test-home/.cache",
            "--setenv", "XDG_RUNTIME_DIR", "/run/test",
            "--setenv", "OMANTA_TEST_TRASH_SANDBOX", "1",
            "--setenv", "QT_QPA_PLATFORM", "offscreen",
            "--unsetenv", "QT_QPA_PLATFORMTHEME",
            "--unsetenv", "DISPLAY", "--unsetenv", "WAYLAND_DISPLAY",
            "--setenv", "QT_QUICK_BACKEND", "software",
            "--ro-bind", QCoreApplication::applicationFilePath(), "/test",
            "--chdir", "/omanta-test-home",
            "dbus-run-session", "--", "/test", "emptyTrashRefreshesOpenViews"
        });
        QVERIFY(child.waitForStarted());
        QVERIFY(child.waitForFinished(30000));
        const QByteArray output = child.readAll();
        if (child.exitStatus() != QProcess::NormalExit || child.exitCode() != 0)
            qWarning().noquote() << output;
        QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
                 output.right(2500).constData());
        return;
    }

    QCOMPARE(QDir::homePath(), QStringLiteral("/omanta-test-home"));
    QVERIFY(QDir().mkpath(QDir::homePath() + "/.local/share/Trash/files"));
    QVERIFY(QDir().mkpath(QDir::homePath() + "/.local/share/Trash/info"));
    // The original bug calls g_file_get_child(trash, "/") for the root's
    // attribute notification, then leaves the removal batch unfinished.
    g_log_set_always_fatal(G_LOG_LEVEL_CRITICAL);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(QStringLiteral("trash:///"));
    QList<QQuickWindow *> windows;
    for (QObject *child : application.children()) {
        if (auto *window = qobject_cast<QQuickWindow *>(child))
            windows << window;
    }
    QCOMPARE(windows.size(), 1);
    auto *window = windows.first();
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    auto *model = tab->findChild<DirectoryModel *>();
    QVERIFY(model);
    QTRY_VERIFY(!model->loading());
    QVERIFY2(model->errorMessage().isEmpty(), qPrintable(model->errorMessage()));
    QCOMPARE(model->count(), 0);
    QSignalSpy resets(model, &QAbstractItemModel::modelReset);
    auto *ops = engine.singletonInstance<FileOperations *>("Omanta", "FileOperations");
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(ops);
    QVERIFY(settings);
    QObject *confirmation = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->property("confirmText").toString() == QLatin1String("Empty Trash")) {
            confirmation = child;
            break;
        }
    }
    QVERIFY(confirmation);

    for (const QString &mode : {QStringLiteral("list"), QStringLiteral("icon"), QStringLiteral("tree")}) {
        settings->setUseTreeView(mode == QLatin1String("tree"));
        tab->setProperty("viewMode", mode == QLatin1String("icon") ? "icon" : "list");
        TempTree tree(TempTree::UnderHome);
        const QString first = tree.writeFile("first.txt");
        const QString second = tree.writeFile("with spaces.txt");
        tree.writeFile("folder/child.txt");
        ops->trash({first, second, tree.filePath("folder")});
        QTRY_VERIFY(!ops->busy());
        QVERIFY2(ops->lastError().isEmpty(), qPrintable(ops->lastError()));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 3);

        QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
        QCOMPARE(tab->property("selectionCount").toInt(), 3);
        QVERIFY(QMetaObject::invokeMethod(confirmation, "open"));
        QTRY_VERIFY(confirmation->property("visible").toBool());
        auto *button = findItem(window->contentItem(), "text", QStringLiteral("Empty Trash"));
        QVERIFY(button);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
            button->mapToScene(QPointF(button->width() / 2, button->height() / 2)).toPoint());
        QTRY_VERIFY(!confirmation->property("visible").toBool());
        QTRY_VERIFY(!ops->busy());
        QVERIFY2(ops->lastError().isEmpty(), qPrintable(ops->lastError()));
        QTRY_COMPARE(model->count(), 0);
        QTRY_COMPARE(window->property("visibleCount").toInt(), 0);
        QCOMPARE(tab->property("path").toString(), QStringLiteral("trash:///"));
        QTRY_COMPARE(tab->property("selectionCount").toInt(), 0);
        QCOMPARE(tab->property("statusText").toString(), QStringLiteral("0 items"));
        QCOMPARE(resets.count(), 0);
    }
}

// The file chooser window as the portal creates it: a request in, exactly
// one answer out. Dimmed (ruled-out) files cannot be picked; Save offers the
// suggested name and answers with a path in the folder being viewed.
static QVariant plain(const QVariant &value)
{
    return value.metaType() == QMetaType::fromType<QJSValue>()
        ? value.value<QJSValue>().toVariant() : value;
}

static bool dims(QObject *pane, const QString &name, const QString &type)
{
    QVariant result;
    QMetaObject::invokeMethod(pane, "pickerDims", Q_RETURN_ARG(QVariant, result),
                              Q_ARG(QVariant, name), Q_ARG(QVariant, type), Q_ARG(QVariant, false));
    return result.toBool();
}

static QObject *createPicker(QQmlEngine &engine, const QVariantMap &request)
{
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/qt/qml/Omanta/qml/FilePicker.qml")));
    if (component.isError()) {
        qWarning() << component.errors();
        return nullptr;
    }
    QObject *window = component.createWithInitialProperties({ { QStringLiteral("request"), request } });
    if (window)
        QQmlEngine::setObjectOwnership(window, QQmlEngine::CppOwnership);
    return window;
}

void TestQmlViews::filePickerAnswers()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"
                                            "|ReferenceError|Binding loop"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString image = tree.writeFile("beach.jpg");
    tree.writeFile("notes.txt");
    QVERIFY(QDir().mkpath(tree.filePath("scans")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    const QVariantList images{ QVariantMap{
        { "name", "Images" },
        { "rules", QVariantList{ QVariantMap{ { "type", 0u }, { "pattern", "*.jpg" } } } } } };

    // ---- open: one file, through the Images filter
    std::unique_ptr<QObject> open(createPicker(engine, {
        { "mode", "open" }, { "title", "Open Image" }, { "appName", "Test App" },
        { "filters", images }, { "filterIndex", 0 }, { "folder", tree.path() } }));
    QVERIFY(open);
    QCOMPARE(open->property("title").toString(), QStringLiteral("Open Image — Test App"));
    auto *pane = open->findChild<QQuickItem *>(QStringLiteral("pickerPane"));
    QVERIFY(pane);
    QTRY_COMPARE(pane->property("files").value<QObject *>()->property("count").toInt(), 3);
    QSignalSpy finished(open.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));

    QVERIFY(dims(pane, "notes.txt", "text/plain"));
    QVERIFY(!dims(pane, "beach.jpg", "image/jpeg"));

    // Every column on, in a list squeezed beside the preview: the names keep
    // their room and the columns that do not fit drop off the right. The bug
    // this guards handed Name a negative width and showed no names at all.
    auto *settings = engine.singletonInstance<Settings *>("Omanta", "Settings");
    QVERIFY(settings);
    const QStringList everyColumn{ "name", "size", "type", "owner", "group", "permissions",
                                   "modified", "created", "accessed" };
    settings->setListVisibleColumns(everyColumn);
    QQuickItem *list = nullptr;
    for (QQuickItem *item : pane->findChildren<QQuickItem *>())
        if (item->property("shownColumns").isValid())
            list = item;
    QVERIFY(list);
    QTRY_COMPARE(list->property("listColumns").toStringList(), everyColumn);
    const QStringList shown = plain(list->property("shownColumns")).toStringList();
    QVERIFY(shown.size() < everyColumn.size());
    QCOMPARE(shown.first(), QStringLiteral("name"));
    QCOMPARE(shown, everyColumn.mid(0, shown.size()));
    QVERIFY(list->width() - 20 - list->property("fixedWidth").toReal()
            >= list->property("minNameWidth").toReal());
    QVERIFY(QMetaObject::invokeMethod(pane, "selectOnly", Q_ARG(QVariant, "notes.txt")));
    QTRY_COMPARE(plain(open->property("selectedRows")).toList().size(), 1);
    QVERIFY(!open->property("acceptEnabled").toBool()); // ruled out by the filter
    QVERIFY(QMetaObject::invokeMethod(pane, "selectOnly", Q_ARG(QVariant, "beach.jpg")));
    QTRY_VERIFY(open->property("acceptEnabled").toBool());
    QCOMPARE(open->property("acceptText").toString(), QStringLiteral("Open"));
    QVERIFY(QMetaObject::invokeMethod(open.get(), "accept"));
    QCOMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).toBool(), true);
    QCOMPARE(plain(finished.at(0).at(1)).toStringList(), QStringList{ image });
    QCOMPARE(finished.at(0).at(2).toInt(), 0);
    // Closing after the answer must not answer again.
    QVERIFY(QMetaObject::invokeMethod(open.get(), "close"));
    QCOMPARE(finished.count(), 1);

    // ---- save: the suggested name, in the folder being viewed
    std::unique_ptr<QObject> save(createPicker(engine, {
        { "mode", "save" }, { "currentName", "report.pdf" }, { "folder", tree.path() } }));
    QVERIFY(save);
    QSignalSpy saved(save.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QTRY_VERIFY(save->property("acceptEnabled").toBool());
    QCOMPARE(save->property("acceptText").toString(), QStringLiteral("Save"));
    QVERIFY(QMetaObject::invokeMethod(save.get(), "accept"));
    QCOMPARE(saved.count(), 1);
    QCOMPARE(plain(saved.at(0).at(1)).toStringList(),
             QStringList{ tree.filePath("report.pdf") });

    // ---- folder: nothing selected answers with the folder being viewed
    std::unique_ptr<QObject> folder(createPicker(engine, {
        { "mode", "open" }, { "directory", true }, { "folder", tree.path() } }));
    QVERIFY(folder);
    pane = folder->findChild<QQuickItem *>(QStringLiteral("pickerPane"));
    QTRY_COMPARE(pane->property("files").value<QObject *>()->property("count").toInt(), 1); // files hidden
    QSignalSpy chosen(folder.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QVERIFY(QMetaObject::invokeMethod(folder.get(), "accept"));
    QCOMPARE(chosen.count(), 1);
    QCOMPARE(plain(chosen.at(0).at(1)).toStringList(), QStringList{ tree.path() });

    // ---- cancel by closing the window
    std::unique_ptr<QObject> dismissed(createPicker(engine, { { "mode", "open" }, { "folder", tree.path() } }));
    QVERIFY(dismissed);
    QSignalSpy cancelled(dismissed.get(), SIGNAL(finished(bool,QVariant,int,QVariant)));
    QVERIFY(QMetaObject::invokeMethod(dismissed.get(), "close"));
    QCOMPARE(cancelled.count(), 1);
    QCOMPARE(cancelled.at(0).at(0).toBool(), false);
}

QTEST_MAIN(TestQmlViews)
// Copy, then paste: the copied files stay on the clipboard, so they can be
// pasted again (into another folder, or here as a second copy). Only a cut is
// used up by its paste. The bug this guards cleared the clipboard after every
// paste, because paste() passed "from a cut" as true unconditionally.
void TestQmlViews::pasteKeepsCopiedFilesOnClipboard()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString copied = tree.writeFile("source/copied.txt");
    const QString cut = tree.writeFile("source/cut.txt");
    QVERIFY(QDir().mkpath(tree.filePath("target")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("target"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *clipboard = engine.singletonInstance<Clipboard *>("Omanta", "Clipboard");
    auto *operations = engine.singletonInstance<QObject *>("Omanta", "FileOperations");
    QVERIFY(clipboard);
    QVERIFY(operations);

    clipboard->copyFiles({copied});
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/copied.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(QFileInfo::exists(copied));
    QCOMPARE(clipboard->paths(), QStringList{copied});
    QVERIFY(!clipboard->isCut());

    // A second paste of the same copy lands too. The name is taken now, so
    // it waits on the conflict dialog; answer Keep both, as a person would.
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(window->property("pendingTransfer").value<QJSValue>().isObject());
    QVERIFY(QMetaObject::invokeMethod(window, "performTransfer",
                                      Q_ARG(QVariant, int(FileOperations::RenameNew))));
    QTRY_COMPARE(QDir(tree.filePath("target")).entryList(QDir::Files).size(), 2);
    QTRY_VERIFY(!operations->property("busy").toBool());
    QCOMPARE(clipboard->paths(), QStringList{copied});

    clipboard->cutFiles({cut});
    // Reported by email 2026-09-27: a cut looked like a copy until the paste.
    // Cut files are dimmed in both views; a copied one never is.
    QVERIFY(clipboard->isCutPath(cut));
    QVERIFY(!clipboard->isCutPath(copied));
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    const auto dimmed = [tab](const QString &path) {
        QQuickItem *delegate = findFileRow(tab, path);
        if (!delegate)
            return -1;
        for (QQuickItem *child : delegate->childItems()) {
            if (qFuzzyCompare(child->opacity(), 0.5))
                return 1;
        }
        return 0;
    };
    tab->setProperty("path", tree.filePath("source"));
    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        QTRY_COMPARE(dimmed(cut), 1);
        QTRY_COMPARE(dimmed(copied), 0);
    }
    tab->setProperty("path", tree.filePath("target"));
    QTRY_COMPARE(tab->property("path").toString(), tree.filePath("target"));
    QVERIFY(QMetaObject::invokeMethod(window, "paste"));
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/cut.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(!QFileInfo::exists(cut));
    QVERIFY(clipboard->paths().isEmpty());
    QVERIFY(!clipboard->isCutPath(cut));
}

// "Move to…" / "Copy to…": the picked folder feeds the same
// transfer flow as paste, clash check included.
void TestQmlViews::moveAndCopyToPickedFolder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString moved = tree.writeFile("source/moved.txt");
    const QString copied = tree.writeFile("source/copied.txt");
    const QString target = tree.filePath("target");
    QVERIFY(QDir().mkpath(target));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("source"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *operations = engine.singletonInstance<QObject *>("Omanta", "FileOperations");
    QVERIFY(operations);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, moved));
    QTRY_VERIFY(findFileRow(tab, copied));

    QObject *picker = nullptr;
    const auto pickerLabelled = [&](const QString &label) {
        for (QObject *child : window->findChildren<QObject *>()) {
            if (child->property("acceptLabel").toString() == label)
                return child;
        }
        return static_cast<QObject *>(nullptr);
    };
    const auto pick = [&](const QString &name, bool isMove) {
        QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, name)));
        QVERIFY(QMetaObject::invokeMethod(window, "transferSelectedTo", Q_ARG(QVariant, isMove)));
        QTRY_VERIFY((picker = pickerLabelled(isMove ? QStringLiteral("Move Here")
                                                    : QStringLiteral("Copy Here"))));
        QTRY_VERIFY(picker->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(picker, "picked", Q_ARG(QString, target)));
    };

    pick(QStringLiteral("moved.txt"), true);
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/moved.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(!QFileInfo::exists(moved));

    pick(QStringLiteral("copied.txt"), false);
    QTRY_VERIFY(QFileInfo::exists(tree.filePath("target/copied.txt")));
    QTRY_VERIFY(!operations->property("busy").toBool());
    QVERIFY(QFileInfo::exists(copied));

    // Copying it again clashes, so it waits on the conflict dialog like a
    // paste would; Keep both lands a second copy.
    pick(QStringLiteral("copied.txt"), false);
    QTRY_VERIFY(window->property("pendingTransfer").value<QJSValue>().isObject());
    QVERIFY(QMetaObject::invokeMethod(window, "performTransfer",
                                      Q_ARG(QVariant, int(FileOperations::RenameNew))));
    QTRY_COMPARE(QDir(target).entryList(QDir::Files).size(), 3);
    QTRY_VERIFY(!operations->property("busy").toBool());
}

// "Copy Path": the selected items' paths as plain text, one per line,
// in the order the view shows them.
void TestQmlViews::copyPathPutsSelectionOnClipboard()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString first = tree.writeFile("source/a file.txt");
    const QString second = tree.writeFile("source/b.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("source"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, first));
    QTRY_VERIFY(findFileRow(tab, second));

    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);
    const auto copyPathEntry = [menu]() -> QQuickItem * {
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->property("text").toString() == QLatin1String("Copy Path"))
                return item;
        }
        return nullptr;
    };
    const auto copyPath = [&]() {
        QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
        QTRY_VERIFY(menu->property("opened").toBool());
        QQuickItem *entry = copyPathEntry();
        QVERIFY(entry);
        QVERIFY(entry->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(entry, "click"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    };

    QGuiApplication::clipboard()->clear();
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("a file.txt"))));
    copyPath();
    QCOMPARE(QGuiApplication::clipboard()->text(), first);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    copyPath();
    QCOMPARE(QGuiApplication::clipboard()->text(), first + QLatin1Char('\n') + second);

    // Nothing selected: the entry is there but off.
    QVERIFY(QMetaObject::invokeMethod(tab, "clearSelection"));
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());
    QQuickItem *entry = copyPathEntry();
    QVERIFY(entry);
    QVERIFY(!entry->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(menu, "close"));
}

// crow-files: menus.toml rearranges the real context menu: an item hidden,
// one moved and renamed, two grouped in a submenu, and the owner's own
// command, which runs on the filtered selection only. Taking the lines out
// brings omanta's menu straight back.
void TestQmlViews::crowMenusRearrangeTheContextMenu()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString menusFile = qEnvironmentVariable("CROW_MENUS_FILE");
    QVERIFY2(!menusFile.isEmpty(), "CROW_MENUS_FILE is set by crow/CMakeLists.txt");
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString a = tree.writeFile("work/a.txt");
    const QString b = tree.writeFile("work/b.txt");
    tree.writeFile("work/c.jpg");
    const QString out = config.filePath("ran.txt");

    const auto writeMenus = [&](const QByteArray &text) {
        QFile f(menusFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    };
    // The command, as the owner would type it in a TOML literal string:
    //   sh -c 'printf "%s\n" "$@" > OUT' sh %f
    const QByteArray command = "sh -c 'printf \"%s\\n\" \"$@\" > " + out.toUtf8() + "' sh %f";
    writeMenus("[[menu.file.items]]\nbuiltin = \"copy-path\"\nhidden = true\n\n"
               "[[menu.file.items]]\nbuiltin = \"paste\"\nafter = \"open\"\nlabel = \"Paste Here\"\n\n"
               "[[menu.file.items]]\nsubmenu = \"Send\"\nitems = [ { builtin = \"move-to\" }, { builtin = \"copy-to\" } ]\n\n"
               "[[menu.file.items]]\nlabel = \"Record names\"\ncommand = '''" + command + "'''\n"
               "when = { extension = \"txt\" }\n");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    auto *menus = platform.property("crowMenus").value<QObject *>();
    QVERIFY(menus);
    auto cleanUp = qScopeGuard([&] { writeMenus(""); });
    // An engine made by an earlier test picks the file up after the
    // watcher's short pause.
    QTest::qWait(400);
    QVERIFY2(menus->property("problem").toString().isEmpty(), qPrintable(menus->property("problem").toString()));
    application.openWindow(tree.filePath("work"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, a));
    QTRY_VERIFY(findFileRow(tab, b));
    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);

    // The shown entries' texts, top level (separators as "|").
    const auto entries = [menu]() {
        QStringList texts;
        QList<QQuickItem *> items;
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (!item || !item->isVisible() || item->height() == 0)
                continue;
            const QVariant text = item->property("text");
            texts << (text.isValid() ? text.toString() : QStringLiteral("|"));
            items << item;
        }
        return std::make_pair(texts, items);
    };
    const auto openMenu = [&]() {
        QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
        QTRY_VERIFY(menu->property("opened").toBool());
    };
    const auto closeMenu = [&]() {
        QVERIFY(QMetaObject::invokeMethod(menu, "close"));
        QTRY_VERIFY(!menu->property("visible").toBool());
    };

    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    openMenu();
    const auto [texts, items] = entries();
    const QString all = texts.join(QLatin1String(", "));
    QVERIFY2(texts.size() > 5, qPrintable(all));
    QCOMPARE(texts.at(0), QStringLiteral("Open"));
    QCOMPARE(texts.at(1), QStringLiteral("Paste Here"));
    QVERIFY2(!texts.contains(QStringLiteral("Copy Path")), qPrintable(all));
    QVERIFY2(!texts.contains(QStringLiteral("Move to…")), qPrintable(all));
    QVERIFY2(texts.contains(QStringLiteral("Send")), qPrintable(all));
    for (qsizetype i = 1; i < texts.size(); ++i)
        QVERIFY2(!(texts.at(i) == QLatin1String("|") && texts.at(i - 1) == QLatin1String("|")), qPrintable(all));
    QVERIFY2(texts.first() != QLatin1String("|") && texts.last() != QLatin1String("|"), qPrintable(all));
    const qsizetype at = texts.indexOf(QStringLiteral("Record names"));
    QVERIFY2(at >= 0, qPrintable(all));
    // Run it: only the two .txt files, not the .jpg.
    QVERIFY(QMetaObject::invokeMethod(items.at(at), "click"));
    QTRY_VERIFY([&] {
        QFile f(out);
        return f.open(QIODevice::ReadOnly) && f.readAll() == (a + QLatin1Char('\n') + b + QLatin1Char('\n')).toUtf8();
    }());
    QTRY_VERIFY(!menu->property("visible").toBool());

    // Reopening reorders in place: an item that stays in the menu is never
    // taken out and put back (on the GPU renderer that blanks its text the
    // moment the hover highlight touches it).
    QSignalSpy reparented(items.at(0), &QQuickItem::parentChanged);
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("c.jpg"))));
    openMenu();
    QCOMPARE(entries().first.at(0), QStringLiteral("Open"));
    QCOMPARE(reparented.count(), 0);

    // Only the .jpg selected: the filtered command isn't offered.
    QVERIFY(!entries().first.contains(QStringLiteral("Record names")));
    closeMenu();

    // Taking the lines out restores omanta's menu exactly.
    writeMenus("");
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QTest::qWait(300); // the file watcher's pause
    openMenu();
    const QStringList restored = entries().first;
    const QString again = restored.join(QLatin1String(", "));
    QCOMPARE(restored.at(1), QStringLiteral("Open With"));
    QVERIFY2(restored.indexOf(QStringLiteral("Copy Path")) == restored.indexOf(QStringLiteral("Copy")) + 1, qPrintable(again));
    QVERIFY2(restored.indexOf(QStringLiteral("Paste")) == restored.indexOf(QStringLiteral("Copy Path")) + 1, qPrintable(again));
    QVERIFY2(restored.indexOf(QStringLiteral("Move to…")) == restored.indexOf(QStringLiteral("Paste")) + 1, qPrintable(again));
    QVERIFY(!restored.contains(QStringLiteral("Send")));
    QVERIFY(!restored.contains(QStringLiteral("Record names")));
    closeMenu();
}

// crow-files: GitHub projects (phase 7 step 3), end to end in a real window:
// a stand-in shows the cloud, its right-click menu offers Download from
// GitHub, and choosing it downloads the project in place (a stand-in gh
// copying a local project) and reports in the status line.
void TestQmlViews::crowGithubDownloadFromTheMenu()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString githubFile = qEnvironmentVariable("CROW_GITHUB_FILE");
    QVERIFY2(!githubFile.isEmpty(), "CROW_GITHUB_FILE is set by crow/CMakeLists.txt");
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());

    // A local project to download, and the GitHub folder with its stand-in.
    const auto git = [](const QString &dir, const QStringList &args) {
        QProcess p;
        p.setWorkingDirectory(dir);
        p.start(QStringLiteral("git"), QStringList { "-c", "user.name=t", "-c", "user.email=t@t" } + args);
        return p.waitForFinished(30000) && p.exitCode() == 0;
    };
    tree.writeFile("seed/main.c");
    QVERIFY(git(tree.filePath("seed"), { "init", "--quiet", "-b", "main" }));
    QVERIFY(git(tree.filePath("seed"), { "add", "." }));
    QVERIFY(git(tree.filePath("seed"), { "commit", "--quiet", "-m", "first" }));
    QVERIFY(git(tree.path(), { "clone", "--quiet", "--bare", "seed", "remote.git" }));
    const QString root = tree.filePath("GitHub");
    const QString standIn = root + QStringLiteral("/Omarchy/proj");
    QDir().mkpath(standIn);
    {
        QFile f(standIn + QStringLiteral("/.crow-github"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("repo = \"me/proj\"\n");
    }
    const QString gh = tree.filePath("gh");
    QVERIFY(QFile::copy(QStringLiteral(CROW_FAKE_GH), gh));
    QFile::setPermissions(gh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    qputenv("CROW_GH", gh.toUtf8());
    qputenv("FAKE_GH_BARE", tree.filePath("remote.git").toUtf8());
    qputenv("CROW_GITHUB_BIN", CROW_GITHUB_BIN);
    const auto writeGithub = [&](const QByteArray &text) {
        QFile f(githubFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
    };
    auto cleanUp = qScopeGuard([&] { writeGithub(""); });
    writeGithub("root = \"" + root.toUtf8() + "\"\nenabled = true\n");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    auto *control = platform.property("crowControl").value<QObject *>();
    QVERIFY(control);
    auto *github = control->property("github").value<QObject *>();
    QVERIFY(github);
    QTRY_VERIFY(github->property("enabled").toBool()); // an earlier test's feature object reloads the file

    application.openWindow(root + QStringLiteral("/Omarchy"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, standIn));
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    // The cloud: the model marks the stand-in (checked off the UI thread).
    const auto kind = [tab] {
        QVariant items;
        QMetaObject::invokeMethod(tab, "crowSelection", Q_RETURN_ARG(QVariant, items));
        const QVariantList list = items.toList();
        return list.size() == 1 ? list.first().toMap().value(QStringLiteral("github")).toString() : QString();
    };
    QTRY_COMPARE(kind(), QStringLiteral("standin"));

    QObject *menu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
    }
    QVERIFY(menu);
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());
    QStringList texts;
    QList<QQuickItem *> items;
    for (int i = 0; i < menu->property("count").toInt(); ++i) {
        QQuickItem *item = nullptr;
        QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
        if (!item || !item->isVisible() || item->height() == 0)
            continue;
        const QVariant text = item->property("text");
        texts << (text.isValid() ? text.toString() : QStringLiteral("|"));
        items << item;
    }
    const QString all = texts.join(QLatin1String(", "));
    QVERIFY2(texts.contains(QStringLiteral("Open on GitHub")), qPrintable(all));
    QVERIFY2(!texts.contains(QStringLiteral("Remove Download (Keep on GitHub)")), qPrintable(all));
    const qsizetype at = texts.indexOf(QStringLiteral("Download from GitHub"));
    QVERIFY2(at >= 0, qPrintable(all));
    // Every label shows in full: the menu is as wide as its widest item.
    for (QQuickItem *item : items)
        QTRY_VERIFY2(item->width() >= item->implicitWidth(), qPrintable(item->property("text").toString()));
    QVERIFY(QMetaObject::invokeMethod(items.at(at), "click"));

    // Downloaded in place; the status line says so; the cloud goes.
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(standIn + QStringLiteral("/main.c")), 15000);
    QTRY_COMPARE(window->property("flashText").toString(), QStringLiteral("Downloaded 1 project."));
    QVERIFY(!QFile::exists(standIn + QStringLiteral("/.crow-github")));
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QTRY_COMPARE(kind(), QStringLiteral("project"));

    // Make Public: offered from the service's notes, and only ever after a
    // question that names the project and gives its link.
    {
        const QString cache = QFileInfo(qEnvironmentVariable("CROW_GITHUB_STATE")).absolutePath()
                              + QStringLiteral("/github-projects.json");
        QFile f(cache);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"" + QDir::cleanPath(standIn).toUtf8()
                + "\":{\"repo\":\"me/proj\",\"url\":\"https://github.com/me/proj\",\"private\":true,\"archived\":false}}");
    }
    auto removeCache = qScopeGuard([] {
        QFile::remove(QFileInfo(qEnvironmentVariable("CROW_GITHUB_STATE")).absolutePath() + QStringLiteral("/github-projects.json"));
    });
    QVERIFY(QMetaObject::invokeMethod(github, "readStatus"));
    QQuickItem *makePublic = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(([&] {
        QMetaObject::invokeMethod(menu, "close");
        QMetaObject::invokeMethod(menu, "popup");
        for (int i = 0; i < menu->property("count").toInt(); ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->property("text").toString() == QStringLiteral("Make Public on GitHub…"))
                makePublic = item;
        }
        return makePublic != nullptr;
    }()), 5000);
    QObject *confirm = nullptr;
    for (QObject *child : window->findChildren<QObject *>())
        if (child->objectName() == QLatin1String("crowCommandConfirm"))
            confirm = child;
    QVERIFY(confirm);
    QFile::remove(tree.filePath("calls.log"));
    QVERIFY(QMetaObject::invokeMethod(makePublic, "click"));
    QTRY_VERIFY(confirm->property("opened").toBool());
    QVERIFY(confirm->property("message").toString().contains(QStringLiteral("https://github.com/me/proj")));
    QCOMPARE(confirm->property("confirmText").toString(), QStringLiteral("Make Public"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "close"));
    QTRY_VERIFY(!confirm->property("opened").toBool());
    QTest::qWait(300);
    QVERIFY(!QFile::exists(tree.filePath("calls.log")));   // cancelled: nothing sent

    // Rename on GitHub…: the name first (starting from the current one), then
    // the question with the new address, then the folder follows.
    QQuickItem *rename = nullptr;
    QMetaObject::invokeMethod(menu, "popup");
    QTRY_VERIFY(menu->property("opened").toBool());
    for (int i = 0; i < menu->property("count").toInt(); ++i) {
        QQuickItem *item = nullptr;
        QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
        if (item && item->property("text").toString() == QStringLiteral("Rename on GitHub…"))
            rename = item;
    }
    QVERIFY(rename);
    QObject *ask = nullptr;
    for (QObject *child : window->findChildren<QObject *>())
        if (child->objectName() == QLatin1String("crowAskPrompt"))
            ask = child;
    QVERIFY(ask);
    QVERIFY(QMetaObject::invokeMethod(rename, "click"));
    QTRY_VERIFY(ask->property("opened").toBool());
    QCOMPARE(ask->property("initialText").toString(), QStringLiteral("proj"));
    QVERIFY(QMetaObject::invokeMethod(ask, "accepted_", Q_ARG(QString, QStringLiteral("proj2"))));
    QVERIFY(QMetaObject::invokeMethod(ask, "close"));
    QTRY_VERIFY(confirm->property("opened").toBool());
    QVERIFY2(confirm->property("message").toString().contains(QStringLiteral("https://github.com/me/proj2")),
             qPrintable(confirm->property("message").toString()));
    QCOMPARE(confirm->property("confirmText").toString(), QStringLiteral("Rename"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "confirmed"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "close"));
    const QString renamed = root + QStringLiteral("/Omarchy/proj2");
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(renamed + QStringLiteral("/main.c")), 15000);
    QVERIFY(!QFileInfo::exists(standIn));
    QTRY_VERIFY(window->property("flashText").toString().startsWith(QStringLiteral("Renamed to proj2")));

    qunsetenv("CROW_GH");
    qunsetenv("FAKE_GH_BARE");
    qunsetenv("CROW_GITHUB_BIN");
}

// crow-files: the sidebar and tab menus follow menus.toml too (phase 4 step
// 2): an item moved and renamed, one hidden, and a command that gets the
// entry's or tab's folder.
void TestQmlViews::crowMenusArrangeTheSidebarAndTabMenus()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString menusFile = qEnvironmentVariable("CROW_MENUS_FILE");
    QVERIFY(!menusFile.isEmpty());
    auto cleanup = qScopeGuard([&] { QFile::remove(menusFile); });
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString work = QFileInfo(tree.writeFile("work/a.txt")).absolutePath();
    const QString sub = QFileInfo(tree.writeFile("work/sub/b.txt")).absolutePath();
    const QString out = config.filePath("ran.txt");
    const QByteArray record = "sh -c 'printf \"%s\\n\" \"$@\" > " + out.toUtf8() + "' sh %f";
    {
        QFile f(menusFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[[menu.tab.items]]\nbuiltin = \"copy-location\"\nhidden = true\n\n"
                "[[menu.tab.items]]\nbuiltin = \"close-tab\"\nafter = \"new-tab\"\n\n"
                "[[menu.tab.items]]\nlabel = \"Record tab\"\ncommand = '''" + record + "'''\n\n"
                "[[menu.sidebar.items]]\nbuiltin = \"remove-bookmark\"\nbefore = \"open-in-new-tab\"\nlabel = \"Unbookmark\"\n\n"
                "[[menu.sidebar.items]]\nlabel = \"Record entry\"\ncommand = '''" + record + "'''\n"
                "when = { section = \"bookmarks\" }\n");
    }
    QTest::qWait(400); // an earlier test's menus may still be loaded: the file watcher's pause

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    auto *menus = platform.property("crowMenus").value<QObject *>();
    QVERIFY(menus);
    QTRY_VERIFY2(menus->property("problem").toString().isEmpty(), qPrintable(menus->property("problem").toString()));
    application.openWindow(work);
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    QObject *tabMenu = nullptr;
    QObject *rowMenu = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("tabMenu"))
            tabMenu = child;
        else if (child->objectName() == QLatin1String("sidebarRowMenu"))
            rowMenu = child;
    }
    QVERIFY(tabMenu);
    QVERIFY(rowMenu);

    const auto shown = [](QObject *menu) {
        QStringList texts;
        QList<QQuickItem *> items;
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (!item || !item->isVisible() || item->height() == 0)
                continue;
            const QVariant text = item->property("text");
            texts << (text.isValid() ? text.toString() : QStringLiteral("|"));
            items << item;
        }
        return std::make_pair(texts, items);
    };
    const auto readOut = [&] {
        QFile f(out);
        return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
    };

    // The tab menu, on the second tab.
    QVERIFY(QMetaObject::invokeMethod(window, "addTab", Q_ARG(QVariant, sub), Q_ARG(QVariant, QString())));
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QVERIFY(QMetaObject::invokeMethod(tabMenu, "openFor", Q_ARG(QVariant, 1)));
    QTRY_VERIFY(tabMenu->property("opened").toBool());
    auto [texts, items] = shown(tabMenu);
    QCOMPARE(texts, (QStringList { QStringLiteral("New Tab"), QStringLiteral("Close Tab"), QStringLiteral("|"),
                                   QStringLiteral("Reload"), QStringLiteral("|"), QStringLiteral("Close Other Tabs"),
                                   QStringLiteral("Close Tabs to the Right"), QStringLiteral("Record tab") }));
    QVERIFY(QMetaObject::invokeMethod(items.last(), "click"));
    QTRY_COMPARE(readOut(), sub + QLatin1Char('\n'));
    QTRY_VERIFY(!tabMenu->property("visible").toBool());
    // Close Other Tabs, from the second tab: the first goes.
    QVERIFY(QMetaObject::invokeMethod(tabMenu, "openFor", Q_ARG(QVariant, 1)));
    QTRY_VERIFY(tabMenu->property("opened").toBool());
    std::tie(texts, items) = shown(tabMenu);
    QVERIFY(QMetaObject::invokeMethod(items.at(texts.indexOf(QStringLiteral("Close Other Tabs"))), "click"));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    QTRY_COMPARE(window->property("currentPath").toString(), sub);

    // The sidebar menu, on a bookmark, then on a place.
    QFile::remove(out);
    rowMenu->setProperty("rowLocation", work);
    rowMenu->setProperty("rowSection", QStringLiteral("Bookmarks"));
    QVERIFY(QMetaObject::invokeMethod(rowMenu, "popup"));
    QTRY_VERIFY(rowMenu->property("opened").toBool());
    std::tie(texts, items) = shown(rowMenu);
    QCOMPARE(texts, (QStringList { QStringLiteral("Unbookmark"), QStringLiteral("Open in New Tab"),
                                   QStringLiteral("Reorder Bookmarks"), QStringLiteral("Record entry") }));
    QVERIFY(QMetaObject::invokeMethod(items.last(), "click"));
    QTRY_COMPARE(readOut(), work + QLatin1Char('\n'));
    QTRY_VERIFY(!rowMenu->property("visible").toBool());
    rowMenu->setProperty("rowSection", QStringLiteral("Places"));
    QVERIFY(QMetaObject::invokeMethod(rowMenu, "popup"));
    QTRY_VERIFY(rowMenu->property("opened").toBool());
    QCOMPARE(shown(rowMenu).first, QStringList { QStringLiteral("Open in New Tab") });
    QVERIFY(QMetaObject::invokeMethod(rowMenu, "close"));
    QTRY_VERIFY(!rowMenu->property("visible").toBool());
}

// crow-files: sidebar.toml (phase 5 step 1) in the real sidebar: an entry
// renamed, one hidden, a folder of the owner's in a new section whose header
// folds it away, and a click on that folder opening it.
void TestQmlViews::crowSidebarFollowsSidebarToml()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString sidebarFile = qEnvironmentVariable("CROW_SIDEBAR_FILE");
    QVERIFY(!sidebarFile.isEmpty());
    auto cleanup = qScopeGuard([&] {
        QFile::remove(sidebarFile);
        QFile::remove(sidebarFile + QStringLiteral(".folded"));
    });
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString album = QFileInfo(tree.writeFile("album/a.txt")).absolutePath();
    {
        QFile f(sidebarFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[[section]]\nid = \"cloud\"\nname = \"Cloud\"\n\n"
                "[[entry]]\nmatch = \"trash\"\nname = \"Bin\"\n\n"
                "[[entry]]\nmatch = \"recent\"\nhidden = true\n\n"
                "[[entry]]\npath = \"" + album.toUtf8() + "\"\nname = \"Album Pics\"\nsection = \"cloud\"\n");
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    auto *layout = platform.property("crowSidebar").value<QObject *>();
    QVERIFY(layout);
    // An earlier test may have left the shared layer on an older file.
    QTRY_VERIFY2(layout->property("problem").toString().isEmpty(), qPrintable(layout->property("problem").toString()));
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QQuickItem *sidebar = nullptr;
    const std::function<QQuickItem *(QQuickItem *)> findSidebar = [&](QQuickItem *item) -> QQuickItem * {
        if (item->property("placesCount").isValid())
            return item;
        for (QQuickItem *child : item->childItems())
            if (auto *found = findSidebar(child))
                return found;
        return nullptr;
    };
    sidebar = findSidebar(window->contentItem());
    QVERIFY(sidebar);

    const auto row = [&](const QString &name) { return findItem(sidebar, "name", name); };
    QTRY_VERIFY(row(QStringLiteral("Album Pics")));
    QTRY_VERIFY(row(QStringLiteral("Bin")));
    QVERIFY(!row(QStringLiteral("Trash")));
    QVERIFY(!row(QStringLiteral("Recent")));
    QVERIFY(row(QStringLiteral("Home")));
    // The new section comes first, under its header.
    QQuickItem *pics = row(QStringLiteral("Album Pics"));
    QQuickItem *home = row(QStringLiteral("Home"));
    QVERIFY(pics->mapToScene({}).y() < home->mapToScene({}).y());
    QCOMPARE(pics->property("sourceRow").toInt(), -1);
    QQuickItem *header = findItem(sidebar, "section", QStringLiteral("cloud"));
    QVERIFY(header);
    QCOMPARE(header->objectName(), QStringLiteral("crowSectionHeader"));
    QVERIFY(header->height() > 0);

    // A click on the owner's folder opens it.
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    const auto centre = [](QQuickItem *item) {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    };
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(pics));
    QTRY_COMPARE(window->property("currentPath").toString(), album);

    // Clicking the header folds the section away, and again brings it back.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(header));
    QTRY_VERIFY(!row(QStringLiteral("Album Pics"))->isVisible());
    QVERIFY(row(QStringLiteral("Home"))->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(findItem(sidebar, "section", QStringLiteral("cloud"))));
    QTRY_VERIFY(row(QStringLiteral("Album Pics"))->isVisible());

    // A saved search (phase 5 step 2): pictures changed this week, in the
    // album and below. Clicking it opens the album and searches it.
    tree.writeFile("album/new.jpg");
    tree.writeFile("album/sub/deeper.png");
    tree.writeFile("album/notes.txt");
    const QString future = tree.writeFile("album/future.jpg");
    {
        QFile f(future);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(QDateTime::currentDateTime().addDays(400), QFileDevice::FileModificationTime));
    }
    const QString old = tree.writeFile("album/old.jpg");
    {
        QFile f(old);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(QDateTime::currentDateTime().addDays(-60), QFileDevice::FileModificationTime));
    }
    {
        QFile f(sidebarFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("[[entry]]\nsearch = \"" + album.toUtf8() + "\"\nname = \"Recent pics\"\n"
                "type = \"pictures\"\nchanged = \"week\"\n");
    }
    QTRY_VERIFY(row(QStringLiteral("Recent pics")));
    auto *tab = window->property("currentTab").value<QObject *>();
    QVERIFY(QMetaObject::invokeMethod(tab, "navigate", Q_ARG(QVariant, tree.path())));
    QTRY_COMPARE(window->property("currentPath").toString(), tree.path());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(row(QStringLiteral("Recent pics"))));
    QTRY_COMPARE(window->property("currentPath").toString(), album);
    QCOMPARE(tab->property("searchQuery").toString(), QStringLiteral("*"));
    QCOMPARE(tab->property("searchTypeFilter").toString(), QStringLiteral("pictures"));
    QCOMPARE(tab->property("searchDateRange").toString(), QStringLiteral("week"));
    QVERIFY(window->property("searchOpen").toBool());
    auto *tabItem = qobject_cast<QQuickItem *>(tab);
    QTRY_VERIFY(findFileRow(tabItem, tree.filePath("album/new.jpg")));
    QTRY_VERIFY(findFileRow(tabItem, tree.filePath("album/sub/deeper.png")));
    QTRY_VERIFY(!tab->property("searching").toBool());
    QVERIFY(!findFileRow(tabItem, tree.filePath("album/notes.txt")));
    QVERIFY(!findFileRow(tabItem, old));
    QVERIFY(!findFileRow(tabItem, future)); // a date after today is a wrong date
    // The row isn't highlighted as the folder, and closing the search goes
    // back to the plain folder, following Preferences again.
    QVERIFY(!row(QStringLiteral("Recent pics"))->property("current").toBool());
    QCOMPARE(tab->property("crowSearchRecursion").toString(), QStringLiteral("always"));
    // Escape closes it, as the keyboard is in the search field.
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!window->property("searchOpen").toBool());
    QCOMPARE(tab->property("searchQuery").toString(), QString());
    QCOMPARE(tab->property("crowSearchRecursion").toString(), QString());
    QTRY_VERIFY(findFileRow(tabItem, tree.filePath("album/notes.txt")));
    // So does the bar's close button.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(row(QStringLiteral("Recent pics"))));
    QTRY_VERIFY(window->property("searchOpen").toBool());
    QTRY_COMPARE(tab->property("searchQuery").toString(), QStringLiteral("*"));
    QQuickItem *closeButton = findItem(window->contentItem(), "objectName", QStringLiteral("crowCloseSearch"));
    QVERIFY(closeButton);
    QTRY_VERIFY(closeButton->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centre(closeButton));
    QTRY_VERIFY(!window->property("searchOpen").toBool());
    QCOMPARE(tab->property("searchQuery").toString(), QString());

    // Emptying the file puts omanta's sidebar back, live.
    {
        QFile f(sidebarFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    }
    QTRY_VERIFY(!row(QStringLiteral("Recent pics")));
    QTRY_VERIFY(row(QStringLiteral("Trash")));
    QVERIFY(!row(QStringLiteral("Album Pics")));
    QVERIFY(row(QStringLiteral("Recent")));
}

static QVariantList crowList(const QVariant &v);

// crow-files: phase 5's "Done when", through the sidebar editor: sections
// and entries renamed, moved, hidden and restored, and a filtered view
// (a saved search) added that works; each change saved and seen in the real
// sidebar, then everything reset.
void TestQmlViews::crowSidebarEditorDoneWhen()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString sidebarFile = qEnvironmentVariable("CROW_SIDEBAR_FILE");
    QVERIFY(!sidebarFile.isEmpty());
    auto cleanup = qScopeGuard([&] {
        QFile::remove(sidebarFile);
        QFile::remove(sidebarFile + QStringLiteral(".bak"));
        QFile::remove(sidebarFile + QStringLiteral(".folded"));
    });
    QFile::remove(sidebarFile);
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString photos = QFileInfo(tree.writeFile("photos/new.jpg")).absolutePath();
    tree.writeFile("photos/notes.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    auto *layout = platform.property("crowSidebar").value<QObject *>();
    QTRY_VERIFY(layout->property("problem").toString().isEmpty());
    // An earlier test's file may still be loaded: wait for the reload.
    const auto loadedEntries = [&] {
        QVariantMap d;
        QMetaObject::invokeMethod(layout, "draft", Q_RETURN_ARG(QVariantMap, d));
        return d.value(QStringLiteral("entries")).toList().size() + d.value(QStringLiteral("sections")).toList().size();
    };
    QTRY_COMPARE(loadedEntries(), 0);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QObject *editor = nullptr, *entryEditor = nullptr, *sectionEditor = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("sidebarEditor"))
            editor = child;
        else if (child->objectName() == QLatin1String("sidebarEntryEditor"))
            entryEditor = child;
        else if (child->objectName() == QLatin1String("sidebarSectionEditor"))
            sectionEditor = child;
    }
    QVERIFY(editor && entryEditor && sectionEditor);
    const auto field = [&](const char *name) {
        for (QObject *child : window->findChildren<QObject *>())
            if (child->objectName() == QLatin1String(name))
                return child;
        return static_cast<QObject *>(nullptr);
    };
    QQuickItem *sidebar = nullptr;
    const std::function<QQuickItem *(QQuickItem *)> findSidebar = [&](QQuickItem *item) -> QQuickItem * {
        if (item->property("placesCount").isValid())
            return item;
        for (QQuickItem *child : item->childItems())
            if (auto *found = findSidebar(child))
                return found;
        return nullptr;
    };
    sidebar = findSidebar(window->contentItem());
    QVERIFY(sidebar);
    // The real sidebar's rows, top to bottom, as "name".
    const auto shown = [&] {
        QList<QQuickItem *> items;
        const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->property("sourceRow").isValid() && item->property("name").isValid() && item->isVisible()
                && item->height() > 0)
                items << item;
            for (QQuickItem *child : item->childItems())
                walk(child);
        };
        walk(sidebar);
        std::sort(items.begin(), items.end(), [](QQuickItem *a, QQuickItem *b) {
            return a->mapToScene({}).y() < b->mapToScene({}).y();
        });
        QStringList names;
        for (QQuickItem *i : items)
            names << i->property("name").toString();
        return names;
    };
    const auto rows = [&] { return crowList(editor->property("rows")); };
    const auto rowNamed = [&](const QString &name, const QString &kind = QStringLiteral("entry")) {
        for (const QVariant &v : rows()) {
            const QVariantMap m = v.toMap();
            if (m.value("kind") == kind && (kind == "section" ? m.value("title") : m.value("name")) == name)
                return QVariant(m);
        }
        return QVariant();
    };
    const auto call = [&](QObject *on, const char *method, const QVariant &x = QVariant()) {
        QVariant ret;
        if (x.isValid())
            QVERIFY(QMetaObject::invokeMethod(on, method, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, x)));
        else
            QVERIFY(QMetaObject::invokeMethod(on, method, Q_RETURN_ARG(QVariant, ret)));
    };
    const auto move = [&](const QString &name, int delta, bool section = false) {
        QVariant ret;
        QVERIFY(QMetaObject::invokeMethod(editor, section ? "moveSection" : "moveEntry", Q_RETURN_ARG(QVariant, ret),
                                          Q_ARG(QVariant, rowNamed(name, section ? "section" : "entry")),
                                          Q_ARG(QVariant, delta)));
    };
    const auto save = [&] {
        call(editor, "save");
        QVERIFY2(editor->property("message").toString().isEmpty(), qPrintable(editor->property("message").toString()));
        QTRY_VERIFY(!editor->property("visible").toBool());
    };
    const auto open = [&] {
        QVERIFY(QMetaObject::invokeMethod(window, "openSidebarEditor"));
        QTRY_VERIFY(editor->property("opened").toBool());
    };

    QTRY_VERIFY(shown().size() >= 5);
    const QStringList original = shown();
    QCOMPARE(original.mid(0, 5), (QStringList { "Home", "Recent", "Starred", "Network", "Trash" }));

    // Entries: Trash renamed (through its form) and moved to the top,
    // Recent hidden.
    open();
    call(entryEditor, "edit", rowNamed("Trash"));
    QTRY_VERIFY(entryEditor->property("opened").toBool());
    field("entryName")->setProperty("text", QStringLiteral("Bin"));
    call(entryEditor, "accept2");
    QTRY_VERIFY(!entryEditor->property("opened").toBool());
    for (int i = 0; i < 4; ++i)
        move("Bin", -1);
    call(editor, "toggleHidden", rowNamed("Recent"));
    QVERIFY(rowNamed("Recent").toMap().value("hidden").toBool());
    // Sections: a new one, named; Places renamed (a heading) and moved
    // below Bookmarks; Devices hidden.
    call(sectionEditor, "create");
    field("sectionName")->setProperty("text", QStringLiteral("Cloud"));
    call(sectionEditor, "accept2");
    QVERIFY(rowNamed("Cloud", "section").isValid());
    call(sectionEditor, "edit", rowNamed("Places", "section"));
    field("sectionName")->setProperty("text", QStringLiteral("Main"));
    call(sectionEditor, "accept2");
    move("Main", 1, true); // below Bookmarks
    call(editor, "toggleHidden", rowNamed("Devices", "section"));
    // A filtered view, through its form: pictures changed this week, in Cloud.
    call(entryEditor, "create", QStringLiteral("search"));
    field("entryName")->setProperty("text", QStringLiteral("New pictures"));
    field("entryFolder")->setProperty("text", photos);
    field("entryType")->setProperty("currentIndex", 1);    // Pictures
    field("entryChanged")->setProperty("currentIndex", 3); // This week
    field("entrySection")->setProperty("currentIndex", 0); // Cloud, first
    call(entryEditor, "accept2");
    QTRY_VERIFY(!entryEditor->property("opened").toBool());
    QCOMPARE(rowNamed("New pictures").toMap().value("section").toString(), QStringLiteral("cloud"));
    save();

    // The real sidebar.
    QTRY_COMPARE(shown(), (QStringList { "New pictures", "Bin", "Home", "Starred", "Network" }));
    QQuickItem *cloudHeader = findItem(sidebar, "section", QStringLiteral("cloud"));
    QVERIFY(cloudHeader && cloudHeader->height() > 0);
    QQuickItem *mainHeader = findItem(sidebar, "section", QStringLiteral("places"));
    QVERIFY(mainHeader);
    // The filtered view works.
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    QQuickItem *pics = findItem(sidebar, "name", QStringLiteral("New pictures"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      pics->mapToScene(QPointF(pics->width() / 2, pics->height() / 2)).toPoint());
    QTRY_COMPARE(window->property("currentPath").toString(), photos);
    auto *tabItem = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QTRY_VERIFY(findFileRow(tabItem, tree.filePath("photos/new.jpg")));
    QTRY_VERIFY(!tabItem->property("searching").toBool());
    QVERIFY(!findFileRow(tabItem, tree.filePath("photos/notes.txt")));
    QVERIFY(QMetaObject::invokeMethod(window, "closeSearch"));

    // Restored, one by one: Bin reset, Recent shown, Main reset, Devices shown,
    // the search and Cloud removed.
    open();
    call(editor, "resetEntry", rowNamed("Bin"));
    QVERIFY(rowNamed("Trash").isValid());
    call(editor, "toggleHidden", rowNamed("Recent"));
    call(editor, "resetSection", rowNamed("Main", "section"));
    call(editor, "toggleHidden", rowNamed("Devices", "section"));
    call(editor, "resetEntry", rowNamed("New pictures"));
    call(editor, "removeSection", rowNamed("Cloud", "section"));
    save();
    QTRY_VERIFY(!findItem(sidebar, "section", QStringLiteral("cloud")));
    QTRY_VERIFY(shown().contains("Recent"));
    QVERIFY(shown().contains("Trash"));
    // Places was only moved below Bookmarks; Reset Everything puts that back too.
    open();
    call(editor, "resetAll");
    save();
    QTRY_COMPARE(shown(), original);

    // Dragging (owner, 2026-12-08): a new heading, then Trash dragged under
    // it with the mouse; a separator line under Home; Bookmarks' heading
    // dragged to the top takes its section along.
    open();
    call(sectionEditor, "create");
    field("sectionName")->setProperty("text", QStringLiteral("Mine"));
    call(sectionEditor, "accept2");
    QCOMPARE(rows().first().toMap().value("title").toString(), QStringLiteral("Mine"));
    QQuickItem *rowList = qobject_cast<QQuickItem *>(field("sidebarEditorRows"));
    QVERIFY(rowList);
    const auto editorRow = [&](const QString &name) -> QQuickItem * {
        QQuickItem *found = nullptr;
        const std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->objectName() == QLatin1String("sidebarEditorRow") && item->property("rowName").toString() == name)
                found = item;
            for (QQuickItem *c : item->childItems())
                walk(c);
        };
        walk(rowList);
        return found;
    };
    QTRY_VERIFY(editorRow("Trash") && editorRow("Mine"));
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    {
        QQuickItem *trash = editorRow("Trash");
        QQuickItem *mine = editorRow("Mine");
        // Grab it in the middle (clear of the tick box and buttons), drop it
        // on the lower half of the heading.
        const QPoint from = trash->mapToScene(QPointF(trash->width() * 0.45, trash->height() / 2)).toPoint();
        const QPoint to = mine->mapToScene(QPointF(mine->width() * 0.45, mine->height() * 0.8)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
        for (int i = 1; i <= 8; ++i)
            QTest::mouseMove(window, from + (to - from) * i / 8);
        QTRY_VERIFY(field("sidebarEditorDropLine")->property("visible").toBool());
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    }
    QTRY_COMPARE(rowNamed("Trash").toMap().value("section").toString(), QStringLiteral("mine"));
    QCOMPARE(rows().at(1).toMap().value("name").toString(), QStringLiteral("Trash"));
    QVERIFY(!field("sidebarEditorDropLine")->property("visible").toBool());
    // A separator under Home.
    editor->setProperty("selectedRow", crowList(editor->property("rows")).indexOf(rowNamed("Home")));
    call(editor, "addSeparator");
    QCOMPARE(rowNamed("Home").toMap().value("section").toString(), QStringLiteral("places"));
    {
        const QVariantList r = rows();
        const int home = r.indexOf(rowNamed("Home"));
        QCOMPARE(r.at(home + 1).toMap().value("type").toString(), QStringLiteral("separator"));
    }
    // Bookmarks' heading dropped above Mine's (gap 0).
    {
        const int at = rows().indexOf(rowNamed("Bookmarks", "section"));
        QVariant ret;
        QVERIFY(QMetaObject::invokeMethod(editor, "dropAt", Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, at), Q_ARG(QVariant, 0)));
    }
    QCOMPARE(rows().first().toMap().value("title").toString(), QStringLiteral("Bookmarks"));
    save();
    // The real sidebar: Bookmarks first, then Trash under Mine, then Home
    // and a separator line ("") before Recent.
    QTRY_VERIFY(shown().indexOf("Trash") >= 0 && shown().indexOf("Trash") < shown().indexOf("Home"));
    const QStringList now = shown();
    QVERIFY(now.indexOf("Downloads") < now.indexOf("Trash"));
    QCOMPARE(now.at(now.indexOf("Home") + 1), QString());
    QCOMPARE(now.at(now.indexOf("Home") + 2), QStringLiteral("Recent"));
    // Every row has the line; only the separator's shows.
    int lines = 0;
    const std::function<void(QQuickItem *)> countLines = [&](QQuickItem *item) {
        if (item->objectName() == QLatin1String("crowSidebarSeparator") && item->isVisible())
            ++lines;
        for (QQuickItem *c : item->childItems())
            countLines(c);
    };
    countLines(sidebar);
    QCOMPARE(lines, 1);

    open();
    call(editor, "resetAll");
    save();
    QTRY_COMPARE(shown(), original);
}

// crow-files: phase 4's "Done when", through the editor: a built-in item
// hidden, one moved, a command added (through its form) that runs on the
// matching files only, all saved and seen in the real menu; then each put
// back, and omanta's menu returns.
// crow-files: Preferences → Crow Files (phase 6 step 1). Watched folders are
// added and removed in locations.toml (the test's own file), and the
// editors' buttons close Preferences and open the editor.
void TestQmlViews::crowPreferencesSection()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString locations = qEnvironmentVariable("CROW_LOCATIONS_FILE");
    QVERIFY(!locations.isEmpty());
    auto cleanup = qScopeGuard([&] { QFile::remove(locations); });
    QFile::remove(locations);
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString pics = QFileInfo(tree.writeFile("pics/a.jpg")).absolutePath();

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *prefs = findDialog(window, "PreferencesDialog");
    QObject *editor = nullptr;
    for (QObject *child : window->findChildren<QObject *>())
        if (child->objectName() == QLatin1String("sidebarEditor"))
            editor = child;
    QVERIFY(prefs && editor);
    QVERIFY(QMetaObject::invokeMethod(prefs, "open"));
    QTRY_VERIFY(prefs->property("opened").toBool());
    auto *content = qobject_cast<QQuickItem *>(prefs->property("contentItem").value<QObject *>());
    QQuickItem *section = findItem(content, "objectName", QStringLiteral("crowPreferences"));
    QVERIFY(section);
    QVERIFY(!findItem(section, "objectName", QStringLiteral("crowBarSwitch"))->isVisible()); // never the real bar here
    const auto watchRows = [&] {
        int n = 0;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->objectName() == QLatin1String("crowWatchRow"))
                ++n;
            for (QQuickItem *c : item->childItems())
                walk(c);
        };
        walk(section);
        return n;
    };
    QCOMPARE(watchRows(), 0);

    // Watch a folder: typed after the ~/ already there, then Add.
    QQuickItem *field = findItem(section, "objectName", QStringLiteral("crowWatchField"));
    QQuickItem *add = findItem(section, "objectName", QStringLiteral("crowAddWatch"));
    QVERIFY(field && add);
    QCOMPARE(field->property("text").toString(), QStringLiteral("~/"));
    QVERIFY(!add->isEnabled());
    field->setProperty("text", pics);
    QVERIFY(QMetaObject::invokeMethod(add, "clicked"));
    QTRY_COMPARE(watchRows(), 1);
    QCOMPARE(field->property("text").toString(), QStringLiteral("~/")); // ready for the next one
    QFile file(locations);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray text = file.readAll();
    file.close();
    QVERIFY(text.contains("# Crow Files: background thumbnails")); // made from the commented template
    QVERIFY(text.contains("[[watch]]"));
    QQuickItem *row = findItem(section, "objectName", QStringLiteral("crowWatchRow"));
    QCOMPARE(row->property("label").toString(), pics);

    // The same folder again: refused, and said why.
    field->setProperty("text", pics);
    QVERIFY(QMetaObject::invokeMethod(add, "clicked"));
    QVERIFY(section->property("watchProblem").toString().contains(QStringLiteral("already watched")));
    QCOMPARE(watchRows(), 1);

    // Removed: the file has no watch left.
    QVERIFY(QMetaObject::invokeMethod(findItem(row, "objectName", QStringLiteral("crowRemoveWatch")), "clicked"));
    QTRY_COMPARE(watchRows(), 0);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(!file.readAll().contains("[[watch]]\npath"));
    file.close();

    // Pause everything: the switch writes `paused = true`.
    QQuickItem *pause = findItem(section, "objectName", QStringLiteral("crowPauseSwitch"));
    QVERIFY(pause);
    pause->setProperty("checked", true);
    QVERIFY(QMetaObject::invokeMethod(pause, "toggled"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("\npaused = true\n"));
    file.close();

    // All settings: Export writes one file to the test's own folder; Import
    // offers it, and puts back what changed since.
    const QString backups = qEnvironmentVariable("CROW_BACKUP_DIR");
    QVERIFY(!backups.isEmpty());
    QDir(backups).removeRecursively();
    auto cleanBackups = qScopeGuard([&] { QDir(backups).removeRecursively(); });
    QVERIFY(QMetaObject::invokeMethod(findItem(section, "objectName", QStringLiteral("crowExport")), "clicked"));
    QQuickItem *message = findItem(section, "objectName", QStringLiteral("crowBackupMessage"));
    QTRY_VERIFY(message->property("text").toString().startsWith(QStringLiteral("Saved to ")));
    const QStringList exported = QDir(backups).entryList({ QStringLiteral("Crow Files settings *.json") });
    QCOMPARE(exported.size(), 1);
    QFile locationsFile(locations);
    QVERIFY(locationsFile.open(QIODevice::WriteOnly | QIODevice::Append));
    locationsFile.write("\n[[watch]]\npath = \"/srv/added-later\"\n");
    locationsFile.close();
    QVERIFY(QMetaObject::invokeMethod(findItem(section, "objectName", QStringLiteral("crowImport")), "clicked"));
    QQuickItem *importField = findItem(section, "objectName", QStringLiteral("crowImportField"));
    QTRY_COMPARE(importField->property("text").toString(), QDir(backups).filePath(exported.first()));
    QVERIFY(QMetaObject::invokeMethod(findItem(section, "objectName", QStringLiteral("crowImportGo")), "clicked"));
    QTRY_VERIFY(message->property("text").toString().startsWith(QStringLiteral("Imported ")));
    QVERIFY(locationsFile.open(QIODevice::ReadOnly));
    QVERIFY(!locationsFile.readAll().contains("added-later"));
    locationsFile.close();
    QVERIFY(QFile::exists(locations + QStringLiteral(".before-import")));
    QFile::remove(locations + QStringLiteral(".before-import"));

    // Edit Sidebar… closes Preferences and opens the editor.
    QVERIFY(QMetaObject::invokeMethod(findItem(section, "objectName", QStringLiteral("crowEditSidebar")), "clicked"));
    QTRY_VERIFY(!prefs->property("visible").toBool());
    QTRY_VERIFY(editor->property("opened").toBool());
    QVERIFY(QMetaObject::invokeMethod(editor, "close"));
}

static QVariantList crowList(const QVariant &v)
{
    if (v.userType() == qMetaTypeId<QJSValue>())
        return v.value<QJSValue>().toVariant().toList();
    return v.toList();
}

void TestQmlViews::crowMenuEditorHidesMovesAndRestores()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString menusFile = qEnvironmentVariable("CROW_MENUS_FILE");
    QVERIFY(!menusFile.isEmpty());
    auto cleanup = qScopeGuard([&] { QFile::remove(menusFile); QFile::remove(menusFile + QStringLiteral(".bak")); });
    QFile::remove(menusFile);
    QTest::qWait(400); // an earlier test's menus may still be loaded
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString a = tree.writeFile("work/a.txt");
    const QString b = tree.writeFile("work/b.txt");
    tree.writeFile("work/c.jpg");
    const QString out = config.filePath("ran.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.filePath("work"));
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, a));
    QTRY_VERIFY(findFileRow(tab, b));
    QObject *menu = nullptr, *editor = nullptr, *entryEditor = nullptr;
    for (QObject *child : window->findChildren<QObject *>()) {
        if (child->objectName() == QLatin1String("contextMenu"))
            menu = child;
        else if (child->objectName() == QLatin1String("menuEditor"))
            editor = child;
        else if (child->objectName() == QLatin1String("menuEntryEditor"))
            entryEditor = child;
    }
    QVERIFY(menu && editor && entryEditor);
    const auto field = [&](const char *name) {
        for (QObject *child : window->findChildren<QObject *>())
            if (child->objectName() == QLatin1String(name))
                return child;
        return static_cast<QObject *>(nullptr);
    };

    const auto rowOf = [&](const QString &id) {
        const QVariantList rows = crowList(editor->property("rows"));
        for (qsizetype i = 0; i < rows.size(); ++i)
            if (rows.at(i).toMap().value(QStringLiteral("e")).toMap().value(QStringLiteral("id")) == id)
                return int(i);
        return -1;
    };
    const auto call = [&](const char *method, const QVariant &x, const QVariant &y = QVariant()) {
        QVariant ret;
        if (y.isValid())
            QVERIFY(QMetaObject::invokeMethod(editor, method, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, x), Q_ARG(QVariant, y)));
        else
            QVERIFY(QMetaObject::invokeMethod(editor, method, Q_RETURN_ARG(QVariant, ret), Q_ARG(QVariant, x)));
    };
    const auto shown = [menu]() {
        QStringList texts;
        QList<QQuickItem *> items;
        const int count = menu->property("count").toInt();
        for (int i = 0; i < count; ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (!item || !item->isVisible() || item->height() == 0)
                continue;
            const QVariant text = item->property("text");
            texts << (text.isValid() ? text.toString() : QStringLiteral("|"));
            items << item;
        }
        return std::make_pair(texts, items);
    };
    const auto save = [&] {
        QVariant ok;
        QVERIFY(QMetaObject::invokeMethod(editor, "save", Q_RETURN_ARG(QVariant, ok)));
        QVERIFY2(ok.toBool(), qPrintable(editor->property("message").toString()));
        QTRY_VERIFY(!editor->property("visible").toBool());
    };

    // Open the editor on the selection (two .txt files and a .jpg).
    QVERIFY(QMetaObject::invokeMethod(tab, "selectAll"));
    QVERIFY(QMetaObject::invokeMethod(window, "openMenuEditor"));
    QTRY_VERIFY(editor->property("opened").toBool());
    QVERIFY(crowList(editor->property("rows")).size() > 25);
    QVERIFY(crowList(editor->property("previewRows")).size() > 10);

    // Hide Copy Path; move Paste to the top.
    call("toggleHidden", rowOf(QStringLiteral("copy-path")));
    call("moveBlock", rowOf(QStringLiteral("paste")), 0);
    QCOMPARE(rowOf(QStringLiteral("paste")), 0);
    // A command, through its form: only for .txt files.
    editor->setProperty("selectedRow", -1);
    QVERIFY(QMetaObject::invokeMethod(entryEditor, "create", Q_ARG(QVariant, QStringLiteral("command"))));
    QTRY_VERIFY(entryEditor->property("opened").toBool());
    field("entryLabel")->setProperty("text", QStringLiteral("Record names"));
    field("entryCommand")->setProperty("text", QStringLiteral("sh -c 'printf \"%s\\n\" \"$@\" > ") + out + QStringLiteral("' sh %f"));
    field("entryExtensions")->setProperty("text", QStringLiteral("txt"));
    QVERIFY(QMetaObject::invokeMethod(entryEditor, "accept2"));
    QTRY_VERIFY(!entryEditor->property("visible").toBool());

    // The preview ("What's selected now") already shows it, for the .txt files only.
    QString runs;
    for (const QVariant &v : crowList(editor->property("previewRows"))) {
        const QVariantMap e = v.toMap().value(QStringLiteral("e")).toMap();
        if (e.value(QStringLiteral("label")) == QLatin1String("Record names"))
            runs = e.value(QStringLiteral("runs")).toString();
    }
    QVERIFY(editor->property("dirty").toBool()); // Save is enabled
    QVERIFY2(runs.contains(a) && runs.contains(b) && !runs.contains(QStringLiteral("c.jpg")), qPrintable(runs));
    save();
    QVERIFY(QFile::exists(menusFile));

    // The real menu follows.
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());
    auto [texts, items] = shown();
    const QString all = texts.join(QLatin1String(", "));
    QCOMPARE(texts.first(), QStringLiteral("Paste"));
    QVERIFY2(!texts.contains(QStringLiteral("Copy Path")), qPrintable(all));
    const qsizetype at = texts.indexOf(QStringLiteral("Record names"));
    QVERIFY2(at >= 0, qPrintable(all));
    QVERIFY(QMetaObject::invokeMethod(items.at(at), "click"));
    QTRY_VERIFY([&] {
        QFile f(out);
        return f.open(QIODevice::ReadOnly) && f.readAll() == (a + QLatin1Char('\n') + b + QLatin1Char('\n')).toUtf8();
    }());
    QTRY_VERIFY(!menu->property("visible").toBool());

    // Put it all back: Reset on each built-in, Remove on the command.
    QVERIFY(QMetaObject::invokeMethod(window, "openMenuEditor"));
    QTRY_VERIFY(editor->property("opened").toBool());
    QVERIFY(crowList(editor->property("rows")).at(rowOf(QStringLiteral("copy-path"))).toMap()
                .value(QStringLiteral("e")).toMap().value(QStringLiteral("hidden")).toBool());
    call("resetRow", rowOf(QStringLiteral("paste")));
    call("resetRow", rowOf(QStringLiteral("copy-path")));
    // Escape with changes asks first, and the editor stays open.
    QTest::keyClick(qobject_cast<QWindow *>(window), Qt::Key_Escape);
    QObject *discard = field("menuEditorDiscard");
    QVERIFY(discard);
    QTRY_VERIFY(discard->property("opened").toBool());
    QVERIFY(editor->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(discard, "close"));
    QTRY_VERIFY(!discard->property("visible").toBool());
    const QVariantList rows = crowList(editor->property("rows"));
    for (qsizetype i = 0; i < rows.size(); ++i)
        if (rows.at(i).toMap().value(QStringLiteral("e")).toMap().value(QStringLiteral("label")) == QLatin1String("Record names"))
            call("removeRow", int(i));
    save();
    QVERIFY(QMetaObject::invokeMethod(menu, "popup"));
    QTRY_VERIFY(menu->property("opened").toBool());
    const QStringList restored = shown().first;
    const QString again = restored.join(QLatin1String(", "));
    QCOMPARE(restored.first(), QStringLiteral("Open"));
    QVERIFY2(restored.indexOf(QStringLiteral("Copy Path")) == restored.indexOf(QStringLiteral("Copy")) + 1, qPrintable(again));
    QVERIFY2(restored.indexOf(QStringLiteral("Paste")) == restored.indexOf(QStringLiteral("Copy Path")) + 1, qPrintable(again));
    QVERIFY(!restored.contains(QStringLiteral("Record names")));
    QVERIFY(QMetaObject::invokeMethod(menu, "close"));
    QTRY_VERIFY(!menu->property("visible").toBool());
}

// crow-files: a box drawn over a row of the grid selects that row, not
// the one below it — unscrolled, scrolled, and after a zoom change.
void TestQmlViews::crowGridBandSelectsTheRowsUnderIt()
{
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    QStringList names;
    for (int i = 0; i < 80; ++i)
        names << tree.writeFile(QStringLiteral("f%1.txt").arg(i, 2, 10, QLatin1Char('0')));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    window->resize(900, 700);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 80);
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    tab->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
    QTRY_COMPARE(tab->property("viewMode").toString(), QStringLiteral("icon"));

    // The cells of one row, in order, as the screen shows them.
    const auto rowOf = [&](QQuickItem *cell) {
        QList<QQuickItem *> row;
        const qreal y = cell->mapToScene(QPointF(0, 0)).y();
        for (const QString &path : names) {
            auto *other = findFileRow(tab, path);
            if (other && other->isVisible() && qAbs(other->mapToScene(QPointF(0, 0)).y() - y) < 1)
                row << other;
        }
        std::sort(row.begin(), row.end(), [](auto *a, auto *b) { return a->x() < b->x(); });
        return row;
    };
    const auto bandOver = [&](const QString &middle) {
        auto *cell = findFileRow(tab, middle);
        QVERIFY(cell);
        const QList<QQuickItem *> row = rowOf(cell);
        QVERIFY(row.size() >= 3);
        // From the left padding of the row's first cell to the right
        // padding of its third: padding starts a band.
        const QPoint from = row[0]->mapToScene(QPointF(2, row[0]->height() / 2)).toPoint();
        const QPoint to = row[2]->mapToScene(QPointF(row[2]->width() - 2, row[2]->height() / 2)).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, from);
        QTest::mouseMove(window, (from + to) / 2, 20);
        QTest::mouseMove(window, to, 20);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
        QStringList expected;
        for (int i = 0; i < 3; ++i)
            expected << row[i]->property("filePath").toString();
        QStringList got = invoke(tab, "selectedPaths").toStringList();
        got.sort();
        expected.sort();
        QCOMPARE(got, expected);
    };

    bandOver(names.at(0));
    QTRY_VERIFY(findFileRow(tab, names.at(20)));
    bandOver(names.at(20));

    // Scrolled part way, then a different size.
    auto *grid = findFileRow(tab, names.at(0))->parentItem()->parentItem();
    QVERIFY(grid && grid->inherits("QQuickGridView"));
    QMetaObject::invokeMethod(grid, "positionViewAtIndex", Q_ARG(int, 50), Q_ARG(int, 1 /* Center */));
    QTRY_VERIFY(grid->property("contentY").toReal() > 0);
    QTRY_VERIFY(findFileRow(tab, names.at(50)) && findFileRow(tab, names.at(50))->isVisible());
    bandOver(names.at(50));
    // A zoom change while scrolled moves where the rows start (originY):
    // zooming out put the band one row below the pointer.
    const auto zoomThenBand = [&](const char *zoom, int times, int index) {
        const qreal before = grid->property("cellHeight").toReal();
        for (int i = 0; i < times; ++i)
            invoke(tab, zoom);
        QTRY_VERIFY(grid->property("cellHeight").toReal() != before);
        QTest::qWait(100);
        // Into view without moving the origin back: a small scroll.
        auto *cell = findFileRow(tab, names.at(index));
        QTRY_VERIFY(cell);
        const qreal top = cell->mapToItem(grid, QPointF(0, 0)).y();
        if (top < 0 || top + cell->height() > grid->height())
            grid->setProperty("contentY", grid->property("contentY").toReal() + top - grid->height() / 3);
        QTest::qWait(50);
        bandOver(names.at(index));
    };
    zoomThenBand("zoomIn", 1, 50);
    QVERIFY(grid->property("originY").toReal() != 0);
    zoomThenBand("zoomOut", 2, 60);
    QVERIFY(grid->property("originY").toReal() != 0);
}

void TestQmlViews::thumbnailsFollowInPlaceEdits()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());

    // Every edit is stamped with the same whole second: a picture re-saved
    // within the second it was made must still get a fresh preview.
    const QDateTime stamp = QDateTime::currentDateTime().addSecs(-60);
    const auto writePicture = [&](const QString &name, int w, int h) {
        QImage image(w, h, QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        QVERIFY(image.save(tree.filePath(name), "png"));
        tree.setModified(name, stamp);
    };
    // '#', '%' and '?' would otherwise be read as URL syntax.
    const QStringList names{QStringLiteral("edited.png"),
                            QStringLiteral("shot #1 100% done?.png")};
    for (const QString &name : names)
        writePicture(name, 120, 40);

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QObject *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = child;
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);

    // Landscape before the edit, portrait after: the painted shape tells the
    // old picture from the new one without reading pixels back.
    // Visible only: a view mode switch leaves the old view's delegates in
    // the tree until the Loader's deferred delete runs.
    const auto preview = [&](const QString &name) {
        const std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *item) -> QQuickItem * {
            if (!item->isVisible())
                return nullptr;
            if (item->property("previewPath") == tree.filePath(name))
                return item;
            for (QQuickItem *child : item->childItems()) {
                if (auto *found = find(child))
                    return found;
            }
            return nullptr;
        };
        return find(tab);
    };
    const auto isThumbnail = [](QQuickItem *item) {
        return item && item->property("source").toUrl().scheme() == QLatin1String("image")
            && item->property("source").toUrl().host() == QLatin1String("thumbnail")
            && item->property("status").toInt() == 1; // Image.Ready
    };
    const auto isLandscape = [](QQuickItem *item) {
        return item->property("paintedWidth").toReal() > item->property("paintedHeight").toReal();
    };

    for (const QString &mode : {QStringLiteral("icon"), QStringLiteral("list")}) {
        tab->setProperty("viewMode", mode);
        for (const QString &name : names) {
            writePicture(name, 120, 40);
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + ": " + name));
            QTRY_VERIFY2(isLandscape(preview(name)), qPrintable(mode + ": " + name));
        }

        // The file monitor alone must bring the new picture in. Same whole
        // second, so it is the size (and millisecond mtime, where the
        // filesystem keeps one) that tells the versions apart; a different
        // pixel count guarantees the bytes differ.
        for (const QString &name : names) {
            const qint64 before = QFileInfo(tree.filePath(name)).size();
            writePicture(name, 40, 160);
            QVERIFY(QFileInfo(tree.filePath(name)).size() != before);
        }
        for (const QString &name : names) {
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + " live: " + name));
            QTRY_VERIFY2(!isLandscape(preview(name)), qPrintable(mode + " live: " + name));
        }

        // And so must Reload, which rebuilds every row from scratch.
        QVERIFY(QMetaObject::invokeMethod(tab, "reload"));
        QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
        for (const QString &name : names) {
            QTRY_VERIFY2(isThumbnail(preview(name)), qPrintable(mode + " reload: " + name));
            QVERIFY2(!isLandscape(preview(name)), qPrintable(mode + " reload: " + name));
        }
    }
}

void TestQmlViews::dragPreviewSurvivesItsOwner()
{
    // Leaving a view right after pressing a file destroys the drag proxy
    // straight after prepare(). Nothing it set up may outlive it and run
    // against a torn-down scope.
    QTest::failOnWarning(QRegularExpression("TypeError|is not a function|ReferenceError|invalid context"));
    TempTree tree;
    const QString file = tree.writeFile("pressed.txt");
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    // A view delegate, as the list and icon views hold it: navigating away
    // resets the model, which clears the delegate's context straight away
    // and deletes the item later.
    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport Omanta\n"
                      "ListView { width: 200; height: 200; model: 1\n"
                      "  delegate: FileDrag { width: 10; height: 10; pressed: true; dragging: false } }",
                      QUrl());
    QScopedPointer<QObject> view(component.create());
    QVERIFY2(view, qPrintable(component.errorString()));
    for (int round = 0; round < 20; ++round) {
        view->setProperty("model", 1);
        QQuickItem *drag = nullptr;
        QTRY_VERIFY(QMetaObject::invokeMethod(view.get(), "itemAtIndex",
                        Q_RETURN_ARG(QQuickItem *, drag), Q_ARG(int, 0)) && drag);
        QVERIFY(QMetaObject::invokeMethod(drag, "prepare",
            Q_ARG(QVariant, QStringList{file}), Q_ARG(QVariant, QStringLiteral("pressed.txt")),
            Q_ARG(QVariant, QString()), Q_ARG(QVariant, QString())));
        view->setProperty("model", 0); // leave the view before the check runs
        QCoreApplication::processEvents();
        QTest::qWait(5);
    }
}

// The card's URL carries the label and the picture sources as query values.
// A name holding the query's own syntax, or a character outside ASCII, must
// reach the painter whole: the card is as wide as the full name needs.
void TestQmlViews::dragCardKeepsEveryCharacter()
{
    TempTree tree;
    const QString name = QStringLiteral("a&label=b#c%d+e ?ü.txt");
    const QString file = tree.writeFile(name);
    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);

    QQmlComponent component(&engine);
    component.setData("import QtQuick\nimport Omanta\n"
                      "Window { visible: true; width: 100; height: 100\n"
                      "  FileDrag { objectName: 'drag'; pressed: true; dragging: false } }",
                      QUrl());
    QScopedPointer<QObject> window(component.create());
    QVERIFY2(window, qPrintable(component.errorString()));
    auto *drag = window->findChild<QQuickItem *>("drag");
    QVERIFY(drag);
    QVERIFY(QMetaObject::invokeMethod(drag, "prepare",
        Q_ARG(QVariant, QStringList{file}), Q_ARG(QVariant, name),
        Q_ARG(QVariant, QStringLiteral("image://thumbnail/0-0/%25&dpr=9")),
        Q_ARG(QVariant, QStringLiteral("image://fileicon/text-x-generic?c=ffffff&style=content&detail=full"))));
    const QImage image = dragCard(qobject_cast<QQuickWindow *>(window.get()), drag);
    QVERIFY(!image.isNull());
    QVERIFY(DragCardProvider::cardSize(name).width() > DragCardProvider::cardSize(QStringLiteral("a")).width());
    QCOMPARE(image.width(), qRound(DragCardProvider::cardSize(name).width() * image.devicePixelRatio()));
    // The icon was found despite the picture source's own '&': its square
    // holds something other than the card's own fill.
    const qreal scale = image.devicePixelRatio();
    const QColor fill = image.pixelColor(qRound(5 * scale), qRound(28 * scale));
    bool drawn = false;
    for (int y = qRound(10 * scale); y < qRound(46 * scale) && !drawn; ++y) {
        for (int x = qRound(10 * scale); x < qRound(46 * scale) && !drawn; ++x)
            drawn = image.pixelColor(x, y) != fill;
    }
    QVERIFY(drawn);
}

// Space previews the selected file through the system previewer (Sushi,
// org.gnome.NautilusPreviewer2): Space again closes it, the preview follows
// the selection while it is up, Space inside a type-ahead name is part of the
// name, and with no previewer the item opens instead with a note saying why.
void TestQmlViews::spacePreviewsInSushi()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        QSKIP("needs a session bus");
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    const QString service = qEnvironmentVariable("OMANTA_PREVIEWER_SERVICE");
    FakePreviewer fake;
    QVERIFY(bus.registerObject(QStringLiteral("/org/gnome/NautilusPreviewer"), &fake,
                               QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties));
    QVERIFY(bus.registerService(service));
    const auto cleanup = qScopeGuard([&] {
        bus.unregisterService(service);
        bus.unregisterObject(QStringLiteral("/org/gnome/NautilusPreviewer"));
    });

    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString first = tree.writeFile("alpha.txt");
    const QString second = tree.writeFile("beta notes.md");
    QVERIFY(QDir().mkpath(tree.filePath("folder")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    window->requestActivate();
    tab->forceActiveFocus();
    QTRY_VERIFY(tab->hasActiveFocus());
    auto *previewer = engine.singletonInstance<QObject *>("Omanta", "Previewer");
    QVERIFY(previewer);
    const QString firstUri = QUrl::fromLocalFile(first).toString(QUrl::FullyEncoded);
    const QString secondUri = QUrl::fromLocalFile(second).toString(QUrl::FullyEncoded);

    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 1);
    QCOMPARE(fake.calls.last().uri, firstUri);
    QVERIFY(fake.calls.last().toggle);
    QTRY_VERIFY(previewer->property("visible").toBool());

    // It follows the selection while up (the URI is encoded: a space in the name).
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("beta notes.md"))));
    QTRY_COMPARE(fake.calls.size(), 2);
    QCOMPARE(fake.calls.last().uri, secondUri);
    QVERIFY(!fake.calls.last().toggle);

    // An arrow pressed inside the preview (GTK_DIR_LEFT) steps the selection
    // back one item, and the preview follows.
    fake.pressInPreview(uint(4)); // what Sushi 50 actually sends
    QTRY_COMPARE(fake.calls.size(), 3);
    QCOMPARE(fake.calls.last().uri, firstUri);
    QCOMPARE(tab->property("selectionCount").toInt(), 1);
    fake.pressInPreview(ushort(5)); // what it declares: right, forward again
    QTRY_COMPARE(fake.calls.size(), 4);
    QCOMPARE(fake.calls.last().uri, secondUri);

    // Closed from the preview window itself (Escape there): the selection
    // stops driving it.
    QVERIFY(QMetaObject::invokeMethod(&fake, "Close"));
    QTRY_VERIFY(!previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 4);

    // Space opens it again, and Space once more closes it.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 5);
    QTRY_VERIFY(previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("beta notes.md"))));
    QTRY_COMPARE(fake.calls.size(), 6);
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(fake.calls.size(), 7);
    QVERIFY(fake.calls.last().toggle);
    QTRY_VERIFY(!previewer->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("alpha.txt"))));
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 7);

    // Mid type-ahead, Space belongs to the name being typed.
    QTest::keyClick(window, Qt::Key_B);
    QTest::keyClick(window, Qt::Key_Space);
    QTest::qWait(100);
    QCOMPARE(fake.calls.size(), 7);
    QTest::qWait(1000); // the type-ahead prefix times out

    // No previewer: nothing opens — a look-only key must not open or
    // extract (a folder here, so a regression navigates rather than
    // launching an app on the desktop) — and the window says why.
    bus.unregisterService(service);
    QTRY_VERIFY(!previewer->property("visible").toBool()); // its owner left
    QVERIFY(QMetaObject::invokeMethod(tab, "selectOnly", Q_ARG(QVariant, QStringLiteral("folder"))));
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY(window->property("flashText").toString().contains(QStringLiteral("Sushi")));
    QTest::qWait(200);
    QCOMPARE(tab->property("path").toString(), tree.path());
    QCOMPARE(fake.calls.size(), 7);
}

// The tab strip's delegates, in model order. The tab pages carry a tabPath
// too; only a strip delegate has a close button.
static QList<QQuickItem *> tabDelegates(QQuickItem *item)
{
    QList<QQuickItem *> found;
    if (item->property("tabPath").isValid()
        && findItem(item, "text", QStringLiteral("\u00d7")))
        found.append(item);
    for (QQuickItem *child : item->childItems())
        found += tabDelegates(child);
    std::sort(found.begin(), found.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    return found;
}

static QPoint centreOf(QQuickItem *item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

// GitHub #47: type a folder's name, Enter, and straight on with the name of a
// folder inside it — no pause. The letters typed in the parent must not carry
// over into the opened folder, where "codefun" matches nothing.
void TestQmlViews::typeAheadStartsFreshInAnOpenedFolder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    tree.writeFile("alpha.txt");
    QVERIFY(QDir().mkpath(tree.filePath("code/apple")));
    QVERIFY(QDir().mkpath(tree.filePath("code/fun/deep")));
    QVERIFY(QDir().mkpath(tree.filePath("code/zebra")));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_COMPARE(window->property("visibleCount").toInt(), 2);
    window->requestActivate();
    tab->forceActiveFocus();
    QTRY_VERIFY(tab->hasActiveFocus());

    for (const char c : {'c', 'o', 'd', 'e'})
        QTest::keyClick(window, c);
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("code"));
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(tab->property("path").toString(), tree.filePath("code"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    QVERIFY(tab->hasActiveFocus());

    // Well inside the type-ahead pause: the parent's letters are still fresh.
    for (const char c : {'f', 'u', 'n'})
        QTest::keyClick(window, c);
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("fun"));
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(tab->property("path").toString(), tree.filePath("code/fun"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 1);

    // The same rule holds for any way of changing folder: Back, here.
    QTest::keyClick(window, 'd');
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("deep"));
    QVERIFY(QMetaObject::invokeMethod(tab, "goBack"));
    QTRY_COMPARE(window->property("visibleCount").toInt(), 3);
    QTest::keyClick(window, 'z');
    QCOMPARE(window->property("currentName").toString(), QStringLiteral("zebra"));
}

void TestQmlViews::tabCloseButtonClosesTab()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    tree.writeFile("alpha.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    auto *first = window->property("currentTab").value<QObject *>();
    QVERIFY(first);
    window->requestActivate();
    qobject_cast<QQuickItem *>(first)->forceActiveFocus();
    QTRY_VERIFY(qobject_cast<QQuickItem *>(first)->hasActiveFocus());

    // The x closes its own tab, not just switches to it.
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QList<QQuickItem *> tabs;
    QTRY_COMPARE((tabs = tabDelegates(window->contentItem())).size(), 2);
    // The strip's Row lays a new tab out a frame later; a click point taken
    // before then can land on the other tab.
    QTRY_VERIFY(tabs.at(0)->x() < tabs.at(1)->x());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(findItem(tabs.at(0), "text", QStringLiteral("×"))));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    QVERIFY(window->property("currentTab").value<QObject *>() != first);

    // The rest of the tab still switches on a left-click and closes on a
    // middle one.
    QTest::keyClick(window, Qt::Key_T, Qt::ControlModifier);
    QTRY_COMPARE(window->property("tabCount").toInt(), 2);
    QTRY_COMPARE((tabs = tabDelegates(window->contentItem())).size(), 2);
    QTRY_VERIFY(tabs.at(0)->x() < tabs.at(1)->x());
    const QPointer<QObject> second = window->property("currentTab").value<QObject *>();
    const QPoint label = tabs.at(0)->mapToScene(QPointF(20, tabs.at(0)->height() / 2)).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, label);
    QTRY_VERIFY(window->property("currentTab").value<QObject *>() != second.data());
    QCOMPARE(window->property("tabCount").toInt(), 2);
    QTest::mouseClick(window, Qt::MiddleButton, Qt::NoModifier, label);
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    QVERIFY(second);
    QCOMPARE(window->property("currentTab").value<QObject *>(), second.data());
}

// The tab strip's labels, in tab order. A strip delegate is the item with
// both a tabPath and a close button (the tab pages carry a tabPath too).
static QStringList tabStripLabels(QQuickItem *root)
{
    QList<QQuickItem *> strip;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->property("tabPath").isValid()
            && findItem(item, "text", QStringLiteral("×")))
            strip.append(item);
        for (QQuickItem *child : item->childItems())
            walk(child);
    };
    walk(root);
    std::sort(strip.begin(), strip.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    QStringList labels;
    for (QQuickItem *delegate : strip) {
        for (QQuickItem *child : delegate->childItems()) {
            const QString text = child->property("text").toString();
            if (!text.isEmpty() && text != QStringLiteral("×"))
                labels.append(text);
        }
    }
    return labels;
}

void TestQmlViews::tabTitlesFollowNavigation()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    for (const char *folder : {"one", "two", "three"})
        QVERIFY(QDir().mkpath(tree.filePath(folder)));

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    const auto current = [&] { return window->property("currentTab").value<QObject *>(); };
    const auto go = [&](const char *folder) {
        QVERIFY(QMetaObject::invokeMethod(current(), "navigate",
                                          Q_ARG(QVariant, tree.filePath(folder))));
        QTRY_COMPARE(current()->property("path").toString(), tree.filePath(folder));
    };
    const auto openTab = [&](const char *folder) {
        QVERIFY(QMetaObject::invokeMethod(window, "addTab", Q_ARG(QVariant, tree.filePath(folder)),
                                          Q_ARG(QVariant, QVariant())));
    };

    // Browsing with one tab, then opening a second: the first is named for
    // where it is now, not where the window opened.
    go("one");
    openTab("two");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"one", "two"}));

    // A tab renames as it navigates.
    go("three");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"one", "three"}));

    // The tab left after closing the first keeps following its own location.
    QVERIFY(QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, 0)));
    QTRY_COMPARE(window->property("tabCount").toInt(), 1);
    go("two");
    openTab("one");
    QTRY_COMPARE(tabStripLabels(window->contentItem()), (QStringList{"two", "one"}));
}

// Drives drag events through the window the way the platform does, so the
// drop targets, the hint under the drag image and the sidebar's New Bookmark
// row are exercised end to end without a compositor.
void TestQmlViews::dropHintAndSidebarBookmarkDrop()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString album = tree.filePath("album");
    const QString other = tree.filePath("other");
    QVERIFY(QDir().mkpath(album));
    QVERIFY(QDir().mkpath(other));
    const QString photo = tree.writeFile("photo.txt");

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    window->requestActivate();
    QTRY_VERIFY(window->isActive());
    auto *hint = engine.singletonInstance<QObject *>("Omanta", "DragDrop");
    QVERIFY(hint);
    auto *tab = qobject_cast<QQuickItem *>(window->property("currentTab").value<QObject *>());
    QVERIFY(tab);
    QTRY_VERIFY(findFileRow(tab, album));
    QTRY_VERIFY(findFileRow(tab, other));
    const std::function<QQuickItem *(QQuickItem *)> findSidebar = [&](QQuickItem *item) -> QQuickItem * {
        if (item->property("placesCount").isValid())
            return item;
        for (QQuickItem *child : item->childItems()) {
            if (auto *found = findSidebar(child))
                return found;
        }
        return nullptr;
    };
    QQuickItem *sidebar = findSidebar(window->contentItem());
    QVERIFY(sidebar);
    QTRY_VERIFY(sidebar->property("placesCount").toInt() >= 5);

    const auto centre = [](QQuickItem *item) {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
    };
    const auto placeholder = [&] { return findItem(sidebar, "placeholder", true); };
    const Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction;
    const auto enter = [&](const QPoint &at, QMimeData *mime) {
        QDragEnterEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto move = [&](const QPoint &at, QMimeData *mime) {
        QDragMoveEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto drop = [&](const QPoint &at, QMimeData *mime) {
        QDropEvent event(at, actions, mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
    };
    const auto leave = [&] {
        QDragLeaveEvent event;
        QCoreApplication::sendEvent(window, &event);
    };

    // A folder dragged over the sidebar's empty space raises the New Bookmark
    // row; dropping on it writes the GTK bookmark and the row goes away.
    QMimeData folderMime;
    folderMime.setUrls({ QUrl::fromLocalFile(album) });
    QVERIFY(!placeholder());
    const QPoint blank = sidebar->mapToScene(QPointF(sidebar->width() / 2,
                                                     sidebar->height() - 60)).toPoint();
    enter(blank, &folderMime);
    move(blank, &folderMime);
    QTRY_VERIFY(placeholder());
    QCOMPARE(placeholder()->property("name").toString(), QStringLiteral("New Bookmark"));
    move(centre(placeholder()), &folderMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Bookmark “album”"));
    // Window grabs for looking at the row and the hint, when asked for.
    const QString screenshot = qEnvironmentVariable("OMANTA_TEST_DROP_SCREENSHOT");
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot + "-bookmark.png"));
    // Crossing back onto the blank space is an exit then an enter; the row
    // must not blink out in between.
    move(blank, &folderMime);
    QTest::qWait(50);
    QVERIFY(placeholder());
    move(centre(placeholder()), &folderMime);
    drop(centre(placeholder()), &folderMime);
    QTRY_VERIFY(!placeholder());
    QCOMPARE(hint->property("text").toString(), QString());
    QVERIFY(!hint->property("active").toBool());
    QFile bookmarks(config.filePath("OMANTA_BOOKMARKS_FILE"));
    QVERIFY(bookmarks.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(bookmarks.readAll()),
             QUrl::fromLocalFile(album).toString() + QLatin1Char('\n'));
    QTRY_VERIFY(findItem(sidebar, "location", album));

    // A folder that is already bookmarked raises no placeholder; neither
    // does a plain file.
    enter(blank, &folderMime);
    move(blank, &folderMime);
    QTest::qWait(50);
    QVERIFY(!placeholder());
    leave();
    QMimeData fileMime;
    fileMime.setUrls({ QUrl::fromLocalFile(photo) });
    enter(blank, &fileMime);
    move(blank, &fileMime);
    QTest::qWait(50);
    QVERIFY(!placeholder());
    leave();
    QTRY_VERIFY(!hint->property("active").toBool());

    // Over a folder in the view the hint follows the Nautilus rule: a move
    // within the filesystem, a copy while Ctrl is held — and it updates
    // without the pointer moving.
    QQuickItem *otherRow = findFileRow(tab, other);
    QVERIFY(otherRow);
    enter(centre(otherRow), &fileMime);
    move(centre(otherRow), &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to “other”"));
    QTest::keyPress(window, Qt::Key_Control, Qt::ControlModifier);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Copy to “other”"));
    if (!screenshot.isEmpty())
        QVERIFY(window->grabWindow().save(screenshot + "-copy.png"));
    QTest::keyRelease(window, Qt::Key_Control, Qt::NoModifier);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to “other”"));

    // Over the view's own empty space the file would land in the folder it
    // is already in: an abandoned drag, so nothing is promised — and Ctrl
    // must not turn it into a "name (copy)" beside the original.
    const QPoint viewBlank = tab->mapToScene(QPointF(tab->width() / 2,
                                                     tab->height() - 60)).toPoint();
    move(viewBlank, &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QString());
    QVERIFY(hint->property("active").toBool());
    QTest::keyPress(window, Qt::Key_Control, Qt::ControlModifier);
    QTest::qWait(120);
    QCOMPARE(hint->property("text").toString(), QString());
    drop(viewBlank, &fileMime);
    QTest::qWait(300);
    QCOMPARE(QDir(tree.path()).entryList(QDir::Files), QStringList{ QStringLiteral("photo.txt") });
    QTest::keyRelease(window, Qt::Key_Control, Qt::NoModifier);
    QTRY_VERIFY(!hint->property("active").toBool());
    enter(viewBlank, &fileMime);
    move(viewBlank, &fileMime);
    QTRY_VERIFY(hint->property("active").toBool());
    QCOMPARE(hint->property("text").toString(), QString());

    // Sidebar rows with a fixed meaning say so outright.
    QQuickItem *trash = findItem(sidebar, "location", QStringLiteral("trash:///"));
    QVERIFY(trash);
    move(centre(trash), &fileMime);
    QTRY_COMPARE(hint->property("text").toString(), QStringLiteral("Move to Trash"));
    leave();
    QTRY_VERIFY(!hint->property("active").toBool());
    QCOMPARE(hint->property("text").toString(), QString());
}

// The sidebar's bookmark rows, top to bottom.
static QList<QQuickItem *> bookmarkRows(QQuickItem *root)
{
    QList<QQuickItem *> rows;
    collectItems(root, "bookmark", true, rows);
    std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->property("index").toInt() < b->property("index").toInt();
    });
    return rows;
}

void TestQmlViews::bookmarksReorderByHolding()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    QStringList lines;
    for (const char *folder : {"one", "two", "three"}) {
        QVERIFY(QDir().mkpath(tree.filePath(folder)));
        lines << QUrl::fromLocalFile(tree.filePath(folder)).toString() + QStringLiteral(" ") + folder;
    }
    const QString bookmarksFile = config.filePath("OMANTA_BOOKMARKS_FILE");
    {
        QFile file(bookmarksFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write((lines.join('\n') + '\n').toUtf8());
    }
    const auto savedOrder = [&] {
        QFile file(bookmarksFile);
        if (!file.open(QIODevice::ReadOnly))
            return QStringList();
        QStringList names;
        for (const QString &line : QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts))
            names << line.section(' ', 1);
        return names;
    };

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    const auto reordering = [&] { return sidebar->property("reorderMode").toBool(); };
    const auto current = [&] { return window->property("currentTab").value<QObject *>(); };
    QTRY_COMPARE(bookmarkRows(window->contentItem()).size(), 3);

    // A quick click still just opens the bookmark.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(bookmarkRows(window->contentItem()).at(1)));
    QTRY_COMPARE(current()->property("path").toString(), tree.filePath("two"));
    QVERIFY(!reordering());

    // Held for the default second: reorder mode, with "one" in hand. Dragged
    // below "three" and let go, the file takes the new order.
    const QList<QQuickItem *> rows = bookmarkRows(window->contentItem());
    const QPoint start = centreOf(rows.at(0));
    const QPoint end = centreOf(rows.at(2)) + QPoint(0, 4);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::qWait(600);
    QVERIFY(!reordering());
    QTRY_VERIFY(reordering());
    for (int step = 1; step <= 12; ++step) {
        QTest::mouseMove(window, start + (end - start) * step / 12, 15);
    }
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(savedOrder(), (QStringList{"two", "three", "one"}));
    QVERIFY(reordering());
    // Holding did not also open the bookmark.
    QCOMPARE(current()->property("path").toString(), tree.filePath("two"));

    // In reorder mode a click on a bookmark opens nothing; a press on the
    // files ends the mode and goes no further.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      centreOf(bookmarkRows(window->contentItem()).at(0)));
    QTest::qWait(100);
    QCOMPARE(current()->property("path").toString(), tree.filePath("two"));
    QVERIFY(reordering());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      QPoint(window->width() - 40, window->height() / 2));
    QTRY_VERIFY(!reordering());

    // Escape ends it too.
    QVERIFY(sidebar->setProperty("reorderMode", true));
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!reordering());
    QCOMPARE(savedOrder(), (QStringList{"two", "three", "one"}));
}

// The file picker reuses the sidebar but has nothing that would end reorder
// mode again, so holding a bookmark there must not start it.
void TestQmlViews::pickerBookmarksDoNotReorder()
{
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    QVERIFY(QDir().mkpath(tree.filePath("one")));
    {
        QFile file(config.filePath("OMANTA_BOOKMARKS_FILE"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write((QUrl::fromLocalFile(tree.filePath("one")).toString() + " one\n").toUtf8());
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    std::unique_ptr<QObject> picker(createPicker(engine, {
        { "mode", "open" }, { "title", "Open" }, { "folder", tree.path() } }));
    auto *window = qobject_cast<QQuickWindow *>(picker.get());
    QVERIFY(window);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QObject *sidebar = findDialog(window, "Sidebar");
    QVERIFY(sidebar);
    QTRY_COMPARE(bookmarkRows(window->contentItem()).size(), 1);

    const QPoint row = centreOf(bookmarkRows(window->contentItem()).at(0));
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, row);
    QTest::qWait(1500);
    QVERIFY(!sidebar->property("reorderMode").toBool());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, row);
    QVERIFY(!sidebar->property("reorderMode").toBool());
}

#include "tst_qmlviews.moc"

// crow-files: Add Network Drive from the main menu (phase 8): the shares
// are found, the drive is added and opened, then removed from the sidebar
// after a question. A stand-in crow-netdrive: never pkexec, never /etc.
void TestQmlViews::crowNetworkDriveAddAndRemove()
{
    // crow-files: and change (phase 8)
    QTest::failOnWarning(QRegularExpression("Required property|Cannot assign.*undefined|TypeError|ReferenceError"));
    const QString fake = qEnvironmentVariable("FAKE_NETDRIVE_DIR");
    QVERIFY(!fake.isEmpty());
    QFile::remove(fake + QStringLiteral("/calls.log"));
    QFile::remove(fake + QStringLiteral("/list.json"));
    QFile::remove(fake + QStringLiteral("/edit.json"));
    TempTree tree;
    QTemporaryDir config;
    for (const char *env : {"OMANTA_SETTINGS_FILE", "OMANTA_STARRED_FILE",
                           "OMANTA_SERVERS_FILE", "OMANTA_BOOKMARKS_FILE"})
        qputenv(env, config.filePath(env).toUtf8());
    qputenv("OMANTA_COLORS_FILE", config.filePath("missing/parent/colors.toml").toUtf8());
    const QString mountPoint = fake + QStringLiteral("/mnt/photos");
    // The real command writes the bookmark; the stand-in's is written here.
    {
        QFile f(config.filePath("OMANTA_BOOKMARKS_FILE"));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QUrl::fromLocalFile(mountPoint).toEncoded() + " Photos\n");
    }

    QQmlApplicationEngine engine;
    engine.addImageProvider("fileicon", new IconImageProvider);
    engine.addImageProvider("thumbnail", new ThumbnailProvider);
    engine.addImageProvider("dragcard", new DragCardProvider);
    Application application(&engine);
    Platform platform;
    SystemTheme theme;
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "App", &application);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Platform", &platform);
    qmlRegisterSingletonInstance("Omanta.Runtime", 1, 0, "Theme", &theme);
    application.openWindow(tree.path());
    QQuickWindow *window = nullptr;
    for (QObject *child : application.children()) {
        if (child->property("currentTab").isValid()) {
            window = qobject_cast<QQuickWindow *>(child);
            break;
        }
    }
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    const auto named = [window](const char *name) -> QObject * {
        for (QObject *child : window->findChildren<QObject *>())
            if (child->objectName() == QLatin1String(name))
                return child;
        return nullptr;
    };
    QObject *dialog = named("crowNetworkDriveDialog");
    QVERIFY(dialog);
    QVERIFY(QMetaObject::invokeMethod(dialog, "ask"));
    QTRY_VERIFY(dialog->property("opened").toBool());
    auto *content = qobject_cast<QQuickItem *>(dialog->property("contentItem").value<QObject *>());
    const auto field = [&](const char *name) {
        return findItem(content, "objectName", QString::fromLatin1(name));
    };
    QQuickItem *add = findItem(qobject_cast<QQuickItem *>(dialog->property("footer").value<QObject *>()),
                               "objectName", QStringLiteral("crowNetdriveAdd"));
    QVERIFY(add);
    QVERIFY(!add->isEnabled());

    // The server, then Find Shares fills the share and the name.
    field("crowNetdriveServer")->setProperty("text", QStringLiteral("nas.local"));
    field("crowNetdriveUser")->setProperty("text", QStringLiteral("robin"));
    field("crowNetdrivePassword")->setProperty("text", QStringLiteral("s3cret"));
    QVERIFY(QMetaObject::invokeMethod(field("crowNetdriveFindShares"), "click"));
    QTRY_COMPARE(field("crowNetdriveShare")->property("editText").toString(), QStringLiteral("Family Photos"));
    QCOMPARE(field("crowNetdriveName")->property("text").toString(), QStringLiteral("Family Photos"));
    QTRY_VERIFY(add->isEnabled());

    // Add: the request carries the drive; the window opens its folder.
    QVERIFY(QMetaObject::invokeMethod(add, "click"));
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QFile request(fake + QStringLiteral("/request.json"));
    QVERIFY(request.open(QIODevice::ReadOnly));
    const QJsonObject sent = QJsonDocument::fromJson(request.readAll()).object();
    QCOMPARE(sent.value("password").toString(), QStringLiteral("s3cret"));
    const QJsonObject drive = sent.value("drive").toObject();
    QCOMPARE(drive.value("kind").toString(), QStringLiteral("smb"));
    QCOMPARE(drive.value("server").toString(), QStringLiteral("nas.local"));
    QCOMPARE(drive.value("path").toString(), QStringLiteral("Family Photos"));
    QCOMPARE(drive.value("user").toString(), QStringLiteral("robin"));
    auto *tab = window->property("currentTab").value<QObject *>();
    QTRY_COMPARE(tab->property("path").toString(), mountPoint);
    QTRY_COMPARE(window->property("flashText").toString(), QStringLiteral("Network drive added."));

    // Remove from the sidebar's right-click menu, only after the question.
    auto *drives = platform.property("crowControl").value<QObject *>()->property("networkDrives").value<QObject *>();
    QTRY_VERIFY(([&] {
        QString id;
        QMetaObject::invokeMethod(drives, "driveAt", Q_RETURN_ARG(QString, id), Q_ARG(QString, mountPoint));
        return id == QLatin1String("photos");
    }()));
    QObject *rowMenu = named("sidebarRowMenu");
    QVERIFY(rowMenu);
    const auto menuItem = [rowMenu](const char *name) -> QQuickItem * {
        for (int i = 0; i < rowMenu->property("count").toInt(); ++i) {
            QQuickItem *item = nullptr;
            QMetaObject::invokeMethod(rowMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
            if (item && item->objectName() == QLatin1String(name))
                return item;
        }
        return nullptr;
    };

    // Change it from the sidebar: the dialog comes filled in; an empty
    // password keeps the saved one.
    rowMenu->setProperty("rowLocation", mountPoint);
    rowMenu->setProperty("rowSection", QStringLiteral("Bookmarks"));
    QVERIFY(QMetaObject::invokeMethod(rowMenu, "popup"));
    QTRY_VERIFY(rowMenu->property("opened").toBool());
    QQuickItem *change = menuItem("crowEditNetworkDrive");
    QVERIFY(change);
    QTRY_VERIFY(change->isVisible());
    QVERIFY(QMetaObject::invokeMethod(change, "click"));
    QTRY_VERIFY(dialog->property("opened").toBool());
    QCOMPARE(dialog->property("editId").toString(), QStringLiteral("photos"));
    QCOMPARE(field("crowNetdriveServer")->property("text").toString(), QStringLiteral("nas.local"));
    QCOMPARE(field("crowNetdriveShare")->property("editText").toString(), QStringLiteral("Family Photos"));
    QCOMPARE(field("crowNetdriveUser")->property("text").toString(), QStringLiteral("robin"));
    QCOMPARE(field("crowNetdrivePassword")->property("text").toString(), QString());
    QCOMPARE(field("crowNetdriveName")->property("text").toString(), QStringLiteral("Photos"));
    QVERIFY(!field("crowNetdriveKind")->isEnabled());
    QCOMPARE(add->property("text").toString(), QStringLiteral("Save"));
    field("crowNetdriveName")->setProperty("text", QStringLiteral("Holiday Photos"));
    QTRY_VERIFY(add->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(add, "click"));
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QTRY_COMPARE(window->property("flashText").toString(), QStringLiteral("Network drive changed."));
    {
        QFile edit(fake + QStringLiteral("/edit.json"));
        QVERIFY(edit.open(QIODevice::ReadOnly));
        const QJsonObject edited = QJsonDocument::fromJson(edit.readAll()).object();
        QCOMPARE(edited.value("password").toString(), QString());
        QCOMPARE(edited.value("drive").toObject().value("name").toString(), QStringLiteral("Holiday Photos"));
        QCOMPARE(edited.value("drive").toObject().value("path").toString(), QStringLiteral("Family Photos"));
        QFile log(fake + QStringLiteral("/calls.log"));
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(log.readAll().contains("edit photos --json"));
    }

    rowMenu->setProperty("rowLocation", mountPoint);
    rowMenu->setProperty("rowSection", QStringLiteral("Bookmarks"));
    rowMenu->setProperty("crowRowName", QStringLiteral("Photos"));
    QVERIFY(QMetaObject::invokeMethod(rowMenu, "popup"));
    QTRY_VERIFY(rowMenu->property("opened").toBool());
    QQuickItem *remove = nullptr;
    for (int i = 0; i < rowMenu->property("count").toInt(); ++i) {
        QQuickItem *item = nullptr;
        QMetaObject::invokeMethod(rowMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, item), Q_ARG(int, i));
        if (item && item->objectName() == QLatin1String("crowRemoveNetworkDrive"))
            remove = item;
    }
    QVERIFY(remove);
    QTRY_VERIFY(remove->isVisible());
    QVERIFY(QMetaObject::invokeMethod(remove, "click"));
    QObject *confirm = named("crowRemoveDriveConfirm");
    QTRY_VERIFY(confirm->property("opened").toBool());
    QCOMPARE(confirm->property("message").toString(), QStringLiteral("Remove the network drive “Photos”?"));
    {
        QFile log(fake + QStringLiteral("/calls.log"));
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(!log.readAll().contains("remove"));
    }
    QVERIFY(QMetaObject::invokeMethod(confirm, "confirmed"));
    QTRY_COMPARE(window->property("flashText").toString(), QStringLiteral("Network drive removed."));
    QFile log(fake + QStringLiteral("/calls.log"));
    QVERIFY(log.open(QIODevice::ReadOnly));
    QVERIFY(log.readAll().contains("remove photos --json"));
    QCOMPARE(tab->property("path").toString(), QDir::homePath()); // moved out of the folder first
}
