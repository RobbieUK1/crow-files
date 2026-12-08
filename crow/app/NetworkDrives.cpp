#include "NetworkDrives.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

namespace crow {

namespace {

QJsonObject lastJsonLine(QProcess *p)
{
    const QString all = QString::fromUtf8(p->readAllStandardOutput()).trimmed();
    return QJsonDocument::fromJson(all.section(QLatin1Char('\n'), -1).toUtf8()).object();
}

QString errorOf(QProcess *p, const QJsonObject &answer)
{
    const QString error = answer.value(QLatin1String("error")).toString();
    if (!error.isEmpty())
        return error;
    const QString said = QString::fromUtf8(p->readAllStandardError()).trimmed();
    if (!said.isEmpty())
        return said.section(QLatin1Char('\n'), -1).remove(QStringLiteral("crow-netdrive: "));
    return p->error() == QProcess::FailedToStart ? QStringLiteral("crow-netdrive isn't installed")
                                                 : QStringLiteral("it didn't work");
}

} // namespace

NetworkDrives &NetworkDrives::instance()
{
    static NetworkDrives *drives = new NetworkDrives;
    return *drives;
}

NetworkDrives::NetworkDrives(QObject *parent)
    : QObject(parent)
{
}

QString NetworkDrives::program()
{
    const QString override = qEnvironmentVariable("CROW_NETDRIVE_BIN");
    if (!override.isEmpty())
        return override;
    const QString built = QCoreApplication::applicationDirPath() + QStringLiteral("/crow/crow-netdrive");
    if (QFileInfo(built).isExecutable())
        return built;
    return QStandardPaths::findExecutable(QStringLiteral("crow-netdrive"));
}

bool NetworkDrives::available() const
{
    return !program().isEmpty();
}

QProcess *NetworkDrives::start(const QStringList &args, const QByteArray &input)
{
    auto *p = new QProcess(this);
    p->start(program(), args);
    p->write(input);
    p->closeWriteChannel();
    return p;
}

void NetworkDrives::refresh()
{
    if (m_list || !available())
        return;
    m_list = start({ QStringLiteral("list"), QStringLiteral("--json") }, {});
    QProcess *p = m_list;
    connect(p, &QProcess::finished, this, [this, p] {
        const QJsonObject answer = lastJsonLine(p);
        p->deleteLater();
        if (answer.isEmpty())
            return;
        m_drives = answer.value(QLatin1String("drives")).toArray().toVariantList();
        m_others = answer.value(QLatin1String("others")).toArray().toVariantList();
        m_keys.clear();
        for (const QJsonValue &key : answer.value(QLatin1String("keys")).toArray())
            m_keys << key.toString();
        Q_EMIT changed();
    });
    connect(p, &QProcess::errorOccurred, p, [p](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            p->deleteLater();
    });
}

QString NetworkDrives::driveAt(const QString &path) const
{
    const QString clean = QDir::cleanPath(path);
    for (const QVariant &v : m_drives) {
        const QVariantMap drive = v.toMap();
        if (drive.value(QStringLiteral("mountPoint")).toString() == clean)
            return drive.value(QStringLiteral("id")).toString();
    }
    return {};
}

void NetworkDrives::findShares(const QString &server, const QString &user, const QString &password)
{
    if (m_shares) {
        m_shares->disconnect(this);
        m_shares->kill();
        m_shares->deleteLater();
    }
    QStringList args { QStringLiteral("shares"), server.trimmed(), QStringLiteral("--json") };
    if (!user.trimmed().isEmpty())
        args << QStringLiteral("--user") << user.trimmed();
    m_shares = start(args, user.trimmed().isEmpty() ? QByteArray() : password.toUtf8() + '\n');
    QProcess *p = m_shares;
    connect(p, &QProcess::finished, this, [this, p] {
        const QJsonObject answer = lastJsonLine(p);
        if (answer.value(QLatin1String("ok")).toBool())
            Q_EMIT sharesFound(answer.value(QLatin1String("shares")).toVariant().toStringList(), QString());
        else
            Q_EMIT sharesFound({}, errorOf(p, answer));
        p->deleteLater();
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        Q_EMIT sharesFound({}, QStringLiteral("crow-netdrive isn't installed"));
        p->deleteLater();
    });
}

void NetworkDrives::add(const QVariantMap &drive, const QString &password)
{
    if (m_job)
        return;
    const QJsonObject request { { QStringLiteral("drive"), QJsonObject::fromVariantMap(drive) },
                                { QStringLiteral("password"), password } };
    m_job = start({ QStringLiteral("add"), QStringLiteral("--json") }, QJsonDocument(request).toJson(QJsonDocument::Compact));
    QProcess *p = m_job;
    Q_EMIT busyChanged();
    const auto done = [this, p] {
        if (m_job != p)
            return;
        const QJsonObject answer = lastJsonLine(p);
        const bool ok = answer.value(QLatin1String("ok")).toBool();
        m_job = nullptr;
        p->deleteLater();
        Q_EMIT busyChanged();
        Q_EMIT finished(QStringLiteral("add"), ok, ok ? QString() : errorOf(p, answer),
                        answer.value(QLatin1String("mountPoint")).toString(), answer.value(QLatin1String("cancelled")).toBool());
        refresh();
    };
    connect(p, &QProcess::finished, this, done);
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done();
    });
}

void NetworkDrives::remove(const QString &id)
{
    if (m_job)
        return;
    m_job = start({ QStringLiteral("remove"), id, QStringLiteral("--json") }, {});
    QProcess *p = m_job;
    Q_EMIT busyChanged();
    const auto done = [this, p] {
        if (m_job != p)
            return;
        const QJsonObject answer = lastJsonLine(p);
        const bool ok = answer.value(QLatin1String("ok")).toBool();
        m_job = nullptr;
        p->deleteLater();
        Q_EMIT busyChanged();
        Q_EMIT finished(QStringLiteral("remove"), ok, ok ? QString() : errorOf(p, answer),
                        answer.value(QLatin1String("mountPoint")).toString(), answer.value(QLatin1String("cancelled")).toBool());
        refresh();
    };
    connect(p, &QProcess::finished, this, done);
    connect(p, &QProcess::errorOccurred, this, [done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            done();
    });
}

} // namespace crow
