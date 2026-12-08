#pragma once

// crow-files: the look settings in ~/.config/crow-files/settings.toml (spec:
// "Sizing and zoom", "Configuration files").
//
// Phase 3 step 1: one zoom level for every window, 50%–300% in 10% steps,
// the sidebar's width, and OLED mode (true-black backgrounds).
// QML reaches it through Platform.crowAppearance; qml/Sizes.qml turns it
// into the size tokens every view takes its sizes from.
//
// The file is ours: hand edits reload live, a file with a mistake keeps the
// last good settings and says what's wrong (`problem`), and the app rewrites
// it (with its comments) when a setting changes from inside the app.

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

namespace crow {

struct AppearanceValues
{
    int zoomPercent = 100;
    int sidebarWidth = 200; // px at 100% zoom
    bool oled = false;      // true-black backgrounds over the Omarchy theme
    bool pickerPreview = false; // the file chooser's preview panel (off: owner, 2026-12-08)

    bool operator==(const AppearanceValues &) const = default;

    // Parses settings.toml. On failure returns false and sets *error to a
    // message starting "line N:" where the line is known.
    static bool parse(const QByteArray &text, AppearanceValues *out, QString *error);
    QByteArray render() const;
};

class Appearance : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int zoomPercent READ zoomPercent WRITE setZoomPercent NOTIFY zoomChanged)
    Q_PROPERTY(qreal zoom READ zoom NOTIFY zoomChanged)
    Q_PROPERTY(int minimumZoom READ minimumZoom CONSTANT)
    Q_PROPERTY(int maximumZoom READ maximumZoom CONSTANT)
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    // The sidebar's width at 100% (dragging its edge sets it; zoom scales it).
    Q_PROPERTY(int sidebarWidth READ sidebarWidth WRITE setSidebarWidth NOTIFY sidebarWidthChanged)
    Q_PROPERTY(int defaultSidebarWidth READ defaultSidebarWidth CONSTANT)
    // OLED mode: the theme's colours, with true-black backgrounds.
    Q_PROPERTY(bool oled READ oled WRITE setOled NOTIFY oledChanged)
    // The file chooser's preview panel: off unless switched on there (remembered).
    Q_PROPERTY(bool pickerPreview READ pickerPreview WRITE setPickerPreview NOTIFY pickerPreviewChanged)

public:
    static constexpr int kMinZoom = 50;
    static constexpr int kMaxZoom = 300;
    static constexpr int kZoomStep = 10;
    static constexpr int kMinSidebar = 120;
    static constexpr int kMaxSidebar = 600;
    static constexpr int kDefaultSidebar = 200;

    static Appearance &instance();
    // For tests: a separate instance on another file.
    explicit Appearance(const QString &path, QObject *parent = nullptr);

    int zoomPercent() const { return m_values.zoomPercent; }
    qreal zoom() const { return m_values.zoomPercent / 100.0; }
    int minimumZoom() const { return kMinZoom; }
    int maximumZoom() const { return kMaxZoom; }
    QString problem() const { return m_problem; }
    QString path() const { return m_path; }
    int sidebarWidth() const { return m_values.sidebarWidth; }
    int defaultSidebarWidth() const { return kDefaultSidebar; }
    void setSidebarWidth(int width);
    bool oled() const { return m_values.oled; }
    void setOled(bool oled);
    bool pickerPreview() const { return m_values.pickerPreview; }
    void setPickerPreview(bool on);

    void setZoomPercent(int percent);
    Q_INVOKABLE void zoomIn() { setZoomPercent(snapped(zoomPercent()) + kZoomStep); }
    Q_INVOKABLE void zoomOut() { setZoomPercent(snapped(zoomPercent()) - kZoomStep); }
    Q_INVOKABLE void resetZoom() { setZoomPercent(100); }

    // Writes any pending change now (tests, and on exit).
    void flush();

Q_SIGNALS:
    void changed(); // any setting
    void zoomChanged();
    void sidebarWidthChanged();
    void oledChanged();
    void pickerPreviewChanged();
    void problemChanged();

private:
    static int snapped(int percent) { return (percent + kZoomStep / 2) / kZoomStep * kZoomStep; }
    void load();
    void watch();
    void setProblem(const QString &problem);

    QString m_path;
    AppearanceValues m_values;
    QString m_problem;
    QByteArray m_lastWritten;
    QFileSystemWatcher m_watcher;
    QTimer m_saveTimer;
    QTimer m_reloadTimer;
};

} // namespace crow
