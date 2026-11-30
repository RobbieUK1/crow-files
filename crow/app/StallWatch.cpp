#include "StallWatch.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QTimer>

namespace crow {

void installStallWatch()
{
    const QString logPath = qEnvironmentVariable("CROW_STALL_LOG");
    if (logPath.isEmpty())
        return;
    bool ok = false;
    int limit = qEnvironmentVariableIntValue("CROW_STALL_MS", &ok);
    if (!ok || limit <= 0)
        limit = 100;

    auto *timer = new QTimer(QCoreApplication::instance());
    timer->setTimerType(Qt::PreciseTimer);
    timer->setInterval(10);
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    QObject::connect(timer, &QTimer::timeout, timer, [clock, logPath, limit] {
        const qint64 gap = clock->restart() - 10;
        if (gap <= limit)
            return;
        QFile log(logPath);
        if (log.open(QIODevice::Append | QIODevice::Text))
            log.write(QStringLiteral("%1\t%2\n").arg(gap).arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs)).toUtf8());
    });
    timer->start();
}

} // namespace crow
