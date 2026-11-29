#include "RcloneMountCheck.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>

namespace crow {

qint64 parseRcloneDuration(const QString &text)
{
    static const QRegularExpression part(QStringLiteral("(\\d+(?:\\.\\d+)?)(ms|s|m|h|d)"));
    if (text.isEmpty())
        return -1;
    double total = 0;
    qsizetype consumed = 0;
    auto it = part.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        if (m.capturedStart() != consumed)
            return -1;
        consumed = m.capturedEnd();
        const double n = m.captured(1).toDouble();
        const QString unit = m.captured(2);
        total += unit == QLatin1String("ms") ? n / 1000 : unit == QLatin1String("s") ? n
               : unit == QLatin1String("m") ? n * 60 : unit == QLatin1String("h") ? n * 3600 : n * 86400;
    }
    return consumed == text.size() ? qint64(total) : -1;
}

MountAdvice adviseRcloneMount(const QStringList &argv)
{
    MountAdvice advice;
    advice.found = true;
    auto flag = [&](const QString &name) -> QString {
        for (qsizetype i = 0; i < argv.size(); ++i) {
            if (argv[i] == name)
                return i + 1 < argv.size() ? argv[i + 1] : QString();
            if (argv[i].startsWith(name + QLatin1Char('=')))
                return argv[i].mid(name.size() + 1);
        }
        return QStringLiteral("<unset>");
    };

    const QString cacheMode = flag(QStringLiteral("--vfs-cache-mode"));
    if (cacheMode == QLatin1String("<unset>") || cacheMode == QLatin1String("off")
        || cacheMode == QLatin1String("minimal")) {
        advice.warnings << QStringLiteral(
            "No read cache (--vfs-cache-mode is %1): every preview and picture is fetched from Google again "
            "each time. Add --vfs-cache-mode=full.")
                               .arg(cacheMode == QLatin1String("<unset>") ? QStringLiteral("not set") : cacheMode);
    }

    const QString dirCache = flag(QStringLiteral("--dir-cache-time"));
    const qint64 dirSecs = dirCache == QLatin1String("<unset>") ? 300 : parseRcloneDuration(dirCache);
    if (dirSecs >= 0 && dirSecs < 60) {
        advice.warnings << QStringLiteral(
            "Folder listings are kept for only %1 (--dir-cache-time): opening folders keeps asking Google. "
            "Add --dir-cache-time=1h (rclone still notices changes on Drive by itself).")
                               .arg(dirCache);
    }

    const QString poll = flag(QStringLiteral("--poll-interval"));
    if (poll != QLatin1String("<unset>") && parseRcloneDuration(poll) == 0) {
        advice.warnings << QStringLiteral(
            "Change polling is off (--poll-interval=0): new files on Drive won't show up until listings "
            "expire. Remove --poll-interval or set it to 1m.");
    }
    return advice;
}

MountAdvice checkRcloneMount(const QString &mountPoint)
{
    const QString target = QDir::cleanPath(mountPoint);
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pid : pids) {
        bool numeric = false;
        pid.toInt(&numeric);
        if (!numeric)
            continue;
        QFile file(QStringLiteral("/proc/%1/cmdline").arg(pid));
        if (!file.open(QIODevice::ReadOnly))
            continue;
        QStringList argv;
        for (const QByteArray &arg : file.readAll().split('\0'))
            if (!arg.isEmpty())
                argv << QString::fromLocal8Bit(arg);
        if (argv.size() < 3 || !argv.first().endsWith(QLatin1String("rclone")) || !argv.contains(QStringLiteral("mount")))
            continue;
        for (const QString &arg : std::as_const(argv)) {
            if (QDir::cleanPath(QDir(QDir::homePath()).absoluteFilePath(arg)) == target)
                return adviseRcloneMount(argv);
        }
    }
    return {};
}

} // namespace crow
