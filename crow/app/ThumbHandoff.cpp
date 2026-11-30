#include "ThumbHandoff.h"

#include "CrowPaths.h"
#include "LocationDetector.h"
#include "StallWatch.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMultiHash>
#include <QMutex>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QThreadPool>
#include <QTimer>

#include <memory>

namespace crow {

namespace {

constexpr int kSendDelayMs = 80;       // gather a scroll's worth of requests into one call
constexpr int kGiveUpMs = 120000;      // then show the icon
constexpr int kMaxVisible = 400;
constexpr qint64 kMountsMaxAgeMs = 5000;

class HandoffResponse;

// One request, shared by the response (owned by Qt) and whoever answers it.
struct Waiter
{
    QMutex mutex;
    HandoffResponse *response = nullptr; // cleared when Qt deletes it
    bool done = false;
    QString path;
    ThumbnailCache::Version expected;
    int bucket = 128;
    qint64 since = 0;
};

class HandoffResponse : public QQuickImageResponse
{
public:
    explicit HandoffResponse(std::shared_ptr<Waiter> waiter) : m_waiter(std::move(waiter)) {}
    ~HandoffResponse() override
    {
        QMutexLocker lock(&m_waiter->mutex);
        m_waiter->response = nullptr;
        m_waiter->done = true;
    }

    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }
    QString errorString() const override { return m_error; }
    void cancel() override; // the view no longer wants it (scrolled away)

    std::shared_ptr<Waiter> m_waiter;
    QImage m_image;
    QString m_error;
};

// Answers a request exactly once. Qt deletes the response only after
// finished(), so it is alive while it is emitted.
Q_LOGGING_CATEGORY(lcHandoff, "crow.handoff", QtWarningMsg)

void finish(const std::shared_ptr<Waiter> &w, const QImage &image, const QString &error)
{
    qCDebug(lcHandoff).noquote() << (image.isNull() ? "no thumbnail:" : "thumbnail:") << w->path << error;
    HandoffResponse *r = nullptr;
    {
        QMutexLocker lock(&w->mutex);
        if (w->done || !w->response)
            return;
        w->done = true;
        r = w->response;
        r->m_image = image;
        r->m_error = image.isNull() && error.isEmpty() ? QStringLiteral("no thumbnail") : error;
    }
    Q_EMIT r->finished();
}

bool isDone(const std::shared_ptr<Waiter> &w)
{
    QMutexLocker lock(&w->mutex);
    return w->done;
}

void HandoffResponse::cancel()
{
    finish(m_waiter, {}, QStringLiteral("cancelled"));
}

QThreadPool *cachePool()
{
    // Its own small pool: reading the cache is quick, but must never wait
    // behind omanta's decodes in the global pool.
    static QThreadPool *pool = [] {
        auto *p = new QThreadPool;
        p->setObjectName(QStringLiteral("crow-cache-read"));
        p->setMaxThreadCount(2);
        return p;
    }();
    return pool;
}

bool isSlowPath(const QString &path)
{
    static QMutex mutex;
    static LocationDetector detector;
    static QElapsedTimer age;
    QMutexLocker lock(&mutex);
    if (!age.isValid() || age.elapsed() > kMountsMaxAgeMs) {
        detector = LocationDetector::fromSystem(); // /proc and ~/.config: local reads only
        age.restart();
    }
    return detector.classify(path).kind != LocationKind::Local;
}

QString parentOf(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash > 0 ? path.left(slash) : QStringLiteral("/");
}

// Lives on the main thread: talks to crow-thumbd for the whole process.
class Handoff : public QObject
{
    Q_OBJECT

public:
    // Made once by installThumbnailHandoff(), on the main thread.
    static Handoff *&instance()
    {
        static Handoff *h = nullptr;
        return h;
    }
    Handoff()
    {
        m_sendTimer.setSingleShot(true);
        m_sendTimer.setInterval(kSendDelayMs);
        connect(&m_sendTimer, &QTimer::timeout, this, [this] { send(); });
        m_sweepTimer.setInterval(5000);
        connect(&m_sweepTimer, &QTimer::timeout, this, [this] { sweep(); });

        QDBusConnection bus = QDBusConnection::sessionBus();
        bus.connect(QString::fromLatin1(kThumbdService), QString::fromLatin1(kThumbdPath),
                    QString::fromLatin1(kThumbdInterface), QStringLiteral("Ready"), this,
                    SLOT(onReady(QString,int)));
        bus.connect(QString::fromLatin1(kThumbdService), QString::fromLatin1(kThumbdPath),
                    QString::fromLatin1(kThumbdInterface), QStringLiteral("Unavailable"), this,
                    SLOT(onUnavailable(QString)));
    }

    void wait(const std::shared_ptr<Waiter> &w)
    {
        if (isDone(w))
            return;
        m_waiting.insert(w->path, w);
        m_folder = parentOf(w->path);
        m_bucket = w->bucket;
        if (!m_sendTimer.isActive())
            m_sendTimer.start();
        if (!m_sweepTimer.isActive())
            m_sweepTimer.start();
    }


public Q_SLOTS:
    void onReady(const QString &path, int size)
    {
        const QList<std::shared_ptr<Waiter>> waiters = m_waiting.values(path);
        for (const auto &w : waiters) {
            if (isDone(w)) {
                m_waiting.remove(path, w);
                continue;
            }
            if (w->bucket > size)
                continue; // a smaller size than this view wants; its own Ready follows
            m_waiting.remove(path, w);
            cachePool()->start([w] {
                const QImage image = readCachedThumbnail(w->path, w->expected, w->bucket);
                finish(w, image, image.isNull() ? QStringLiteral("not in the cache") : QString());
            });
        }
    }

    void onUnavailable(const QString &path)
    {
        const QList<std::shared_ptr<Waiter>> waiters = m_waiting.values(path);
        m_waiting.remove(path);
        for (const auto &w : waiters)
            finish(w, {}, QStringLiteral("crow-thumbd has none"));
    }

private:
    void prune()
    {
        for (auto it = m_waiting.begin(); it != m_waiting.end();)
            it = isDone(it.value()) ? m_waiting.erase(it) : std::next(it);
    }

    void send()
    {
        prune();
        QStringList visible;
        for (auto it = m_waiting.cbegin(); it != m_waiting.cend() && visible.size() < kMaxVisible; ++it)
            if (!visible.contains(it.key()))
                visible.append(it.key());
        if (visible.isEmpty() && m_lastSent.isEmpty())
            return;
        m_lastSent = visible;

        QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(kThumbdService),
                                                           QString::fromLatin1(kThumbdPath),
                                                           QString::fromLatin1(kThumbdInterface),
                                                           QStringLiteral("Prioritise"));
        call << visible << m_folder << m_bucket;
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 10000), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, sent = visible](QDBusPendingCallWatcher *self) {
            self->deleteLater();
            if (!self->isError())
                return;
            // No service: nothing will come, so show icons now.
            for (const QString &path : sent) {
                const QList<std::shared_ptr<Waiter>> waiters = m_waiting.values(path);
                m_waiting.remove(path);
                for (const auto &w : waiters)
                    finish(w, {}, QStringLiteral("crow-thumbd not available: ") + self->error().message());
            }
        });
    }

    void sweep()
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        bool changed = false;
        for (auto it = m_waiting.begin(); it != m_waiting.end();) {
            const std::shared_ptr<Waiter> w = it.value();
            if (isDone(w) || now - w->since > kGiveUpMs) {
                finish(w, {}, QStringLiteral("timed out waiting for crow-thumbd"));
                it = m_waiting.erase(it);
                changed = true;
            } else {
                ++it;
            }
        }
        if (changed && !m_sendTimer.isActive())
            m_sendTimer.start(); // the service can drop what nobody waits for
        if (m_waiting.isEmpty() && m_lastSent.isEmpty())
            m_sweepTimer.stop();
    }

    QMultiHash<QString, std::shared_ptr<Waiter>> m_waiting;
    QTimer m_sendTimer;
    QTimer m_sweepTimer;
    QString m_folder;
    int m_bucket = 128;
    QStringList m_lastSent;
};

} // namespace

QImage readCachedThumbnail(const QString &path, const ThumbnailCache::Version &expected, int bucket)
{
    for (int b = bucket; b <= 1024; b *= 2) {
        QImage image(ThumbnailCache::cachePathFor(path, b));
        if (image.isNull())
            continue;
        if (expected.modifiedMSecs > 0) {
            const QString mtime = QString::number(QDateTime::fromMSecsSinceEpoch(expected.modifiedMSecs).toSecsSinceEpoch());
            if (image.text(QStringLiteral("Thumb::MTime")) != mtime)
                continue;
            const QString size = image.text(QStringLiteral("Thumb::Size"));
            if (expected.size >= 0 && !size.isEmpty() && size != QString::number(expected.size))
                continue;
        }
        if (b != bucket && (image.width() > bucket || image.height() > bucket))
            image = image.scaled(bucket, bucket, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return image;
    }
    return {};
}

QQuickImageResponse *handoffResponse(const QString &path, const ThumbnailCache::Version &expected, int size)
{
    if (!Handoff::instance() || !path.startsWith(QLatin1Char('/')) || !isSlowPath(path))
        return nullptr;
    qCDebug(lcHandoff).noquote() << "asked for" << path << "size" << size << "mtime" << expected.modifiedMSecs
                                 << "bytes" << expected.size;
    auto w = std::make_shared<Waiter>();
    w->path = path;
    w->expected = expected;
    w->bucket = ThumbnailCache::bucketFor(size);
    w->since = QDateTime::currentMSecsSinceEpoch();
    auto *response = new HandoffResponse(w);
    w->response = response;
    cachePool()->start([w] {
        const QImage image = readCachedThumbnail(w->path, w->expected, w->bucket);
        if (!image.isNull()) {
            finish(w, image, {});
            return;
        }
        if (isDone(w))
            return;
        Handoff *h = Handoff::instance();
        QMetaObject::invokeMethod(h, [h, w] { h->wait(w); }, Qt::QueuedConnection);
    });
    return response;
}

void installThumbnailHandoff()
{
    if (!Handoff::instance())
        Handoff::instance() = new Handoff; // lives as long as the process
    installStallWatch(); // only with CROW_STALL_LOG set
    ThumbnailProvider::setCrowHook(&handoffResponse);
}

} // namespace crow

#include "ThumbHandoff.moc"
