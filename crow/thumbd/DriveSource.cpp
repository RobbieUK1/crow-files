#include "DriveSource.h"

#include "LocationDetector.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QUrlQuery>

namespace crow {

namespace {

constexpr int kListingTtlSecs = 10 * 60; // thumbnail links last hours; folders change
constexpr int kTimeoutMs = 20000;

QMutex g_registryMutex;
QHash<QString, std::shared_ptr<DriveAccount>> g_accounts;

QNetworkAccessManager *threadNam()
{
    thread_local std::unique_ptr<QNetworkAccessManager> nam;
    if (!nam)
        nam = std::make_unique<QNetworkAccessManager>();
    return nam.get();
}

QString rcloneConfPath()
{
    const QString env = qEnvironmentVariable("RCLONE_CONFIG");
    return env.isEmpty() ? QDir::homePath() + QStringLiteral("/.config/rclone/rclone.conf") : env;
}

// rclone writes RFC 3339 with nanoseconds; Qt wants at most milliseconds.
QDateTime parseTime(QString text)
{
    static const QRegularExpression fraction(QStringLiteral("\\.(\\d{3})\\d*"));
    text.replace(fraction, QStringLiteral(".\\1"));
    return QDateTime::fromString(text, Qt::ISODateWithMs);
}

// rclone shows a '/' inside a Drive name as a full-width solidus.
QString asLocalName(const QString &driveName)
{
    QString name = driveName;
    name.replace(QLatin1Char('/'), QChar(0xFF0F));
    return name;
}

QString parentOf(const QString &path)
{
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    return slash < 0 ? QString() : path.left(slash);
}

QString nameOf(const QString &path)
{
    return path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
}

QString cleanRemotePath(const QString &path)
{
    QString p = QDir::cleanPath(path);
    while (p.startsWith(QLatin1Char('/')))
        p.remove(0, 1);
    return p == QLatin1String(".") ? QString() : p;
}

} // namespace

QString DriveAccount::apiBase()
{
    const QString env = qEnvironmentVariable("CROW_DRIVE_API");
    return env.isEmpty() ? QStringLiteral("https://www.googleapis.com/drive/v3") : env;
}

QString DriveAccount::tokenUrl()
{
    const QString env = qEnvironmentVariable("CROW_OAUTH_TOKEN_URL");
    return env.isEmpty() ? QStringLiteral("https://oauth2.googleapis.com/token") : env;
}

std::shared_ptr<DriveAccount> DriveAccount::forRemote(const QString &remote)
{
    QMutexLocker lock(&g_registryMutex);
    auto it = g_accounts.find(remote);
    if (it != g_accounts.end())
        return it.value();
    std::shared_ptr<DriveAccount> account(new DriveAccount(remote));
    g_accounts.insert(remote, account);
    return account;
}

void DriveAccount::resetAll()
{
    QMutexLocker lock(&g_registryMutex);
    g_accounts.clear();
}

DriveAccount::DriveAccount(const QString &remote)
    : m_remote(remote)
{
    loadConfig();
}

void DriveAccount::loadConfig()
{
    // Read only. Called with m_mutex held, or from the constructor.
    QFile file(rcloneConfPath());
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QHash<QString, QString> s = LocationDetector::parseRcloneSection(file.readAll(), m_remote);
    m_clientId = s.value(QStringLiteral("client_id"));
    m_clientSecret = s.value(QStringLiteral("client_secret"));
    m_rootId = s.value(QStringLiteral("root_folder_id"));
    m_teamDrive = s.value(QStringLiteral("team_drive"));
    const QJsonObject token = QJsonDocument::fromJson(s.value(QStringLiteral("token")).toUtf8()).object();
    const QString access = token.value(QStringLiteral("access_token")).toString();
    const QDateTime expiry = parseTime(token.value(QStringLiteral("expiry")).toString());
    // Keep whichever token lasts longer: ours may be fresher than the file's.
    if (!access.isEmpty() && (m_accessToken.isEmpty() || !m_expiry.isValid() || expiry > m_expiry)) {
        m_accessToken = access;
        m_expiry = expiry;
    }
    const QString refresh = token.value(QStringLiteral("refresh_token")).toString();
    if (!refresh.isEmpty())
        m_refreshToken = refresh;
}

QString DriveAccount::accessToken(QString *error)
{
    QMutexLocker lock(&m_mutex);
    const QDateTime soon = QDateTime::currentDateTimeUtc().addSecs(60);
    if (!m_accessToken.isEmpty() && m_expiry.isValid() && m_expiry > soon)
        return m_accessToken;

    // The running mount refreshes the token and saves it; try that first.
    loadConfig();
    if (!m_accessToken.isEmpty() && m_expiry.isValid() && m_expiry > soon)
        return m_accessToken;

    if (m_refreshToken.isEmpty() || m_clientId.isEmpty()) {
        *error = QStringLiteral("rclone remote \"%1\" has no usable sign-in").arg(m_remote);
        m_state.signedIn = false;
        m_state.lastError = *error;
        return {};
    }

    // Refresh in memory, with the remote's own client. Never saved anywhere.
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("client_id"), m_clientId);
    form.addQueryItem(QStringLiteral("client_secret"), m_clientSecret);
    form.addQueryItem(QStringLiteral("refresh_token"), m_refreshToken);
    form.addQueryItem(QStringLiteral("grant_type"), QStringLiteral("refresh_token"));
    lock.unlock();
    QByteArray reply;
    const Status status = request(QStringLiteral("POST"), QUrl(tokenUrl()),
                                  form.toString(QUrl::FullyEncoded).toUtf8(), false, &reply, error);
    lock.relock();
    if (status != Status::Ok) {
        m_state.signedIn = false;
        m_state.lastError = QStringLiteral("sign-in refresh failed: %1").arg(*error);
        *error = m_state.lastError;
        return {};
    }
    const QJsonObject o = QJsonDocument::fromJson(reply).object();
    m_accessToken = o.value(QStringLiteral("access_token")).toString();
    m_expiry = QDateTime::currentDateTimeUtc().addSecs(o.value(QStringLiteral("expires_in")).toInt(3600));
    if (m_accessToken.isEmpty()) {
        *error = QStringLiteral("sign-in refresh gave no token");
        m_state.signedIn = false;
        m_state.lastError = *error;
    }
    return m_accessToken;
}

DriveAccount::Status DriveAccount::request(const QString &method, const QUrl &url, const QByteArray &body,
                                           bool auth, QByteArray *reply, QString *error)
{
    {
        QMutexLocker lock(&m_mutex);
        if (m_backoffUntil.isValid() && QDateTime::currentDateTimeUtc() < m_backoffUntil) {
            *error = QStringLiteral("Google asked us to slow down");
            return Status::RateLimited;
        }
    }

    QNetworkRequest req(url);
    req.setTransferTimeout(kTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    if (auth) {
        const QString token = accessToken(error);
        if (token.isEmpty())
            return Status::NoAuth;
        req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    }
    if (method == QLatin1String("POST"))
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));

    QNetworkAccessManager *nam = threadNam();
    QNetworkReply *r = method == QLatin1String("POST") ? nam->post(req, body) : nam->get(req);
    QEventLoop loop;
    QObject::connect(r, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();
    const int http = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    *reply = r->readAll();
    const QNetworkReply::NetworkError netError = r->error();
    const QString netMessage = r->errorString();
    r->deleteLater();

    {
        QMutexLocker lock(&m_mutex);
        ++m_state.apiCalls;
    }

    if (http == 200)
        return Status::Ok;
    if (http == 404) {
        *error = QStringLiteral("not found");
        return Status::NotFound;
    }
    const QString reason = QJsonDocument::fromJson(*reply).object().value(QStringLiteral("error")).toObject()
                               .value(QStringLiteral("errors")).toArray().first().toObject()
                               .value(QStringLiteral("reason")).toString();
    if (http == 429 || (http == 403 && reason.contains(QLatin1String("RateLimit"), Qt::CaseInsensitive))) {
        QMutexLocker lock(&m_mutex);
        m_backoffUntil = QDateTime::currentDateTimeUtc().addSecs(60);
        m_state.lastError = QStringLiteral("Google asked us to slow down (pausing a minute)");
        *error = m_state.lastError;
        return Status::RateLimited;
    }
    if (http == 401 && auth) {
        QMutexLocker lock(&m_mutex);
        m_expiry = {}; // force a refresh next time
        *error = QStringLiteral("sign-in was refused");
        m_state.lastError = *error;
        return Status::Failed;
    }
    *error = http > 0 ? QStringLiteral("HTTP %1 %2").arg(http).arg(reason)
                      : QStringLiteral("network: %1 (%2)").arg(netMessage).arg(int(netError));
    return Status::Failed;
}

DriveAccount::Status DriveAccount::listFolder(const QString &folderId, Listing *out, QString *error)
{
    out->children.clear();
    QString pageToken;
    do {
        QUrl url(apiBase() + QStringLiteral("/files"));
        QUrlQuery q;
        q.addQueryItem(QStringLiteral("q"), QStringLiteral("'%1' in parents and trashed = false").arg(folderId));
        q.addQueryItem(QStringLiteral("fields"),
                       QStringLiteral("nextPageToken,files(id,name,mimeType,size,modifiedTime,hasThumbnail,thumbnailLink)"));
        q.addQueryItem(QStringLiteral("pageSize"), QStringLiteral("1000"));
        q.addQueryItem(QStringLiteral("supportsAllDrives"), QStringLiteral("true"));
        q.addQueryItem(QStringLiteral("includeItemsFromAllDrives"), QStringLiteral("true"));
        if (!m_teamDrive.isEmpty()) {
            q.addQueryItem(QStringLiteral("corpora"), QStringLiteral("drive"));
            q.addQueryItem(QStringLiteral("driveId"), m_teamDrive);
        }
        if (!pageToken.isEmpty())
            q.addQueryItem(QStringLiteral("pageToken"), pageToken);
        url.setQuery(q);

        QByteArray reply;
        const Status status = request(QStringLiteral("GET"), url, {}, true, &reply, error);
        if (status != Status::Ok)
            return status;
        const QJsonObject o = QJsonDocument::fromJson(reply).object();
        for (const QJsonValue &v : o.value(QStringLiteral("files")).toArray()) {
            const QJsonObject f = v.toObject();
            DriveFile file;
            file.id = f.value(QStringLiteral("id")).toString();
            file.name = f.value(QStringLiteral("name")).toString();
            file.mimeType = f.value(QStringLiteral("mimeType")).toString();
            file.thumbnailLink = f.value(QStringLiteral("thumbnailLink")).toString();
            file.hasThumbnail = f.value(QStringLiteral("hasThumbnail")).toBool() && !file.thumbnailLink.isEmpty();
            file.size = f.value(QStringLiteral("size")).toString().toLongLong();
            file.modified = parseTime(f.value(QStringLiteral("modifiedTime")).toString());
            // Duplicate names are possible on Drive; like rclone, the first wins.
            const QString key = asLocalName(file.name);
            if (!out->children.contains(key))
                out->children.insert(key, file);
        }
        pageToken = o.value(QStringLiteral("nextPageToken")).toString();
    } while (!pageToken.isEmpty());
    out->fetched = QDateTime::currentDateTimeUtc();
    {
        QMutexLocker lock(&m_mutex);
        m_state.signedIn = true;
        m_state.lastError.clear();
    }
    return Status::Ok;
}

// Called with m_listMutex held.
DriveAccount::Status DriveAccount::folderId(const QString &folderPath, QString *id, QString *error)
{
    if (folderPath.isEmpty()) {
        QMutexLocker lock(&m_mutex);
        *id = !m_rootId.isEmpty() ? m_rootId : !m_teamDrive.isEmpty() ? m_teamDrive : QStringLiteral("root");
        return Status::Ok;
    }
    if (auto it = m_folderIds.constFind(folderPath); it != m_folderIds.cend()) {
        *id = it.value();
        return Status::Ok;
    }
    Listing parent;
    const Status status = cachedListing(parentOf(folderPath), &parent, error);
    if (status != Status::Ok)
        return status;
    const auto child = parent.children.constFind(nameOf(folderPath));
    if (child == parent.children.cend() || !child->isFolder()) {
        *error = QStringLiteral("folder not on Drive: %1").arg(folderPath);
        return Status::NotFound;
    }
    m_folderIds.insert(folderPath, child->id);
    *id = child->id;
    return Status::Ok;
}

// Called with m_listMutex held.
DriveAccount::Status DriveAccount::cachedListing(const QString &folderPath, Listing *out, QString *error)
{
    auto it = m_listings.constFind(folderPath);
    if (it != m_listings.cend() && it->fetched.secsTo(QDateTime::currentDateTimeUtc()) < kListingTtlSecs) {
        *out = it.value();
        return Status::Ok;
    }
    QString id;
    Status status = folderId(folderPath, &id, error);
    if (status != Status::Ok)
        return status;
    status = listFolder(id, out, error);
    if (status == Status::Ok)
        m_listings.insert(folderPath, *out);
    else if (status == Status::NotFound)
        m_folderIds.remove(folderPath); // moved or deleted: look it up again next time
    return status;
}

DriveAccount::Status DriveAccount::lookup(const QString &path, DriveFile *out, QString *error)
{
    const QString clean = cleanRemotePath(path);
    if (clean.isEmpty()) {
        *error = QStringLiteral("no file name");
        return Status::NotFound;
    }
    QMutexLocker lock(&m_listMutex);
    Listing listing;
    const Status status = cachedListing(parentOf(clean), &listing, error);
    if (status != Status::Ok)
        return status;
    const auto it = listing.children.constFind(nameOf(clean));
    if (it == listing.children.cend()) {
        *error = QStringLiteral("not on Drive (yet)");
        return Status::NotFound;
    }
    *out = it.value();
    return Status::Ok;
}

void DriveAccount::invalidateFolderOf(const QString &path)
{
    QMutexLocker lock(&m_listMutex);
    m_listings.remove(parentOf(cleanRemotePath(path)));
}

DriveAccount::Status DriveAccount::thumbnail(const DriveFile &file, int size, QImage *out, QString *error)
{
    if (!file.hasThumbnail) {
        *error = QStringLiteral("Drive has no thumbnail for this file");
        return Status::NotFound;
    }
    // The link ends in "=s220" (the size); ask for the size we need.
    static const QRegularExpression sizeSuffix(QStringLiteral("=s\\d+$"));
    QString link = file.thumbnailLink;
    if (link.contains(sizeSuffix))
        link.replace(sizeSuffix, QStringLiteral("=s%1").arg(size));
    else
        link += QStringLiteral("=s%1").arg(size);

    // Thumbnail links work without sign-in for a few hours; try that first
    // and add it only if refused.
    QByteArray bytes;
    Status status = request(QStringLiteral("GET"), QUrl(link), {}, false, &bytes, error);
    if (status == Status::Failed || status == Status::NotFound)
        status = request(QStringLiteral("GET"), QUrl(link), {}, true, &bytes, error);
    if (status != Status::Ok)
        return status;
    QImage image = QImage::fromData(bytes);
    if (image.isNull()) {
        *error = QStringLiteral("Drive's thumbnail didn't decode");
        return Status::Failed;
    }
    {
        QMutexLocker lock(&m_mutex);
        ++m_state.thumbnailsFetched;
    }
    *out = image;
    return Status::Ok;
}

DriveAccount::Status DriveAccount::changedFolders(QStringList *folders, QString *error)
{
    folders->clear();
    auto get = [&](const QString &path, const QUrlQuery &query, QJsonObject *out) {
        QUrl url(apiBase() + path);
        url.setQuery(query);
        QByteArray reply;
        const Status status = request(QStringLiteral("GET"), url, {}, true, &reply, error);
        if (status == Status::Ok)
            *out = QJsonDocument::fromJson(reply).object();
        return status;
    };
    QUrlQuery common;
    common.addQueryItem(QStringLiteral("supportsAllDrives"), QStringLiteral("true"));
    if (!m_teamDrive.isEmpty())
        common.addQueryItem(QStringLiteral("driveId"), m_teamDrive);

    if (m_rootRealId.isEmpty() && m_rootId.isEmpty() && m_teamDrive.isEmpty()) {
        QUrlQuery q = common;
        q.addQueryItem(QStringLiteral("fields"), QStringLiteral("id"));
        QJsonObject o;
        if (Status st = get(QStringLiteral("/files/root"), q, &o); st != Status::Ok)
            return st;
        m_rootRealId = o.value(QStringLiteral("id")).toString();
    }

    if (m_changesToken.isEmpty()) {
        QJsonObject o;
        if (Status st = get(QStringLiteral("/changes/startPageToken"), common, &o); st != Status::Ok)
            return st;
        m_changesToken = o.value(QStringLiteral("startPageToken")).toString();
        return Status::Ok;
    }

    // Folder ID → path, for the folders we know.
    QHash<QString, QString> byId;
    {
        QMutexLocker lock(&m_listMutex);
        for (auto it = m_folderIds.cbegin(); it != m_folderIds.cend(); ++it)
            byId.insert(it.value(), it.key());
    }
    const QString rootId = !m_rootId.isEmpty() ? m_rootId : !m_teamDrive.isEmpty() ? m_teamDrive : m_rootRealId;
    if (!rootId.isEmpty())
        byId.insert(rootId, QString());

    QSet<QString> changed;
    QString token = m_changesToken;
    while (!token.isEmpty()) {
        QUrlQuery q = common;
        q.addQueryItem(QStringLiteral("pageToken"), token);
        q.addQueryItem(QStringLiteral("pageSize"), QStringLiteral("1000"));
        q.addQueryItem(QStringLiteral("includeItemsFromAllDrives"), QStringLiteral("true"));
        q.addQueryItem(QStringLiteral("fields"),
                       QStringLiteral("nextPageToken,newStartPageToken,changes(fileId,removed,file(parents))"));
        QJsonObject o;
        if (Status st = get(QStringLiteral("/changes"), q, &o); st != Status::Ok)
            return st;
        for (const QJsonValue &v : o.value(QStringLiteral("changes")).toArray()) {
            const QJsonObject c = v.toObject();
            for (const QJsonValue &parent : c.value(QStringLiteral("file")).toObject()
                                                .value(QStringLiteral("parents")).toArray()) {
                const auto it = byId.constFind(parent.toString());
                if (it != byId.cend())
                    changed.insert(it.value());
            }
        }
        if (o.contains(QStringLiteral("newStartPageToken"))) {
            m_changesToken = o.value(QStringLiteral("newStartPageToken")).toString();
            break;
        }
        token = o.value(QStringLiteral("nextPageToken")).toString();
    }

    {
        QMutexLocker lock(&m_listMutex);
        for (const QString &folder : std::as_const(changed))
            m_listings.remove(folder);
    }
    *folders = QStringList(changed.cbegin(), changed.cend());
    folders->sort();
    return Status::Ok;
}

DriveAccount::State DriveAccount::state() const
{
    QMutexLocker lock(&m_mutex);
    return m_state;
}

} // namespace crow
