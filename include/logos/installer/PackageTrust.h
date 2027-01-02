#pragma once

#include <logos/installer/LogosNames.h>

#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace logos::installer {

class PackageModel;

// Who signed each package an app brings (PackageModel::packagesBroughtBy()),
// and whether the person trusts them: Trust.h's summary() verdict of each, by
// name, `about` being the app. What stays on disk is judged by the copy there;
// what would install by the release picked for it, as Basecamp's install
// dialog judges it before Basecamp's own rules, and by `official`, the names
// only Logos may publish under where this Basecamp holds them
// (underLogosNames(); none by default). What is installing is judged by the
// release on its way, and is Unknown while that isn't known. `keys` is the
// keyring (PackageModules::listTrustedKeys()); unread (`keysRead` false), no
// signer is trusted and a signed package is Unknown.
QVariantMap trustOfBrought(const PackageModel& model, const QVariantList& brought,
                           const QVariantList& keys, bool keysRead, const QString& about,
                           const trust::OfficialNames& official = {});

}  // namespace logos::installer
