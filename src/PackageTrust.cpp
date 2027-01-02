#include <logos/installer/PackageTrust.h>

#include <logos/installer/PackageModel.h>
#include <logos/installer/Trust.h>
#include <logos/installer/Types.h>

namespace logos::installer {

QVariantMap trustOfBrought(const PackageModel& model, const QVariantList& brought,
                           const QVariantList& keys, bool keysRead, const QString& about,
                           const trust::OfficialNames& official)
{
    const QStringList trusted = keysRead ? trust::trustedDids(keys) : QStringList{};
    QList<trust::Package> packages;
    for (const QVariant& v : brought) {
        const QVariantMap b = v.toMap();
        const QString name = b.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        const auto action = static_cast<RowAction>(b.value(QStringLiteral("rowAction")).toInt());
        const QVariantMap record = model.installedRecord(name);
        const bool installing = b.value(QStringLiteral("installing")).toBool();
        if (!installing
            && (action == RowAction::NoOp || (action == RowAction::NotAvailable && !record.isEmpty()))) {
            packages << trust::fromInstalled(name, b.value(QStringLiteral("installedVersion")).toString(),
                                             record, trusted);
            continue;
        }
        const QVariantMap row = model.rowAt(model.rowOf(name, b.value(QStringLiteral("repositoryUrl")).toString()));
        const QVariantList versions = row.value(QStringLiteral("availableVersions")).toList();
        if (installing) {
            // The release on its way, not the one selected: a pick is forgotten
            // and a catalogue read again while it installs. One that can't be
            // found vouches for nothing, and isn't refused for its name either.
            trust::Package release = trust::fromCatalog(
                name, b.value(QStringLiteral("installingVersion")).toString(),
                b.value(QStringLiteral("installingHash")).toString(), versions, trusted);
            // Listed as signed by another than when it was approved: the copy
            // installing is the one approved.
            if (release.did != b.value(QStringLiteral("installingSigner")).toString())
                release = {name, release.version, trust::Status::Unknown};
            packages << (release.status == trust::Status::Unknown ? release
                                                                 : trust::underLogosNames(release, official));
            continue;
        }
        const QVariantMap picked = versions.value(b.value(QStringLiteral("selectedVersionIndex")).toInt()).toMap();
        const QString rootHash = picked.isEmpty() ? row.value(QStringLiteral("hash")).toString()
                                                  : picked.value(QStringLiteral("rootHash")).toString();
        packages << trust::underLogosNames(
            trust::fromCatalog(name, b.value(QStringLiteral("version")).toString(), rootHash, versions, trusted),
            official);
    }
    const QVariantMap verdicts = keysRead ? trust::summary(packages, keys, about)
                                          : trust::summary(trust::unchecked(packages), {}, about);
    return verdicts.value(QStringLiteral("byName")).toMap();
}

}  // namespace logos::installer
