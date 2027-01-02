// Who signed each package an app brings (PackageTrust.h): what installs is
// judged by the release picked for it, what stays on disk by the copy there.

#include "check.h"
#include "fixtures.h"

#include <logos/installer/InstallProgress.h>
#include <logos/installer/PackageModel.h>
#include <logos/installer/PackageTrust.h>
#include <logos/installer/Trust.h>

using namespace logos::installer;
using namespace fixtures;

namespace {

// A made-up Ed25519 key, spelled the way liblgx spells it.
const QString kAcmeDid = QStringLiteral(
    "did:jwk:eyJjcnYiOiJFZDI1NTE5Iiwia3R5IjoiT0tQIiwieCI6IkFRSURCQVVHQndnSkNnc01EUTRQRUJFU0V4"
    "UVZGaGNZR1JvYkhCMGVIeUEifQ");

// `row` with its version `index` signed by `did` as `signer`.
QVariantMap signedAt(QVariantMap row, int index, const QString& did, const QString& signer)
{
    QVariantList versions = row.value("versions").toList();
    QVariantMap version = versions.at(index).toMap();
    version.insert("signature", QVariantMap{{"did", did}, {"signer", QVariantMap{{"name", signer}}}});
    versions[index] = version;
    row.insert("versions", versions);
    return row;
}

const QVariantList kLogosTrusted{
    QVariantMap{{"did", logos::trust::logosDid()}, {"displayName", "Logos"}}};

struct Wallet {
    PackageModel model;
    Wallet()
    {
        const QVariantMap wallet = signedAt(
            catalogRow("repo1", "wallet_ui", "2.0.0", "W", {"signer", "token_list"}), 0,
            logos::trust::logosDid(), "Logos");
        // Newest by Acme, the one before by Logos.
        QVariantMap signer = signedAt(withOlderVersion(
            catalogRow("repo1", "signer", "1.1.0", "S2", {}, {}, "core"), "1.0.0", "S1"), 0, kAcmeDid, "Acme");
        signer = signedAt(signer, 1, logos::trust::logosDid(), "Logos");
        model.setCatalog({wallet, signer, catalogRow("repo1", "token_list", "0.1.0", "T", {}, {}, "core")});
        model.setInstalled({installed("token_list", "0.1.0", "T")});
    }
    QVariantMap verdicts(const QVariantMap& versions = {}, bool keysRead = true,
                         const logos::trust::OfficialNames& official = {})
    {
        const int row = model.rowOf("wallet_ui", "repo1");
        return trustOfBrought(model, model.packagesBroughtBy(row, {}, versions), kLogosTrusted, keysRead,
                              "wallet_ui", official);
    }
};

QString statusOf(const QVariantMap& verdicts, const QString& name)
{
    return verdicts.value(name).toMap().value("status").toString();
}

}  // namespace

TEST(each_package_is_judged_as_it_would_install) {
    Wallet w;
    const QVariantMap v = w.verdicts();
    CHECK_EQ(statusOf(v, "wallet_ui"), QStringLiteral("trusted"));
    CHECK_EQ(v.value("wallet_ui").toMap().value("publisher").toString(), QStringLiteral("Logos"));
    CHECK_EQ(statusOf(v, "signer"), QStringLiteral("untrusted"));
    CHECK_EQ(v.value("signer").toMap().value("publisher").toString(), QStringLiteral("Acme"));
    // On disk as it is: its copy, which nobody signed, and it asks nothing.
    CHECK_EQ(statusOf(v, "token_list"), QStringLiteral("unsigned"));
    CHECK(v.value("token_list").toMap().value("installed").toBool());
}

// An update on its way is judged as it was when it was asked for: by the
// release it brings, not by the copy it replaces, which nobody signed, nor as
// one that couldn't be checked when nothing is on disk yet
// (logos-package-manager-ui#127).
TEST(what_is_installing_is_judged_by_the_release_it_brings) {
    Wallet w;
    InstallProgress progress;
    w.model.setProgress(&progress);
    w.model.setInstalled({installed("token_list", "0.1.0", "T"), installed("wallet_ui", "1.0.0", "W1")});
    const QVariantMap before = w.verdicts();
    CHECK_EQ(statusOf(before, "wallet_ui"), QStringLiteral("trusted"));
    CHECK_EQ(statusOf(before, "signer"), QStringLiteral("untrusted"));
    progress.beginPlan("wallet_ui", {{"wallet_ui", "2.0.0", "W", 1, "repo1", logos::trust::logosDid()},
                                     {"signer", "1.1.0", "S2", 1, "repo1", kAcmeDid}}, "repo1");
    for (const InstallStage stage : {InstallStage::Queued, InstallStage::Downloading, InstallStage::Downloaded,
                                     InstallStage::Installing}) {
        if (stage != InstallStage::Queued) {
            progress.setStage("wallet_ui", stage);
            progress.setStage("signer", stage);
        }
        CHECK(progress.isInFlight("wallet_ui"));
        const QVariantMap during = w.verdicts();
        CHECK_EQ(statusOf(during, "wallet_ui"), QStringLiteral("trusted"));
        CHECK(!during.value("wallet_ui").toMap().value("installed").toBool());
        CHECK_EQ(statusOf(during, "signer"), QStringLiteral("untrusted"));
        CHECK_EQ(during.value("signer").toMap().value("publisher").toString(), QStringLiteral("Acme"));
        // What the install leaves alone is still judged by its copy.
        CHECK_EQ(statusOf(during, "token_list"), QStringLiteral("unsigned"));
        CHECK(during.value("token_list").toMap().value("installed").toBool());
    }
}

// What installs is judged by the release its install records, whatever the
// list has selected by then. Logos signed `app` 2.0.0; nobody signed 1.0.0.
struct Installing {
    PackageModel model;
    InstallProgress progress;
    Installing()
    {
        model.setProgress(&progress);
        model.setCatalog({app()});
    }
    static QVariantMap app()
    {
        return signedAt(withOlderVersion(catalogRow("repo1", "app", "2.0.0", "A2"), "1.0.0", "A1"), 0,
                        logos::trust::logosDid(), "Logos");
    }
    QVariantMap verdict(const logos::trust::OfficialNames& official = {})
    {
        return trustOfBrought(model, model.packagesBroughtBy(model.rowOf("app", "repo1")), kLogosTrusted, true,
                              "app", official).value("app").toMap();
    }
    QString status() { return verdict().value("status").toString(); }
};

// An older version picked, then the pick forgotten, as closing its details
// does: the newest is selected again while the older one installs.
TEST(an_install_is_judged_by_its_own_release_once_the_pick_is_forgotten) {
    Installing w;
    const int row = w.model.rowOf("app", "repo1");
    w.model.selectVersion(row, 1);
    w.progress.beginPlan("app", {{"app", "1.0.0", "A1", 1, "repo1"}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
    w.model.selectVersion(row, 0);
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
}

// Another app's install brings another release of a package both need.
TEST(a_shared_package_is_judged_by_the_release_another_install_brings) {
    Wallet w;
    InstallProgress progress;
    w.model.setProgress(&progress);
    progress.beginPlan("other_ui", {{"signer", "1.1.0", "S2", 1, "repo1", kAcmeDid}}, "repo1");
    // Picked here: 1.0.0, by Logos. On its way: 1.1.0, by Acme.
    const QVariantMap signer = w.verdicts({{"signer", "1.0.0"}}).value("signer").toMap();
    CHECK_EQ(signer.value("status").toString(), QStringLiteral("untrusted"));
    CHECK_EQ(signer.value("publisher").toString(), QStringLiteral("Acme"));
}

// A file is no catalogue's release, not even with a listed one's contents:
// who signed the file isn't known here.
TEST(a_file_on_its_way_is_not_judged_by_the_catalogue) {
    for (const char* hash : {"LOCAL", "A2"}) {
        Installing w;
        w.progress.beginOrTrack("app", "2.0.0", hash, "app");
        w.progress.setStage("app", InstallStage::Installing);
        CHECK_EQ(w.status(), QStringLiteral("unknown"));
    }
    // Nor as unsigned, by a listed release nobody signed.
    Installing w;
    w.progress.beginOrTrack("app", "1.0.0", "A1", "app");
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
}

// Nor after an install of that very release from the catalogue failed, which
// left its repository and signer behind.
TEST(a_file_after_a_failed_catalogue_install_is_still_a_file) {
    Installing w;
    w.progress.beginPlan("app", {{"app", "2.0.0", "A2", 1, "repo1", logos::trust::logosDid()}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("trusted"));
    w.progress.fail("app", "offline");
    w.progress.beginOrTrack("app", "2.0.0", "A2", "app");
    w.progress.setStage("app", InstallStage::Installing);
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
}

// Signed in the catalogue since it was approved, or by another key: what
// installs is the copy approved, so the new signature says nothing of it.
TEST(a_signature_listed_meanwhile_is_not_the_one_approved) {
    Installing w;
    const QVariantMap plain = catalogRow("repo1", "app", "2.0.0", "A2");
    w.model.setCatalog({plain});
    w.progress.beginPlan("app", {{"app", "2.0.0", "A2", 1, "repo1"}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
    w.model.setCatalog({Installing::app()});
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
    w.progress.clear("app");
    w.progress.beginPlan("app", {{"app", "2.0.0", "A2", 1, "repo1", kAcmeDid}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
    // Nor does one withdrawn since.
    w.model.setCatalog({plain});
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
}

// One that waited its turn is as known as any once its plan is approved.
TEST(what_waited_its_turn_is_judged_as_approved) {
    Installing w;
    w.progress.beginWaiting("app", "2.0.0", "repo1");
    w.progress.beginPlan("other", {{"app", "2.0.0", "A2", 1, "repo1", logos::trust::logosDid()}}, "repo1");
    w.progress.beginOrTrack("app", "2.0.0", "A2", "other", "repo1");
    w.progress.setStage("app", InstallStage::Installing);
    CHECK_EQ(w.status(), QStringLiteral("trusted"));
}

// The catalogue read again during an install: newer releases don't answer
// for the one on its way, nor does one no longer listed.
TEST(a_newer_release_listed_meanwhile_is_not_the_one_installing) {
    Installing w;
    const QVariantMap older = catalogRow("repo1", "app", "1.0.0", "A1");
    w.model.setCatalog({older});
    w.progress.beginPlan("app", {{"app", "1.0.0", "A1", 1, "repo1"}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
    w.model.setCatalog({Installing::app()});
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
    w.model.setCatalog({signedAt(catalogRow("repo1", "app", "2.0.0", "A2"), 0, logos::trust::logosDid(), "Logos")});
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
}

// Waiting its turn, only the version asked for is known: nothing vouches for
// it yet. Nor is it refused as another's under a Logos name.
TEST(what_waits_its_turn_is_unknown_until_its_release_is) {
    const logos::trust::OfficialNames names(QStringList{"app"});
    Installing w;
    w.progress.beginWaiting("app", "2.0.0", "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unknown"));
    CHECK_EQ(w.verdict(names).value("status").toString(), QStringLiteral("unknown"));
    CHECK(!w.verdict(names).value("official").toBool());
    w.progress.clear("app");
    w.progress.beginPlan("app", {{"app", "2.0.0", "A2", 1, "repo1", logos::trust::logosDid()}}, "repo1");
    CHECK_EQ(w.verdict(names).value("status").toString(), QStringLiteral("trusted"));
}

// The copy on disk doesn't answer for what replaces it either way.
TEST(a_signed_copy_does_not_vouch_for_an_unsigned_release_on_its_way) {
    Installing w;
    QVariantMap copy = installed("app", "2.0.0", "A2");
    copy.insert("signerDid", logos::trust::logosDid());
    w.model.setInstalled({copy});
    w.progress.beginPlan("app", {{"app", "1.0.0", "A1", 1, "repo1"}}, "repo1");
    CHECK_EQ(w.status(), QStringLiteral("unsigned"));
    // Failed, nothing is on its way: what Upgrade or Retry would bring.
    w.progress.markFailed("app", "no", "repo1");
    CHECK_EQ(w.status(), QStringLiteral("trusted"));
}

// The version picked is the release judged: an older one Logos signed.
TEST(a_version_picked_is_judged_by_its_own_signer) {
    Wallet w;
    const QVariantMap v = w.verdicts({{"signer", "1.0.0"}});
    CHECK_EQ(statusOf(v, "signer"), QStringLiteral("trusted"));
    CHECK_EQ(v.value("signer").toMap().value("publisher").toString(), QStringLiteral("Logos"));
}

// A keyring that can't be read trusts nobody: whoever signed it, Unknown.
TEST(without_the_keyring_no_signer_is_trusted) {
    Wallet w;
    const QVariantMap v = w.verdicts({}, false);
    CHECK_EQ(statusOf(v, "wallet_ui"), QStringLiteral("unknown"));
    CHECK_EQ(statusOf(v, "signer"), QStringLiteral("unknown"));
    CHECK_EQ(statusOf(v, "token_list"), QStringLiteral("unsigned"));
}

// Where Basecamp holds Logos's names, what would install under one is
// Logos's to publish: its dialog refuses anything else, and the details say
// so. What stays on disk asks nothing.
TEST(what_installs_under_logoss_names_is_logoss_alone) {
    using logos::trust::OfficialNames;
    Wallet w;
    const OfficialNames names(QStringList{"signer", "token_list", "wallet_ui", "wallet_ui_backend"});
    QVariantMap v = w.verdicts({}, true, names);
    CHECK_EQ(statusOf(v, "signer"), QStringLiteral("invalid"));
    CHECK(v.value("signer").toMap().value("official").toBool());
    CHECK_EQ(statusOf(v, "wallet_ui"), QStringLiteral("trusted"));
    CHECK_EQ(statusOf(v, "token_list"), QStringLiteral("unsigned"));
    CHECK(!v.value("token_list").toMap().value("official").toBool());
    // The release Logos signed is Logos's own.
    CHECK_EQ(statusOf(w.verdicts({{"signer", "1.0.0"}}, true, names), "signer"), QStringLiteral("trusted"));
    // Without the keyring, refused all the same.
    v = w.verdicts({}, false, names);
    CHECK_EQ(statusOf(v, "signer"), QStringLiteral("invalid"));
    CHECK(v.value("signer").toMap().value("official").toBool());
    // None held, as in a Basecamp its developer built or before Logos's
    // catalogue has been read: whoever signed it.
    CHECK_EQ(statusOf(w.verdicts({}, true, OfficialNames()), "signer"), QStringLiteral("untrusted"));
}

// A release keeps its signature and digest through the model.
TEST(a_release_keeps_its_signature_and_digest) {
    PackageModel model;
    QVariantMap row = signedAt(catalogRow("repo1", "app", "1.0.0", "A"), 0, kAcmeDid, "Acme");
    QVariantList versions = row.value("versions").toList();
    QVariantMap version = versions.first().toMap();
    version.insert("sha256", "f00d");
    versions[0] = version;
    row.insert("versions", versions);
    model.setCatalog({row});
    const QVariantMap entry =
        model.rowAt(model.rowOf("app")).value("availableVersions").toList().first().toMap();
    CHECK_EQ(entry.value("signature").toMap().value("did").toString(), kAcmeDid);
    CHECK_EQ(entry.value("sha256").toString(), QStringLiteral("f00d"));
}

CHECK_MAIN()
