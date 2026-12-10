// The names only Logos may publish under (LogosNames.h): how they add up,
// whether the Basecamp that started this process holds them, and what a
// package under one is judged. Where they come from is package_downloader's
// to test; what it does to an install, Basecamp's; what an app's details say,
// tst_package_trust's.

#include "check.h"

#include <logos/installer/LogosNames.h>

#include <QElapsedTimer>

using namespace logos::trust;

namespace {

// A made-up Ed25519 key, spelled the way liblgx spells it.
const QString kOtherDid = QStringLiteral(
    "did:jwk:eyJjcnYiOiJFZDI1NTE5Iiwia3R5IjoiT0tQIiwieCI6IkFRSURCQVVHQndnSkNnc01EUTRQRUJFU0V4"
    "UVZGaGNZR1JvYkhCMGVIeUEifQ");

Package signedBy(const QString& name, const QString& did, Status status = Status::Untrusted)
{
    return {name, QStringLiteral("1.0.0"), status, did};
}

const OfficialNames kWallet(QStringList{QStringLiteral("wallet_ui"), QStringLiteral("wallet_ui_backend")});

}  // namespace

// A name stays once seen, and each comes once, as a file system matches it.
TEST(names_add_up_once) {
    CHECK_EQ(withNames({QStringLiteral("a"), QStringLiteral("B")},
                       {QStringLiteral("b"), QStringLiteral("c"), QString()}),
             (QStringList{QStringLiteral("a"), QStringLiteral("B"), QStringLiteral("c")}));
}

// As many names as a catalogue may list add up at once, not name by name
// against every other.
TEST(many_names_add_up_quickly) {
    QStringList many;
    for (int i = 0; i < 200000; ++i) many << QStringLiteral("n%1").arg(i);
    QElapsedTimer timer;
    timer.start();
    CHECK_EQ(withNames(many, many).size(), many.size());
    CHECK(timer.elapsed() < 5000);
}

// Only the Basecamp that started this process says it holds them, with "1".
TEST(the_host_says_whether_it_holds_the_names) {
    qunsetenv(kLogosNamesVariable);
    CHECK(!hostReservesLogosNames());
    setHostReservesLogosNames(true);
    CHECK(hostReservesLogosNames());
    CHECK_EQ(qgetenv(kLogosNamesVariable), QByteArray("1"));
    setHostReservesLogosNames(false);
    CHECK(!hostReservesLogosNames());
    CHECK(qgetenv(kLogosNamesVariable).isNull());
    for (const char* other : {"0", "true", "yes", " 1", ""}) {
        qputenv(kLogosNamesVariable, other);
        CHECK(!hostReservesLogosNames());
    }
    qunsetenv(kLogosNamesVariable);
}

// A name of Logos's, or a backend's, is Logos's to publish; Logos's own key
// publishes under any.
TEST(only_logos_publishes_under_its_names) {
    CHECK(takesLogosName(signedBy(QStringLiteral("wallet_ui"), kOtherDid), kWallet));
    CHECK(takesLogosName(signedBy(QStringLiteral("WALLET_UI"), QString(), Status::Unsigned), kWallet));
    // Whatever it says it is: as an app, its backend would run under the name.
    CHECK(takesLogosName(signedBy(QStringLiteral("wallet_ui_backend"), kOtherDid), kWallet));
    CHECK(takesLogosName(signedBy(QStringLiteral("wallet"), kOtherDid),
                         OfficialNames(QStringList{QStringLiteral("wallet_backend")})));
    CHECK(!takesLogosName(signedBy(QStringLiteral("wallet_ui"), logosDid(), Status::Trusted), kWallet));
    CHECK(!takesLogosName(signedBy(QStringLiteral("acme_ui"), kOtherDid), kWallet));
}

// Until package_downloader has read Logos's catalogue, no name is held.
TEST(no_names_hold_none) {
    CHECK(!OfficialNames().holds(QStringLiteral("wallet_ui")));
    CHECK(!takesLogosName(signedBy(QStringLiteral("wallet_ui"), kOtherDid), OfficialNames()));
    CHECK(!takesLogosName(signedBy(QStringLiteral("wallet_ui"), QString(), Status::Unsigned), OfficialNames()));
    const Package any = underLogosNames(signedBy(QStringLiteral("wallet_ui"), kOtherDid), OfficialNames());
    CHECK_EQ(any.status, Status::Untrusted);
    CHECK(!any.official && !any.checkFailed);
}

// Refused, and why: the name, a signer nobody could check, or Logos's revoked
// key, which says so itself.
TEST(a_package_under_logoss_names_says_why_it_is_refused) {
    const Package official = underLogosNames(signedBy(QStringLiteral("wallet_ui"), kOtherDid), kWallet);
    CHECK_EQ(official.status, Status::Invalid);
    CHECK(official.official);
    CHECK(!official.checkFailed);

    const Package unchecked =
        underLogosNames(signedBy(QStringLiteral("wallet_ui"), kOtherDid, Status::Unknown), kWallet);
    CHECK_EQ(unchecked.status, Status::Invalid);
    CHECK(unchecked.checkFailed);
    CHECK(!unchecked.official);

    const QString revokedDid = logosKeys().revoked.value(0);
    CHECK(!revokedDid.isEmpty());
    const Package revoked = underLogosNames(signedBy(QStringLiteral("wallet_ui"), revokedDid), kWallet);
    CHECK_EQ(revoked.status, Status::Invalid);
    CHECK(!revoked.official && !revoked.checkFailed);

    const Package others = underLogosNames(signedBy(QStringLiteral("acme_ui"), kOtherDid), kWallet);
    CHECK_EQ(others.status, Status::Untrusted);
    CHECK(!others.official);
    const Package logos = underLogosNames(signedBy(QStringLiteral("wallet_ui"), logosDid(), Status::Trusted), kWallet);
    CHECK_EQ(logos.status, Status::Trusted);
}

// Unsigned and listed in Logos's own index: Logos's release, not signed yet.
// Refused all the same; only its words differ. Listed elsewhere, an included
// catalogue too, or signed by another, it is anyone's under Logos's name.
TEST(an_unsigned_release_in_logoss_own_index_is_still_refused) {
    const QString index = QStringLiteral("https://github.com/logos-co/logos-modules-release");
    const QString included = QStringLiteral("https://github.com/acme/acme-modules");
    const OfficialNames names(kWallet.names, index);
    const auto unsignedFrom = [](QStringList origins) {
        Package p = signedBy(QStringLiteral("wallet_ui"), QString(), Status::Unsigned);
        p.origins = std::move(origins);
        return p;
    };

    const Package listed = underLogosNames(unsignedFrom({index}), names);
    CHECK_EQ(listed.status, Status::Invalid);
    CHECK(listed.official);
    CHECK(listed.listedByLogos);
    // Listed by another catalogue too, it isn't only Logos's.
    CHECK(!underLogosNames(unsignedFrom({included, index}), names).listedByLogos);

    const Package fromIncluded = underLogosNames(unsignedFrom({included}), names);
    CHECK_EQ(fromIncluded.status, Status::Invalid);
    CHECK(fromIncluded.official && !fromIncluded.listedByLogos);
    CHECK(!underLogosNames(unsignedFrom({}), names).listedByLogos);
    // Without Logos's catalogue in the list, nothing is listed in it.
    const Package noIndex = underLogosNames(unsignedFrom({index}), kWallet);
    CHECK(noIndex.official && !noIndex.listedByLogos);

    Package signedByOther = signedBy(QStringLiteral("wallet_ui"), kOtherDid);
    signedByOther.origins = {index};
    const Package other = underLogosNames(signedByOther, names);
    CHECK_EQ(other.status, Status::Invalid);
    CHECK(other.official && !other.listedByLogos);

    Package unchecked = signedBy(QStringLiteral("wallet_ui"), kOtherDid, Status::Unknown);
    unchecked.origins = {index};
    const Package failed = underLogosNames(unchecked, names);
    CHECK(failed.checkFailed && !failed.listedByLogos);

    Package logosSigned = signedBy(QStringLiteral("wallet_ui"), logosDid(), Status::Trusted);
    logosSigned.origins = {index};
    const Package logos = underLogosNames(logosSigned, names);
    CHECK_EQ(logos.status, Status::Trusted);
    CHECK(!logos.official && !logos.listedByLogos);
}

CHECK_MAIN()
