#include "Appearance.h"

#include "CrowPaths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QThreadPool>

#include <toml++/toml.hpp>

Q_LOGGING_CATEGORY(lcAppearance, "crow.appearance")

namespace crow {

namespace {

struct ConfigError
{
    QString message;
};

[[noreturn]] void fail(const toml::node *node, const QString &message)
{
    if (node && node->source().begin.line > 0)
        throw ConfigError { QStringLiteral("line %1: %2").arg(node->source().begin.line).arg(message) };
    throw ConfigError { message };
}

void rejectUnknownKeys(const toml::table &table, std::initializer_list<std::string_view> known, const QString &where)
{
    for (const auto &[key, node] : table) {
        if (std::find(known.begin(), known.end(), key.str()) == known.end())
            fail(&node, QStringLiteral("unknown setting \"%1\"%2")
                            .arg(QString::fromUtf8(key.str().data(), qsizetype(key.str().size())), where));
    }
}

} // namespace

bool AppearanceValues::parse(const QByteArray &text, AppearanceValues *out, QString *error)
{
    AppearanceValues values;
    try {
        const toml::table root = toml::parse(std::string_view(text.constData(), size_t(text.size())));
        rejectUnknownKeys(root, { "appearance" }, QString());
        if (const toml::node *node = root.get("appearance")) {
            const toml::table *appearance = node->as_table();
            if (!appearance)
                fail(node, QStringLiteral("\"appearance\" should be a section: [appearance]"));
            rejectUnknownKeys(*appearance, { "zoom", "sidebar_width", "oled", "picker_preview" }, QStringLiteral(" in [appearance]"));
            if (const toml::node *zoom = appearance->get("zoom")) {
                const auto v = zoom->value_exact<int64_t>();
                if (!v || *v < Appearance::kMinZoom || *v > Appearance::kMaxZoom)
                    fail(zoom, QStringLiteral("zoom should be a whole number from %1 to %2 (a percentage)")
                                   .arg(Appearance::kMinZoom)
                                   .arg(Appearance::kMaxZoom));
                values.zoomPercent = int(*v);
            }
            if (const toml::node *width = appearance->get("sidebar_width")) {
                const auto v = width->value_exact<int64_t>();
                if (!v || *v < Appearance::kMinSidebar || *v > Appearance::kMaxSidebar)
                    fail(width, QStringLiteral("sidebar_width should be a whole number from %1 to %2")
                                    .arg(Appearance::kMinSidebar)
                                    .arg(Appearance::kMaxSidebar));
                values.sidebarWidth = int(*v);
            }
            if (const toml::node *oled = appearance->get("oled")) {
                const auto v = oled->value_exact<bool>();
                if (!v)
                    fail(oled, QStringLiteral("oled should be true or false"));
                values.oled = *v;
            }
            if (const toml::node *preview = appearance->get("picker_preview")) {
                const auto v = preview->value_exact<bool>();
                if (!v)
                    fail(preview, QStringLiteral("picker_preview should be true or false"));
                values.pickerPreview = *v;
            }
        }
    } catch (const toml::parse_error &e) {
        const auto line = e.source().begin.line;
        const QString what = QString::fromUtf8(e.description().data(), qsizetype(e.description().size()));
        *error = line > 0 ? QStringLiteral("line %1: %2").arg(line).arg(what) : what;
        return false;
    } catch (const ConfigError &e) {
        *error = e.message;
        return false;
    }
    *out = values;
    return true;
}

QByteArray AppearanceValues::render() const
{
    return QStringLiteral(
               "# Crow Files settings. Changes here apply at once; a mistake keeps the\n"
               "# last good settings and the window says which line is wrong.\n"
               "\n"
               "[appearance]\n"
               "# Size of text and icons in every window, as a percentage: 50 to 300.\n"
               "# Ctrl + and Ctrl - (or Ctrl + scroll) change it in steps of 10.\n"
               "zoom = %1\n"
               "\n"
               "# Width of the sidebar at 100% zoom (drag its right edge to change it;\n"
               "# double-click the edge for the usual %3). 120 to 600.\n"
               "sidebar_width = %2\n"
               "\n"
               "# OLED mode: keep the Omarchy theme's colours but make the backgrounds\n"
               "# true black. true or false.\n"
               "oled = %4\n"
               "\n"
               "# The file chooser's preview panel (Open dialogs of other apps): the\n"
               "# panel button there switches it. true or false.\n"
               "picker_preview = %5\n")
        .arg(zoomPercent)
        .arg(sidebarWidth)
        .arg(Appearance::kDefaultSidebar)
        .arg(oled ? QStringLiteral("true") : QStringLiteral("false"))
        .arg(pickerPreview ? QStringLiteral("true") : QStringLiteral("false"))
        .toUtf8();
}

Appearance &Appearance::instance()
{
    static Appearance *appearance = [] {
        // CROW_SETTINGS_FILE: tests point it at a temp file, never the real one.
        const QString override = qEnvironmentVariable("CROW_SETTINGS_FILE");
        auto *a = new Appearance(override.isEmpty() ? configDir() + QStringLiteral("/settings.toml") : override);
        if (QCoreApplication *app = QCoreApplication::instance())
            QObject::connect(app, &QCoreApplication::aboutToQuit, a, &Appearance::flush);
        return a;
    }();
    return *appearance;
}

Appearance::Appearance(const QString &path, QObject *parent)
    : QObject(parent)
    , m_path(path)
{
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(400); // a burst of Ctrl+scroll is one write
    connect(&m_saveTimer, &QTimer::timeout, this, &Appearance::flush);

    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(100); // editors save in several steps
    connect(&m_reloadTimer, &QTimer::timeout, this, [this] {
        load();
        watch();
    });
    const auto poke = [this] { m_reloadTimer.start(); };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, poke);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, poke);

    load(); // a few hundred bytes from the local config folder
    watch();
}

void Appearance::watch()
{
    const QString dir = QFileInfo(m_path).absolutePath();
    if (QDir(dir).exists() && !m_watcher.directories().contains(dir))
        m_watcher.addPath(dir);
    if (QFile::exists(m_path) && !m_watcher.files().contains(m_path))
        m_watcher.addPath(m_path);
}

void Appearance::load()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        setProblem(QString()); // no file: the defaults, written on first change
        return;
    }
    const QByteArray text = file.read(256 * 1024);
    if (text == m_lastWritten || m_saveTimer.isActive())
        return; // our own write, or one of ours is about to replace it
    AppearanceValues values;
    QString error;
    if (!AppearanceValues::parse(text, &values, &error)) {
        qCWarning(lcAppearance).noquote() << m_path << error;
        setProblem(QStringLiteral("settings.toml %1").arg(error));
        return; // keep the last good settings
    }
    setProblem(QString());
    if (values != m_values) {
        const AppearanceValues before = m_values;
        m_values = values;
        if (values.zoomPercent != before.zoomPercent)
            Q_EMIT zoomChanged();
        if (values.sidebarWidth != before.sidebarWidth)
            Q_EMIT sidebarWidthChanged();
        if (values.oled != before.oled)
            Q_EMIT oledChanged();
        if (values.pickerPreview != before.pickerPreview)
            Q_EMIT pickerPreviewChanged();
        Q_EMIT changed();
    }
}

void Appearance::setProblem(const QString &problem)
{
    if (problem == m_problem)
        return;
    m_problem = problem;
    Q_EMIT problemChanged();
}

void Appearance::setZoomPercent(int percent)
{
    percent = std::clamp(percent, kMinZoom, kMaxZoom);
    if (percent == m_values.zoomPercent)
        return;
    m_values.zoomPercent = percent;
    Q_EMIT zoomChanged();
    Q_EMIT changed();
    m_saveTimer.start();
}

void Appearance::setSidebarWidth(int width)
{
    width = std::clamp(width, kMinSidebar, kMaxSidebar);
    if (width == m_values.sidebarWidth)
        return;
    m_values.sidebarWidth = width;
    Q_EMIT sidebarWidthChanged();
    Q_EMIT changed();
    m_saveTimer.start();
}

void Appearance::setOled(bool oled)
{
    if (oled == m_values.oled)
        return;
    m_values.oled = oled;
    Q_EMIT oledChanged();
    Q_EMIT changed();
    m_saveTimer.start();
}

void Appearance::setPickerPreview(bool on)
{
    if (on == m_values.pickerPreview)
        return;
    m_values.pickerPreview = on;
    Q_EMIT pickerPreviewChanged();
    Q_EMIT changed();
    m_saveTimer.start();
}

void Appearance::flush()
{
    m_saveTimer.stop();
    const QByteArray text = m_values.render();
    if (text == m_lastWritten)
        return;
    m_lastWritten = text;
    setProblem(QString()); // the file now holds good settings again
    const QString path = m_path;
    // Off the window's thread; the watcher sees our own write and skips it.
    QThreadPool::globalInstance()->start([path, text] {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size() || !file.commit())
            qCWarning(lcAppearance) << "couldn't save" << path << file.errorString();
    });
}

} // namespace crow

#include "moc_Appearance.cpp" // own object file: using one class never pulls in the others
