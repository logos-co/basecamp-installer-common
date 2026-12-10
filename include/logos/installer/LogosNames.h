#pragma once

#include "Trust.h"

#include <QString>
#include <QStringList>

#include <utility>

// The names only Logos may publish under, in every Basecamp Logos publishes:
// each package Logos's catalogue holds, and the backend (`<app>_backend`) of
// each app there. A module may let a caller in by such a name, so whoever else
// took one would pass for Logos's package. package_downloader reads them from
// Logos's catalogue and keeps them (getLogosNames()); until it has read them
// once, none are held. Basecamp judges every install by them, and the
// installer apps say what it will judge.
namespace logos::trust {

// `known` and what `fresh` adds, each name once (case-insensitively), `known`
// first, empty ones left out.
QStringList withNames(const QStringList& known, const QStringList& fresh);

// Whether the Basecamp that started this process holds the names for Logos
// (kLogosNamesVariable, set by setHostReservesLogosNames()): a build Logos
// publishes does; one its developer built doesn't unless asked to, nor does
// standalone mode.
bool hostReservesLogosNames();
// Tells the processes this one starts whether it holds them.
void setHostReservesLogosNames(bool reserves);
constexpr const char* kLogosNamesVariable = "BASECAMP_RESERVES_LOGOS_NAMES";

// The names held, none until package_downloader has read them.
struct OfficialNames {
    OfficialNames() = default;
    explicit OfficialNames(QStringList names, QString indexUrl = {})
        : names(std::move(names)), indexUrl(std::move(indexUrl)) {}
    // `name` is one of them, case-insensitively, as a file system matches it.
    bool holds(const QString& name) const { return names.contains(name, Qt::CaseInsensitive); }

    QStringList names;
    // Logos's own index: package_downloader's default repository, as its list
    // spells it; empty without one. Only the words for an unsigned release
    // listed there differ (onlyLogos()).
    QString indexUrl;
};

// Whether installing `package` would take a name only Logos may publish under:
// its own, or its backend's (`<name>_backend`, whatever its type: a
// catalogue's word for that isn't its file's), and Logos didn't sign it.
bool takesLogosName(const Package& package, const OfficialNames& official, const LogosKeys& logos = logosKeys());

// `package`, which only Logos may publish and Logos didn't sign: Invalid, and
// why -- a revoked key says so itself (summary()), nobody could tell who signed
// it (`checkFailed`), or its name is Logos's (`official`). Unsigned and listed
// only in Logos's own index (`logosIndex`, its only `origins`), it is
// `listedByLogos` too: the same verdict, in calmer words.
Package onlyLogos(Package package, const LogosKeys& logos = logosKeys(), const QString& logosIndex = {});

// `package`, judged by onlyLogos() when it takesLogosName(); as it is otherwise.
Package underLogosNames(Package package, const OfficialNames& official, const LogosKeys& logos = logosKeys());

} // namespace logos::trust
