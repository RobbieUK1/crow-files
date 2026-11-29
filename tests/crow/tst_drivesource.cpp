// crow-files: source 2 against a pretend Google Drive (a tiny HTTP server in
// this test). The real Drive is never contacted.

#include "DriveSource.h"
#include "Renderer.h"
#include "ThumbnailProvider.h"

#include <QBuffer>
#include <QColor>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUrlQuery>

#include <future>

using namespace crow;

namespace {

struct FakeFile
{
    QString id, name, parent, mime;
    bool hasThumbnail = true;
    QDateTime modified;
};

class FakeDrive : public QObject
{
public:
    QTcpServer server;
    QList<FakeFile> files;
    int tokenRefreshes = 0;
    int listings = 0;
    QList<int> thumbSizes;
    bool rateLimited = false;
    QList<QStringList> pendingChanges; // each entry: one changed file's parents
    int changesToken = 1;
    QString issuedToken = QStringLiteral("fresh-token");

    FakeDrive()
    {
        server.listen(QHostAddress::LocalHost);
        connect(&server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *s = server.nextPendingConnection()) {
                connect(s, &QTcpSocket::readyRead, this, [this, s] { onData(s); });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
            }
        });
    }
    QString base() const { return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()); }

private:
    QHash<QTcpSocket *, QByteArray> m_buffers;

    void onData(QTcpSocket *s)
    {
        QByteArray &buf = m_buffers[s];
        buf += s->readAll();
        const qsizetype end = buf.indexOf("\r\n\r\n");
        if (end < 0)
            return;
        const QList<QByteArray> lines = buf.left(end).split('\n');
        qsizetype length = 0;
        QByteArray auth;
        for (const QByteArray &l : lines) {
            const QByteArray t = l.trimmed();
            if (t.toLower().startsWith("content-length:"))
                length = t.mid(15).trimmed().toLongLong();
            if (t.toLower().startsWith("authorization:"))
                auth = t.mid(14).trimmed();
        }
        if (buf.size() < end + 4 + length)
            return;
        const QByteArray body = buf.mid(end + 4, length);
        const QList<QByteArray> requestLine = lines.first().trimmed().split(' ');
        m_buffers.remove(s);
        respond(s, requestLine.value(0), QUrl(QString::fromLatin1(requestLine.value(1))), auth, body);
    }

    void send(QTcpSocket *s, int status, const QByteArray &type, const QByteArray &body)
    {
        QByteArray out = "HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: " + type
                         + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        s->write(out);
        s->disconnectFromHost();
    }

    void respond(QTcpSocket *s, const QByteArray &method, const QUrl &url, const QByteArray &auth, const QByteArray &body)
    {
        const QString path = url.path();
        if (method == "POST" && path == QLatin1String("/token")) {
            const QUrlQuery form(QString::fromUtf8(body));
            if (form.queryItemValue(QStringLiteral("grant_type")) != QLatin1String("refresh_token")
                || form.queryItemValue(QStringLiteral("client_id")) != QLatin1String("cid")
                || form.queryItemValue(QStringLiteral("refresh_token")) != QLatin1String("r1")) {
                send(s, 400, "application/json", "{\"error\":\"invalid_grant\"}");
                return;
            }
            ++tokenRefreshes;
            send(s, 200, "application/json",
                 "{\"access_token\":\"" + issuedToken.toUtf8() + "\",\"expires_in\":3599,\"token_type\":\"Bearer\"}");
            return;
        }
        if (path == QLatin1String("/drive/v3/files/root")) {
            send(s, 200, "application/json", "{\"id\":\"ROOTID\"}");
            return;
        }
        if (path == QLatin1String("/drive/v3/changes/startPageToken")) {
            send(s, 200, "application/json", "{\"startPageToken\":\"" + QByteArray::number(changesToken) + "\"}");
            return;
        }
        if (path == QLatin1String("/drive/v3/changes")) {
            QJsonArray changes;
            for (const QStringList &parents : std::as_const(pendingChanges)) {
                QJsonObject file;
                file.insert(QStringLiteral("parents"), QJsonArray::fromStringList(parents));
                QJsonObject c;
                c.insert(QStringLiteral("fileId"), QStringLiteral("whatever"));
                c.insert(QStringLiteral("file"), file);
                changes.append(c);
            }
            pendingChanges.clear();
            QJsonObject reply;
            reply.insert(QStringLiteral("changes"), changes);
            reply.insert(QStringLiteral("newStartPageToken"), QString::number(++changesToken));
            send(s, 200, "application/json", QJsonDocument(reply).toJson(QJsonDocument::Compact));
            return;
        }
        if (path == QLatin1String("/drive/v3/files")) {
            if (rateLimited) {
                send(s, 403, "application/json",
                     R"({"error":{"code":403,"errors":[{"reason":"userRateLimitExceeded"}]}})");
                return;
            }
            if (auth != "Bearer " + issuedToken.toUtf8()) {
                send(s, 401, "application/json", "{}");
                return;
            }
            ++listings;
            const QString q = QUrlQuery(url).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
            const QString parent = q.section(QLatin1Char('\''), 1, 1);
            QJsonArray out;
            for (const FakeFile &f : std::as_const(files)) {
                if (f.parent != parent)
                    continue;
                QJsonObject o;
                o.insert(QStringLiteral("id"), f.id);
                o.insert(QStringLiteral("name"), f.name);
                o.insert(QStringLiteral("mimeType"), f.mime);
                o.insert(QStringLiteral("modifiedTime"), f.modified.toString(Qt::ISODateWithMs));
                o.insert(QStringLiteral("hasThumbnail"), f.hasThumbnail);
                if (f.hasThumbnail)
                    o.insert(QStringLiteral("thumbnailLink"), base() + QStringLiteral("/thumb/") + f.id + QStringLiteral("=s220"));
                out.append(o);
            }
            QJsonObject reply;
            reply.insert(QStringLiteral("files"), out);
            send(s, 200, "application/json", QJsonDocument(reply).toJson(QJsonDocument::Compact));
            return;
        }
        if (path.startsWith(QLatin1String("/thumb/"))) {
            const QString rest = path.mid(7);
            const QString id = rest.section(QLatin1Char('='), 0, 0);
            const int size = rest.section(QStringLiteral("=s"), 1).toInt();
            thumbSizes.append(size);
            // Drive never upscales: an 800x600 original at most.
            QImage image(qMin(size, 800), qMin(size, 800) * 3 / 4, QImage::Format_RGB32);
            image.fill(QColor::fromHsv(qHash(id) % 360, 200, 200));
            QByteArray png;
            QBuffer b(&png);
            b.open(QIODevice::WriteOnly);
            image.save(&b, "PNG");
            send(s, 200, "image/png", png);
            return;
        }
        send(s, 404, "text/plain", "no");
    }
};

const QDateTime kWhen = QDateTime(QDate(2024, 5, 1), QTime(12, 0, 0, 250), QTimeZone::UTC);

} // namespace

class TestDriveSource : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    std::unique_ptr<FakeDrive> m_drive;
    QString m_mnt, m_conf;
    QByteArray m_confHash;

    QString local(const QString &rel) const { return m_mnt + QLatin1Char('/') + rel; }

    void makeLocal(const QString &rel, bool readable, const QDateTime &mtime = kWhen)
    {
        const QString p = local(rel);
        QDir().mkpath(QFileInfo(p).absolutePath());
        QImage image(400, 300, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(p, "PNG"));
        QFile f(p);
        QVERIFY(f.open(QIODevice::ReadWrite));
        QVERIFY(f.setFileTime(mtime, QFileDevice::FileModificationTime));
        f.close();
        if (!readable)
            QVERIFY(QFile::setPermissions(p, QFileDevice::Permissions()));
    }

    // Blocking calls need the server (on this thread) to keep running.
    RenderResult renderAsync(const QString &rel, const QString &remote = QStringLiteral("gd"),
                             const QList<int> &buckets = { 128, 256 })
    {
        RenderRequest r { local(rel), LocationKind::Drive, buckets, 0, remote, rel };
        auto future = std::async(std::launch::async, [r] { return render(r); });
        QTest::qWaitFor([&] { return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 20000);
        return future.get();
    }

    QByteArray hashConf() const
    {
        QFile f(m_conf);
        f.open(QIODevice::ReadOnly);
        return QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256)
               + QByteArray::number(QFileInfo(m_conf).lastModified().toMSecsSinceEpoch());
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("XDG_CACHE_HOME", m_dir.filePath(QStringLiteral("cache")).toUtf8());
        m_mnt = m_dir.filePath(QStringLiteral("GoogleDrive"));
        m_conf = m_dir.filePath(QStringLiteral("rclone.conf"));
        QFile conf(m_conf);
        QVERIFY(conf.open(QIODevice::WriteOnly));
        conf.write("[gd]\ntype = drive\nclient_id = cid\nclient_secret = sec\nscope = drive\n"
                   "token = {\"access_token\":\"stale\",\"token_type\":\"Bearer\",\"refresh_token\":\"r1\","
                   "\"expiry\":\"2020-01-01T00:00:00.123456789Z\"}\nteam_drive =\n\n"
                   "[nosignin]\ntype = drive\n");
        conf.close();
        qputenv("RCLONE_CONFIG", m_conf.toUtf8());

        makeLocal(QStringLiteral("Shop/a.jpg"), false);
        makeLocal(QStringLiteral("Shop/b.png"), false);
        makeLocal(QStringLiteral("Shop/2024/c.jpg"), false);
        makeLocal(QStringLiteral("Shop/x／y.jpg"), false);
        makeLocal(QStringLiteral("Shop/local-only.png"), true);
        makeLocal(QStringLiteral("Shop/nothumb.png"), true);
        makeLocal(QStringLiteral("Shop/edited.png"), true, kWhen.addSecs(3600));
        m_confHash = hashConf();
    }

    void init()
    {
        DriveAccount::resetAll();
        m_drive = std::make_unique<FakeDrive>();
        const QString folder = QStringLiteral("application/vnd.google-apps.folder");
        m_drive->files = {
            { QStringLiteral("F1"), QStringLiteral("Shop"), QStringLiteral("root"), folder, false, kWhen },
            { QStringLiteral("A"), QStringLiteral("a.jpg"), QStringLiteral("F1"), QStringLiteral("image/jpeg"), true, kWhen },
            { QStringLiteral("B"), QStringLiteral("b.png"), QStringLiteral("F1"), QStringLiteral("image/png"), true, kWhen },
            { QStringLiteral("S"), QStringLiteral("x/y.jpg"), QStringLiteral("F1"), QStringLiteral("image/jpeg"), true, kWhen },
            { QStringLiteral("N"), QStringLiteral("nothumb.png"), QStringLiteral("F1"), QStringLiteral("image/png"), false, kWhen },
            { QStringLiteral("E"), QStringLiteral("edited.png"), QStringLiteral("F1"), QStringLiteral("image/png"), true, kWhen },
            { QStringLiteral("F2"), QStringLiteral("2024"), QStringLiteral("F1"), folder, false, kWhen },
            { QStringLiteral("C"), QStringLiteral("c.jpg"), QStringLiteral("F2"), QStringLiteral("image/jpeg"), true, kWhen },
        };
        qputenv("CROW_DRIVE_API", (m_drive->base() + QStringLiteral("/drive/v3")).toUtf8());
        qputenv("CROW_OAUTH_TOKEN_URL", (m_drive->base() + QStringLiteral("/token")).toUtf8());
        QDir(m_dir.filePath(QStringLiteral("cache"))).removeRecursively();
    }

    void cleanup() { QCOMPARE(hashConf(), m_confHash); } // rclone.conf never written

    void usesDrivesThumbnailWithoutReadingTheFile()
    {
        // The local copies are unreadable: success proves nothing was read.
        RenderResult r = renderAsync(QStringLiteral("Shop/a.jpg"));
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("made"));
        QCOMPARE(r.source, QStringLiteral("drive"));
        QCOMPARE(r.buckets, QList<int>({ 128, 256 }));
        QVERIFY(!ThumbnailCache::loadValid(local(QStringLiteral("Shop/a.jpg")), 256).isNull());
        QCOMPARE(m_drive->thumbSizes, QList<int>({ 256 })); // fetched once, at the largest size
        QCOMPARE(m_drive->tokenRefreshes, 1);               // the stale token was refreshed
        QCOMPARE(m_drive->listings, 2);                     // root, then Shop

        // Same folder again: no new listing, no new sign-in.
        r = renderAsync(QStringLiteral("Shop/b.png"));
        QCOMPARE(r.source, QStringLiteral("drive"));
        QCOMPARE(m_drive->listings, 2);
        QCOMPARE(m_drive->tokenRefreshes, 1);

        const auto state = DriveAccount::forRemote(QStringLiteral("gd"))->state();
        QVERIFY(state.signedIn);
        QCOMPARE(state.thumbnailsFetched, 2);
    }

    void nestedFoldersAndOddNames()
    {
        QCOMPARE(renderAsync(QStringLiteral("Shop/2024/c.jpg")).source, QStringLiteral("drive"));
        // A '/' in a Drive name shows up locally as '／'.
        QCOMPARE(renderAsync(QStringLiteral("Shop/x／y.jpg")).source, QStringLiteral("drive"));
    }

    void fallsBackWhenDriveCantHelp()
    {
        // Not uploaded yet, no thumbnail on Drive, or changed since Drive's
        // copy: the file itself is read instead.
        QCOMPARE(renderAsync(QStringLiteral("Shop/local-only.png")).source, QStringLiteral("decode"));
        QCOMPARE(renderAsync(QStringLiteral("Shop/nothumb.png")).source, QStringLiteral("decode"));
        QCOMPARE(renderAsync(QStringLiteral("Shop/edited.png")).source, QStringLiteral("decode"));
    }

    void fallsBackWithoutSignIn()
    {
        const RenderResult r = renderAsync(QStringLiteral("Shop/local-only.png"), QStringLiteral("nosignin"));
        QCOMPARE(r.source, QStringLiteral("decode"));
        QVERIFY(!DriveAccount::forRemote(QStringLiteral("nosignin"))->state().signedIn);
        QCOMPARE(m_drive->listings, 0);
    }

    void changesFeedNamesChangedFolders()
    {
        auto account = DriveAccount::forRemote(QStringLiteral("gd"));
        auto changed = [&](QStringList *folders) {
            QString error;
            auto future = std::async(std::launch::async, [&] { return account->changedFolders(folders, &error); });
            QTest::qWaitFor([&] { return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 20000);
            return future.get();
        };
        QStringList folders;
        QCOMPARE(changed(&folders), DriveAccount::Status::Ok); // first call: just the starting point
        QVERIFY(folders.isEmpty());

        renderAsync(QStringLiteral("Shop/2024/c.jpg")); // now Shop and Shop/2024 are known
        const int listings = m_drive->listings;
        m_drive->pendingChanges = { { QStringLiteral("F2") }, { QStringLiteral("ROOTID") },
                                    { QStringLiteral("SOMEWHERE-ELSE") } };
        QCOMPARE(changed(&folders), DriveAccount::Status::Ok);
        QCOMPARE(folders, QStringList({ QString(), QStringLiteral("Shop/2024") }));

        // The changed folder is listed afresh next time; nothing else is.
        QDir(m_dir.filePath(QStringLiteral("cache"))).removeRecursively();
        renderAsync(QStringLiteral("Shop/2024/c.jpg"));
        QCOMPARE(m_drive->listings, listings + 1);

        QCOMPARE(changed(&folders), DriveAccount::Status::Ok);
        QVERIFY(folders.isEmpty());
    }

    void waitsWhenGoogleIsBusy()
    {
        m_drive->rateLimited = true;
        const RenderResult r = renderAsync(QStringLiteral("Shop/local-only.png"));
        // Retried later, not downloaded now.
        QCOMPARE(outcomeName(r.outcome), QStringLiteral("error"));
        QVERIFY2(r.detail.contains(QLatin1String("slow down")), qPrintable(r.detail));
        QVERIFY(ThumbnailCache::loadValid(local(QStringLiteral("Shop/local-only.png")), 128).isNull());
        // And stays backed off without asking again.
        const int before = m_drive->listings;
        m_drive->rateLimited = false;
        QCOMPARE(outcomeName(renderAsync(QStringLiteral("Shop/a.jpg")).outcome), QStringLiteral("error"));
        QCOMPARE(m_drive->listings, before);
    }
};

QTEST_GUILESS_MAIN(TestDriveSource)
#include "tst_drivesource.moc"
