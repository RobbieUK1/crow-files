#include "FolderMemory.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>

namespace crow {

namespace {

constexpr quint32 kMagic = 0x43524c31; // "CRL1"
constexpr quint32 kFormat = 1;
constexpr int kKeepFolders = 3000; // oldest beyond this are dropped

QThreadPool &pool()
{
    // One thread: saves happen in order, and never more than one at a time.
    static QThreadPool *p = [] {
        auto *tp = new QThreadPool;
        tp->setMaxThreadCount(1);
        tp->setExpiryTimeout(30000);
        return tp;
    }();
    return *p;
}

QString fileFor(const QString &folder)
{
    const QByteArray hash = QCryptographicHash::hash(folder.toUtf8(), QCryptographicHash::Sha1).toHex();
    return folderMemoryDir() + QLatin1Char('/') + QString::fromLatin1(hash);
}

void prune(const QString &dir)
{
    QFileInfoList files = QDir(dir).entryInfoList(QDir::Files, QDir::Time); // newest first
    for (qsizetype i = kKeepFolders; i < files.size(); ++i)
        QFile::remove(files.at(i).absoluteFilePath());
}

QDataStream &operator<<(QDataStream &out, const FileEntry &e)
{
    out << e.name << e.displayName << e.isDir << e.isHidden << e.isBackup << e.isSymlink << e.size
        << e.modified << e.created << e.accessed << e.owner << e.group << e.mode << e.contentType
        << e.typeDescription << e.iconNames << e.targetPath << e.isPlaceLink;
    return out;
}

QDataStream &operator>>(QDataStream &in, FileEntry &e)
{
    in >> e.name >> e.displayName >> e.isDir >> e.isHidden >> e.isBackup >> e.isSymlink >> e.size >> e.modified
        >> e.created >> e.accessed >> e.owner >> e.group >> e.mode >> e.contentType >> e.typeDescription
        >> e.iconNames >> e.targetPath >> e.isPlaceLink;
    return in;
}

} // namespace

QString folderMemoryDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
        + QStringLiteral("/crow-files/listings");
}

void rememberFolder(const QString &folder, const QList<FileEntry> &entries)
{
    pool().start([folder, entries] {
        const QString dir = folderMemoryDir();
        if (!QDir().mkpath(dir))
            return;
        QFile::setPermissions(dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        QSaveFile file(fileFor(folder));
        if (!file.open(QIODevice::WriteOnly))
            return;
        file.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
        QDataStream out(&file);
        out.setVersion(QDataStream::Qt_6_5);
        out << kMagic << kFormat << folder << QDateTime::currentDateTimeUtc() << quint32(entries.size());
        for (const FileEntry &e : entries)
            out << e;
        if (out.status() == QDataStream::Ok && file.commit()) {
            static int saves = 0;
            if (++saves % 50 == 1)
                prune(dir);
        }
    });
}

void recallFolder(const QString &folder, QObject *context, std::function<void(const RememberedFolder &)> done)
{
    QPointer<QObject> guard(context);
    pool().start([folder, guard, done = std::move(done)] {
        RememberedFolder result;
        QFile file(fileFor(folder));
        if (file.open(QIODevice::ReadOnly)) {
            QDataStream in(&file);
            in.setVersion(QDataStream::Qt_6_5);
            quint32 magic = 0, format = 0, count = 0;
            QString savedFor;
            QDateTime savedAt;
            in >> magic >> format >> savedFor >> savedAt >> count;
            if (in.status() == QDataStream::Ok && magic == kMagic && format == kFormat && savedFor == folder
                && count <= 1000000) {
                QList<FileEntry> entries;
                entries.reserve(count);
                for (quint32 i = 0; i < count && in.status() == QDataStream::Ok; ++i) {
                    FileEntry e;
                    in >> e;
                    entries.append(std::move(e));
                }
                if (in.status() == QDataStream::Ok) {
                    result.found = true;
                    result.savedAt = savedAt;
                    result.entries = std::move(entries);
                }
            }
        }
        // Back on the main thread; `guard` is only looked at there.
        QMetaObject::invokeMethod(QCoreApplication::instance(), [guard, done, result] {
                if (guard)
                    done(result);
            }, Qt::QueuedConnection);
    });
}

void waitForFolderMemory()
{
    pool().waitForDone();
}

} // namespace crow
