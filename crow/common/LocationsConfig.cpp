#include "LocationsConfig.h"

#include "CrowPaths.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <string_view>

namespace crow {

namespace {

const char *kindKey(LocationKind kind)
{
    switch (kind) {
    case LocationKind::Local: return "local";
    case LocationKind::Nas: return "nas";
    case LocationKind::Drive: return "drive";
    }
    return "local";
}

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

template <typename T>
std::optional<T> get(const toml::table &table, std::string_view key, const char *typeName)
{
    const toml::node *node = table.get(key);
    if (!node)
        return std::nullopt;
    if (auto value = node->value_exact<T>())
        return value;
    fail(node, QStringLiteral("\"%1\" should be %2").arg(QString::fromUtf8(key.data(), key.size()),
                                                          QString::fromLatin1(typeName)));
}

std::optional<bool> getBool(const toml::table &t, std::string_view key)
{
    return get<bool>(t, key, "true or false");
}

std::optional<qint64> getInt(const toml::table &t, std::string_view key, qint64 min, qint64 max)
{
    auto value = get<int64_t>(t, key, "a whole number");
    if (value && (*value < min || *value > max))
        fail(t.get(key), QStringLiteral("\"%1\" must be between %2 and %3")
                             .arg(QString::fromUtf8(key.data(), key.size())).arg(min).arg(max));
    return value;
}

void rejectUnknownKeys(const toml::table &table, std::initializer_list<std::string_view> known,
                       const QString &where)
{
    for (auto &&[key, node] : table) {
        bool ok = false;
        for (auto k : known)
            ok = ok || key.str() == k;
        if (!ok)
            fail(&node, QStringLiteral("unknown setting \"%1\"%2")
                            .arg(QString::fromUtf8(key.str().data(), key.str().size()), where));
    }
}

} // namespace

LocationsConfig LocationsConfig::defaults()
{
    // Spec defaults: starting values, to tune.
    LocationsConfig config;
    config.policies[size_t(LocationKind::Local)] = { 8, 0, false, 60 };
    config.policies[size_t(LocationKind::Nas)] = { 3, 200LL * 1024 * 1024, true, 5 };
    config.policies[size_t(LocationKind::Drive)] = { 2, 50LL * 1024 * 1024, true, 10 };
    return config;
}

bool LocationsConfig::parse(const QByteArray &text, LocationsConfig *out, QString *error)
{
    LocationsConfig config = defaults();
    try {
        const toml::table root = toml::parse(std::string_view(text.constData(), size_t(text.size())));
        rejectUnknownKeys(root, { "paused", "sizes", "policy", "watch" }, QString());

        if (auto v = getBool(root, "paused"))
            config.paused = *v;

        if (const toml::node *node = root.get("sizes")) {
            const toml::array *sizes = node->as_array();
            if (!sizes || sizes->empty())
                fail(node, QStringLiteral("\"sizes\" should be a list like [128, 256]"));
            config.sizes.clear();
            for (const toml::node &item : *sizes) {
                const auto size = item.value_exact<int64_t>();
                if (!size || (*size != 128 && *size != 256 && *size != 512 && *size != 1024))
                    fail(&item, QStringLiteral("each size must be 128, 256, 512 or 1024"));
                if (!config.sizes.contains(int(*size)))
                    config.sizes.append(int(*size));
            }
            std::sort(config.sizes.begin(), config.sizes.end());
        }

        if (const toml::node *node = root.get("policy")) {
            const toml::table *policies = node->as_table();
            if (!policies)
                fail(node, QStringLiteral("\"policy\" should be a section like [policy.nas]"));
            rejectUnknownKeys(*policies, { "local", "nas", "drive" }, QStringLiteral(" in [policy]"));
            for (LocationKind kind : { LocationKind::Local, LocationKind::Nas, LocationKind::Drive }) {
                const toml::node *pnode = policies->get(kindKey(kind));
                if (!pnode)
                    continue;
                const toml::table *p = pnode->as_table();
                if (!p)
                    fail(pnode, QStringLiteral("[policy.%1] should be a section").arg(QLatin1String(kindKey(kind))));
                rejectUnknownKeys(*p, { "parallel_jobs", "max_decode_mb", "precache", "poll_minutes" },
                                  QStringLiteral(" in [policy.%1]").arg(QLatin1String(kindKey(kind))));
                LocationPolicy &policy = config.policies[size_t(kind)];
                if (auto v = getInt(*p, "parallel_jobs", 1, 32))
                    policy.parallelJobs = int(*v);
                if (auto v = getInt(*p, "max_decode_mb", 0, 100000))
                    policy.maxDecodeBytes = *v * 1024 * 1024;
                if (auto v = getBool(*p, "precache"))
                    policy.precacheWatched = *v;
                if (auto v = getInt(*p, "poll_minutes", 0, 7 * 24 * 60))
                    policy.pollMinutes = int(*v);
            }
        }

        if (const toml::node *node = root.get("watch")) {
            const toml::array *watches = node->as_array();
            if (!watches)
                fail(node, QStringLiteral("watched folders are written as [[watch]] sections"));
            for (const toml::node &item : *watches) {
                const toml::table *w = item.as_table();
                if (!w)
                    fail(&item, QStringLiteral("watched folders are written as [[watch]] sections"));
                rejectUnknownKeys(*w, { "path", "recursive", "paused", "precache", "low_priority" },
                                  QStringLiteral(" in [[watch]]"));
                WatchedFolder watch;
                const auto path = get<std::string>(*w, "path", "text in quotes");
                if (!path || path->empty())
                    fail(&item, QStringLiteral("each [[watch]] needs a path = \"...\""));
                watch.path = expandHome(QString::fromStdString(*path));
                if (!watch.path.startsWith(QLatin1Char('/')))
                    fail(w->get("path"), QStringLiteral("path must start with / or ~/"));
                if (auto v = getBool(*w, "recursive"))
                    watch.recursive = *v;
                if (auto v = getBool(*w, "paused"))
                    watch.paused = *v;
                if (auto v = getBool(*w, "precache"))
                    watch.precache = *v;
                if (auto v = getBool(*w, "low_priority"))
                    watch.lowPriority = *v;
                config.watches.append(watch);
            }
        }
    } catch (const toml::parse_error &e) {
        const auto line = e.source().begin.line;
        *error = line > 0
            ? QStringLiteral("line %1: %2").arg(line).arg(QString::fromUtf8(e.description().data(), e.description().size()))
            : QString::fromUtf8(e.description().data(), e.description().size());
        return false;
    } catch (const ConfigError &e) {
        *error = e.message;
        return false;
    }
    *out = config;
    return true;
}

QByteArray LocationsConfig::templateText()
{
    return R"(# Crow Files: background thumbnails (read by crow-thumbd).
# Changes take effect as soon as you save. If something here is wrong, the
# service keeps the last good settings and `crow-thumbd --status` says why.

# Stop all background caching (thumbnails for open windows still work).
paused = false

# Thumbnail sizes made in the background: 128, 256, 512 and/or 1024.
sizes = [128, 256]

# Folders to keep thumbnailed, even when no window is open.
# Copy the example below, remove the # signs and change the path.
#
# [[watch]]
# path = "~/GoogleDrive/eBay Photos"
# recursive = true        # include subfolders
# paused = false          # skip this folder for now
# precache = true         # crawl it in the background (default depends on where it is)
# low_priority = false    # true = slowest rate, for very large folders

# Per-location settings. These are the defaults; uncomment to change.
#
# [policy.local]          # this computer's own disks
# parallel_jobs = 8
# max_decode_mb = 0       # 0 = no limit
# precache = false        # local disks are fast, so watched folders aren't crawled unless the [[watch]] says so
# poll_minutes = 60       # safety rescan; changes are also seen instantly
#
# [policy.nas]            # network shares (SMB, NFS, ...)
# parallel_jobs = 3
# max_decode_mb = 200
# precache = true
# poll_minutes = 5
#
# [policy.drive]          # Google Drive through rclone
# parallel_jobs = 2
# max_decode_mb = 50
# precache = true
# poll_minutes = 10
)";
}

} // namespace crow
