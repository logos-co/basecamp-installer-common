#include <logos/installer/LogosNames.h>

#include <QSet>

namespace logos::trust {

QStringList withNames(const QStringList& known, const QStringList& fresh)
{
    QStringList names;
    QSet<QString> seen;
    for (const QStringList* list : {&known, &fresh}) {
        for (const QString& name : *list) {
            if (name.isEmpty()) continue;
            const qsizetype before = seen.size();
            seen.insert(name.toCaseFolded());
            if (seen.size() > before) names << name;
        }
    }
    return names;
}

bool hostReservesLogosNames()
{
    return qEnvironmentVariable(kLogosNamesVariable) == QLatin1String("1");
}

void setHostReservesLogosNames(bool reserves)
{
    if (reserves)
        qputenv(kLogosNamesVariable, "1");
    else
        qunsetenv(kLogosNamesVariable);
}

bool takesLogosName(const Package& package, const OfficialNames& official, const LogosKeys& logos)
{
    if (logos.dids.contains(package.did)) return false;
    return official.holds(package.name) || official.holds(package.name + QStringLiteral("_backend"));
}

Package onlyLogos(Package package, const LogosKeys& logos, const QString& logosIndex)
{
    const Status was = std::exchange(package.status, Status::Invalid);
    if (logos.revoked.contains(package.did)) return package;
    if (was == Status::Unknown) {
        package.checkFailed = true;
        return package;
    }
    package.official = true;
    package.listedByLogos = was == Status::Unsigned && !logosIndex.isEmpty()
                            && package.origins == QStringList{logosIndex};
    return package;
}

Package underLogosNames(Package package, const OfficialNames& official, const LogosKeys& logos)
{
    if (!takesLogosName(package, official, logos)) return package;
    return onlyLogos(std::move(package), logos, official.indexUrl);
}

} // namespace logos::trust
