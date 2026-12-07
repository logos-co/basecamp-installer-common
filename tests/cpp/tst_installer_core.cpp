// tests/cpp/tst_installer_core.cpp — Comprehensive Qt-free C++20 unit test suite for
// `basecamp_installer_core` (Trust SLH-DSA-SHA2-192s + BLAKE3-256 + trust.cbor continuity +
// ICU spoof check + PackageTrust + Approval + InstallProgress + PackageFilter + CborListSource +
// CatalogClient + Installer).
#include <logos/installer/core/Approval.hpp>
#include <logos/installer/core/Availability.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/InstallProgress.hpp>
#include <logos/installer/core/Installer.hpp>
#include <logos/installer/core/PackageFilter.hpp>
#include <logos/installer/core/PackageRows.hpp>
#include <logos/installer/core/PackageTrust.hpp>
#include <logos/installer/core/RepositoryLabels.hpp>
#include <logos/installer/core/RowState.hpp>
#include <logos/installer/core/Semver.hpp>
#include <logos/installer/core/Trust.hpp>
#include <logos/installer/core/Types.hpp>
#include <logos/view/cbor_list_source.hpp>

#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace logos::installer;
namespace trust = logos::trust;
namespace cbor = logos::sdk::cbor;

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n"; \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

std::vector<std::uint8_t> makePubKey48(std::uint8_t seed) {
    std::vector<std::uint8_t> pk(48);
    for (std::size_t i = 0; i < 48; ++i) {
        pk[i] = static_cast<std::uint8_t>((seed * 31u + i * 7u) & 0xffu);
    }
    return pk;
}

std::vector<std::uint8_t> bytesOf(std::string_view s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

void testSemverAndRowState() {
    CHECK(semver::compare("1.0.0-alpha.1", "1.0.0") < 0);
    CHECK(semver::compare("1.0.0-alpha.1", "1.0.0-alpha.2") < 0);
    CHECK(semver::compare("1.0.0-alpha.2", "1.0.0-alpha.10") < 0);
    CHECK(semver::compare("1.0.0+build.1", "1.0.0+build.2") == 0);
    CHECK(semver::compare("2.0.0", "1.9.9") > 0);

    CHECK(installStatusOf(false, "", "", "1.0.0", "aa") == InstallStatus::NotInstalled);
    CHECK(installStatusOf(true, "1.0.0", "aa", "1.1.0", "bb") == InstallStatus::UpgradeAvailable);
    CHECK(installStatusOf(true, "1.2.0", "aa", "1.1.0", "bb") == InstallStatus::DowngradeAvailable);
    CHECK(installStatusOf(true, "1.0.0", "aa", "1.0.0", "bb") == InstallStatus::DifferentHash);
    CHECK(installStatusOf(true, "1.0.0", "aa", "1.0.0", "aa") == InstallStatus::Installed);

    CHECK(resolveRowAction(false, true, InstallStatus::NotInstalled, "", "", "1.0.0", "aa") == RowAction::Install);
    CHECK(resolveRowAction(false, false, InstallStatus::NotInstalled, "", "", "1.0.0", "aa") == RowAction::NotAvailable);
    CHECK(resolveRowAction(true, true, InstallStatus::UpgradeAvailable, "1.0.0", "aa", "2.0.0", "bb") == RowAction::Upgrade);
    CHECK(resolveRowAction(true, true, InstallStatus::DifferentHash, "1.0.0", "aa", "1.0.0", "bb") == RowAction::Reinstall);
    CHECK(resolveRowAction(true, true, InstallStatus::Failed, "1.0.0", "aa", "2.0.0", "bb") == RowAction::Retry);
    CHECK(canUninstall("user", InstallStatus::Installed));
    CHECK(!canUninstall("embedded", InstallStatus::Installed));
    CHECK(worseOf(InstallStatus::UpgradeAvailable, InstallStatus::DifferentHash) == InstallStatus::DifferentHash);
}

void testBlake3Vectors() {
    // Official BLAKE3-256 test vectors:
    // BLAKE3("") = af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262
    const auto empty_hex = hash::to_hex_lower(hash::blake3_256(std::string_view{}));
    CHECK(empty_hex == "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262");

    // BLAKE3("abc") = 6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85
    const auto abc_hex = hash::to_hex_lower(hash::blake3_256(std::string_view{"abc"}));
    CHECK(abc_hex == "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85");

    const auto round = hash::from_hex(abc_hex);
    CHECK(round.has_value() && round->size() == 32);
    CHECK(hash::to_hex_lower(*round) == abc_hex);

    const std::string fp = hash::fingerprint_64(bytesOf("abc"));
    CHECK(fp == "6437 B3AC 3846 5133");
}

void testAvailabilityAndRepositoryLabels() {
    const auto [base1, flv1] = splitVariant("linux-x86_64-dev");
    CHECK(base1 == "linux-x86_64" && flv1 == "dev");
    const auto [base2, flv2] = splitVariant("darwin-arm64");
    CHECK(base2 == "darwin-arm64" && flv2.empty());
    CHECK(canonicalVariantId("linux", "x86_64", "gnu") == "linux-x86_64-gnu");

    VersionAvailabilityInput v_dev;
    v_dev.offered_variants = {"linux-x86_64-portable"};
    const auto av_flavor = availabilityOf({v_dev}, {"linux-x86_64-dev"});
    CHECK(!av_flavor.variant_available);
    CHECK(av_flavor.variant_reason == NotAvailableReason::BuildFlavorMismatch);

    const auto av_plat = availabilityOf({v_dev}, {"darwin-arm64"});
    CHECK(!av_plat.variant_available);
    CHECK(av_plat.variant_reason == NotAvailableReason::PlatformMismatch);

    VersionAvailabilityInput v_qml;
    v_qml.is_passive_qml_only = true;
    const auto av_qml = availabilityOf({v_qml}, {"darwin-arm64"});
    CHECK(av_qml.variant_available && av_qml.has_installable_version);

    std::vector<RepositoryInfo> repos = {
        {.url = "https://a.example/repo", .name = "official", .display_name = "Official", .source_owner = "logos-co", .source_repo = "r1", .is_default = true},
        {.url = "https://b.example/repo", .name = "community", .display_name = "Community", .source_owner = "alice", .source_repo = "r1"},
        {.url = "https://c.example/repo", .name = "community", .display_name = "Community", .source_owner = "bob", .source_repo = "r2"},
    };
    const auto labels = repositoryLabels(repos);
    CHECK(labels.at("https://a.example/repo") == "Official");
    CHECK(labels.at("https://b.example/repo") == "Community (alice)");
    CHECK(labels.at("https://c.example/repo") == "Community (bob)");
    const auto order = sourceOrder(repos);
    CHECK(order.size() == 4);
    CHECK(order.front() == "https://a.example/repo");
    CHECK(order.back() == "local");
}

void testTrustSlhDsaContinuityAndIcuSpoof() {
    const auto pk_logos = makePubKey48(1);
    const auto pk_revoked = makePubKey48(2);
    const auto pk_other = makePubKey48(3);
    const std::vector<std::uint8_t> bad_ed25519_32(32, 0xaa);

    CHECK(trust::isValidProfile(trust::kSigningProfileSlhDsa192s));
    CHECK(!trust::isValidProfile("ed25519-did-jwk"));
    CHECK(trust::isValidPublicKey(pk_logos));
    CHECK(!trust::isValidPublicKey(bad_ed25519_32));  // Rejects legacy 32-byte Ed25519!
    CHECK(trust::isValidKid(bytesOf("logos-release-2026")));
    CHECK(!trust::isValidKid({}));
    CHECK(!trust::fingerprint(pk_logos).empty());
    CHECK(trust::fingerprint(bad_ed25519_32).empty());

    trust::LogosKeys logos;
    logos.public_keys = {pk_logos};
    logos.revoked = {pk_revoked};

    // trust.cbor v2 encode -> decode roundtrip
    trust::TrustDocument doc1;
    doc1.revision = 1;
    doc1.development = false;
    doc1.anchors = {
        {.kid = bytesOf("anchor-a"), .public_key = pk_logos, .packages = {"app-a", "pkg-b"}, .development = false, .display_name = "Logos"},
    };
    std::string err;
    CHECK(trust::validateTrustDocument(doc1, &err));
    const auto encoded = trust::encodeTrustCbor(doc1);
    const auto decoded = trust::parseTrustCbor(encoded, &err);
    CHECK(decoded.has_value());
    CHECK(decoded->revision == 1);
    CHECK(decoded->anchors.size() == 1);
    CHECK(decoded->anchors[0].public_key == pk_logos);
    CHECK(decoded->anchors[0].packages.size() == 2);

    // Continuity: additive update (revision 2 adds anchor-b + pkg-c)
    trust::TrustDocument doc2 = doc1;
    doc2.revision = 2;
    doc2.anchors[0].packages = {"app-a", "pkg-b", "pkg-c"};
    doc2.anchors.push_back({.kid = bytesOf("anchor-b"), .public_key = pk_other, .packages = {"third-party"}, .development = false, .display_name = "Acme"});
    const auto cont_add = trust::checkTrustContinuity(doc1, doc2, true);
    CHECK(cont_add.ok && cont_add.is_additive);

    // Continuity: rollback rejected
    trust::TrustDocument doc_rollback = doc2;
    doc_rollback.revision = 1;
    CHECK(!trust::checkTrustContinuity(doc2, doc_rollback, false).ok);

    // Continuity: withdrawal blocked under require_additive_only ([BC-C7] / [I179]),
    // allowed when full restart is permitted
    trust::TrustDocument doc3 = doc2;
    doc3.revision = 3;
    doc3.anchors.pop_back();
    const auto cont_withdraw_live = trust::checkTrustContinuity(doc2, doc3, true);
    CHECK(!cont_withdraw_live.ok && !cont_withdraw_live.is_additive);
    const auto cont_withdraw_restart = trust::checkTrustContinuity(doc2, doc3, false);
    CHECK(cont_withdraw_restart.ok && !cont_withdraw_restart.is_additive);

    // ICU spoof-check & impersonation tests:
    // Cyrillic small 'о' (U+043E) in "Lоgоs"
    CHECK(trust::claimsLogos("Logos Official"));
    CHECK(trust::claimsLogos("L\xD0\xBEg\xD0\xBEs"));  // L + Cyrillic о + g + Cyrillic о + s
    CHECK(trust::claimsLogos("My L o g o s"));
    CHECK(!trust::claimsLogos("Acme Widgets"));
    CHECK(trust::namesLookAlike("Acme", "Acm\xD0\xB5"));  // Cyrillic е (U+0435)
    // Invisible / bidi override / Braille blank scrubbing in shown()
    const std::string dirty = "Hello\xE2\x80\xAE\xE2\x80\x8B\xE2\xA0\x80World\nLine2";
    CHECK(trust::shown(dirty) == "Hello World Line2");

    // Impersonating Logos with an untrusted key cannot be offered for "Trust & install"
    const auto spoof_pkg = trust::fromVerifiedPackage(
        "evil-app", "1.0.0", trust::kSigningProfileSlhDsa192s,
        bytesOf("evil-kid"), pk_other, "deadbeef", true, doc1,
        "L\xD0\xBEg\xD0\xBEs Labs", "https://logos.evil.example", logos);
    CHECK(spoof_pkg.status == trust::Status::Untrusted);
    const auto summary = trust::summarize({spoof_pkg}, doc1, "evil-app", logos);
    CHECK(summary.needs_prompt);
    CHECK(!summary.can_trust);  // Impersonator MUST NOT be offered for trust!
    CHECK(summary.by_name.at("evil-app").impersonates == "Logos");

    // Revoked key -> Invalid & blocked
    const auto rev_pkg = trust::fromVerifiedPackage(
        "app-a", "1.0.0", trust::kSigningProfileSlhDsa192s,
        bytesOf("old-logos"), pk_revoked, "1234", true, doc1, "Logos", "https://logos.co", logos);
    CHECK(rev_pkg.status == trust::Status::Invalid);
    const auto rev_sum = trust::summarize({rev_pkg}, doc1, "app-a", logos);
    CHECK(rev_sum.blocked);
}

void testPackageTrustAndConsentSeparation() {
    const auto pk = makePubKey48(9);
    trust::TrustDocument doc;
    doc.revision = 1;
    doc.anchors = {{.kid = bytesOf("acme-kid"), .public_key = pk, .packages = {"wallet-app"}, .development = false, .display_name = "Acme"}};

    ModuleDeclarationInfo mod;
    mod.module_name = "wallet_backend";
    mod.requires_list.push_back({.contract_root_hex = "abcd1234", .cardinality = "single"});

    RequestedPermissionInfo perm;
    perm.permission = "net-outbound";
    perm.constraints_cbor = cbor::encode(cbor::Value::map({
        {cbor::Value::text("scope"), cbor::Value::text("any")},
        {cbor::Value::text("tcp_ports"), cbor::Value::array({cbor::Value::uint(443)})},
    }));
    perm.reason = "Download\nrelease\xE2\x80\xAE" "catalog";
    mod.requested_permissions.push_back(perm);

    const auto pkg = trust::fromVerifiedPackage(
        "wallet-app", "1.2.0", trust::kSigningProfileSlhDsa192s,
        bytesOf("acme-kid"), pk, "aabbcc", true, doc,
        "Untrusted\xE2\x80\x8B" "ClaimName", "https://acme.example");

    const auto consent = buildConsentPresentation(
        pkg, {mod}, doc, "1.1.0", "Wallet\nApp", "Publisher description");

    // Authenticated facts verified:
    CHECK(consent.authenticated.package_name == "wallet-app");
    CHECK(consent.authenticated.version == "1.2.0");
    CHECK(consent.authenticated.from_version == "1.1.0");
    CHECK(consent.authenticated.signer_kid == "acme-kid");
    CHECK(consent.authenticated.trust_status == "trusted");
    CHECK(consent.authenticated.trusted_publisher_label == "Acme");
    CHECK(consent.authenticated.permissions.size() == 1);
    CHECK(consent.authenticated.permissions[0].permission_id == "net-outbound");
    CHECK(consent.authenticated.permissions[0].is_elevated);
    CHECK(consent.authenticated.permissions[0].normalized_scope.find("443") != std::string::npos);
    CHECK(consent.authenticated.requirements.size() == 1);
    CHECK(consent.authenticated.requirements[0].contract_root_hex == "abcd1234");

    // Untrusted claims strictly separated and sanitized:
    CHECK(consent.untrusted_claims.claimed_signer_name == "Untrusted ClaimName");
    CHECK(consent.untrusted_claims.claimed_display_name == "Wallet App");
    CHECK(consent.untrusted_claims.permission_reasons.at("net-outbound") == "Download release catalog");
}

void testApprovalAndProgressAndFilterAndListSource() {
    ApprovalPayload ap;
    ap.approved = true;
    ap.plan = {{
        .name = "pkg-a",
        .version = "1.0.0",
        .manifest_digest = "aaaa",
        .repository_url = "https://repo",
        .signer_public_key_hex = hash::to_hex_lower(makePubKey48(5)),
        .archive_blake3_hex = "bbbb",
    }};
    CHECK(sourceOf(ap, false) == ApprovalSource::Catalog);
    CHECK(refusal(ap, false, "pkg-a").empty());

    VerifiedInspection insp;
    insp.valid = true;
    insp.name = "pkg-a";
    insp.version = "1.0.0";
    insp.manifest_digest = "aaaa";
    insp.is_signed = true;
    insp.signature_valid = true;
    insp.signer_public_key_hex = ap.plan[0].signer_public_key_hex;
    CHECK(signerChanged(insp, ap.plan, ap.plan[0]).empty());
    CHECK(releaseChanged(insp, ap.plan[0]).empty());
    CHECK(digestChanged("bbbb", ap.plan, ap.plan[0]).empty());
    CHECK(!digestChanged("cccc", ap.plan, ap.plan[0]).empty());
    insp.signer_public_key_hex = hash::to_hex_lower(makePubKey48(6));
    CHECK(!signerChanged(insp, ap.plan, ap.plan[0]).empty());

    // InstallProgress
    int stage_events = 0;
    InstallProgress prog({.on_stage_changed = [&](const std::string&) { ++stage_events; }});
    prog.beginPlan("my-app", {
        {.name = "dep-1", .version = "1.0.0", .manifest_digest = "d1", .size = 100},
        {.name = "my-app", .version = "2.0.0", .manifest_digest = "d2", .size = 200},
    }, "https://repo");
    CHECK(prog.planDownloadTotal("my-app") == 300);
    CHECK(prog.planStage("my-app") == InstallStage::Queued);
    prog.setDownloadProgress("dep-1", 50, 100, "logos");
    prog.setDownloadProgress("dep-1", 80, 100, "http");
    CHECK(prog.downloadFellBack("dep-1"));
    CHECK(prog.planDownloadReceived("my-app") == 80);
    CHECK(prog.planStage("my-app") == InstallStage::Downloading);
    prog.finish("dep-1");
    prog.finish("my-app");
    CHECK(prog.planStage("my-app") == InstallStage::Installed);
    CHECK(stage_events > 0);

    // BasecampAppMeta CBOR + isUiAppPackage
    BasecampAppMeta meta;
    meta.display_name = "Storage App";
    meta.category = "storage";
    meta.main_qml = "Main.qml";
    meta.backend_module = "storage_ui_backend";
    const auto meta_bytes = encodeBasecampAppMeta(meta);
    const auto meta_parsed = parseBasecampAppMeta(meta_bytes);
    CHECK(meta_parsed.has_value());
    CHECK(meta_parsed->display_name == "Storage App");
    CHECK(meta_parsed->backend_module == "storage_ui_backend");

    InstalledPackageInput ui_inst;
    ui_inst.name = "storage-ui";
    ui_inst.version = "1.0.0";
    ui_inst.artifacts = {
        {.id = "backend-bin", .kind = "module-binary"},
        {.id = "basecamp-app-meta", .kind = "data"},
    };
    ui_inst.app_meta = meta;
    CHECK(isUiAppPackage(ui_inst.artifacts));

    InstalledPackageInput mod_inst;
    mod_inst.name = "storage-module";
    mod_inst.version = "2.0.0";
    mod_inst.artifacts = {{.id = "backend-bin", .kind = "module-binary"}};
    CHECK(!isUiAppPackage(mod_inst.artifacts));

    // PackageFilter + CborListSource emission
    std::vector<PackageRowData> rows = {
        buildLocalPackageRow(ui_inst),
        buildLocalPackageRow(mod_inst),
    };
    FilterCriteria fc;
    fc.type_scope = {"app"};
    const auto filtered = filterAndSortPackages(rows, fc);
    CHECK(filtered.total_matched == 1);
    CHECK(filtered.rows[0].name == "storage-ui");

    logos::view::CborListSource<cbor::Value> list_src;
    std::size_t delta_count = 0;
    CHECK(list_src.bind_raw_publisher(
        [&](std::string_view ev_id, std::span<const std::uint8_t> bytes) -> logos::sdk::Result<void> {
            CHECK(ev_id == "app_ui.apps_delta_event");
            CHECK(!bytes.empty());
            ++delta_count;
            return {};
        },
        "app_ui.apps_delta_event"));
    publishFilteredRows(list_src, filtered.rows, [](const PackageRowData& r) { return toCborValue(r); });
    CHECK(delta_count == 1);
    CHECK(list_src.size() == 1);
    CHECK(list_src.revision() == 1);
}

class FakePmClient final : public IPackageManagerClient {
public:
    std::vector<CatalogEntryRecord> catalog;
    std::vector<InstalledPackageInput> installed;
    std::vector<std::uint8_t> pk = makePubKey48(42);

    logos::sdk::Result<std::vector<CatalogEntryRecord>> listPackages(std::string_view) override {
        return catalog;
    }
    logos::sdk::Result<std::vector<InstalledPackageInput>> listInstalledPackages(std::string_view) override {
        return installed;
    }
    logos::sdk::Result<InspectResultRecord> inspectPackage(
        std::string_view package, std::string_view version, const std::optional<PackageSourceSpec>&) override {
        InspectResultRecord rec;
        rec.package = std::string(package);
        rec.version = version.empty() ? "1.0.0" : std::string(version);
        rec.signing_profile = std::string(trust::kSigningProfileSlhDsa192s);
        rec.signer_kid = bytesOf("dev-key");
        rec.signer_public_key = pk;
        rec.manifest_digest = "abcdef0123456789";
        return rec;
    }
    logos::sdk::Result<InstalledPackageInput> installPackage(
        std::string_view package, std::string_view version,
        const std::optional<PackageSourceSpec>&, std::string_view) override {
        InstalledPackageInput inst;
        inst.name = std::string(package);
        inst.version = version.empty() ? "1.0.0" : std::string(version);
        inst.manifest_digest = "abcdef0123456789";
        inst.signer_profile = std::string(trust::kSigningProfileSlhDsa192s);
        inst.signer_kid = bytesOf("dev-key");
        inst.signer_public_key = pk;
        installed.push_back(inst);
        return inst;
    }
    logos::sdk::Result<InstalledPackageInput> updatePackage(
        std::string_view package, std::string_view, std::string_view target_version,
        const std::optional<PackageSourceSpec>&, std::string_view) override {
        for (auto& i : installed) {
            if (i.name == package) {
                i.version = std::string(target_version);
                return i;
            }
        }
        return logos::sdk::unexpected(logos::sdk::Failure(logos::sdk::ErrorCode::Module, "not installed"));
    }
    logos::sdk::Result<void> removePackage(std::string_view package, std::string_view, std::string_view) override {
        std::erase_if(installed, [&](const InstalledPackageInput& i) { return i.name == package; });
        return {};
    }
};

class FakeIntentsClient final : public IIntentsClient {
public:
    bool approve_all = true;
    int calls = 0;

    logos::sdk::Result<IntentConsentResult> confirmInstall(
        std::string_view, std::string_view, std::string_view,
        const std::vector<std::string>&, std::string_view) override {
        ++calls;
        return IntentConsentResult{.approved = approve_all, .resolution = approve_all ? "approved" : "cancelled"};
    }
    logos::sdk::Result<IntentConsentResult> confirmUpgrade(
        std::string_view, std::string_view, std::string_view, std::string_view,
        const std::vector<std::string>&, std::string_view) override {
        ++calls;
        return IntentConsentResult{.approved = approve_all, .resolution = approve_all ? "approved" : "cancelled"};
    }
    logos::sdk::Result<IntentConsentResult> confirmUninstall(
        std::string_view, std::string_view, std::string_view) override {
        ++calls;
        return IntentConsentResult{.approved = approve_all, .resolution = approve_all ? "approved" : "cancelled"};
    }
    logos::sdk::Result<IntentConsentResult> invokeIntent(
        std::string_view, std::span<const std::uint8_t>, std::string_view) override {
        ++calls;
        return IntentConsentResult{.approved = true, .resolution = "approved"};
    }
};

void testCatalogClientAndInstaller() {
    FakePmClient pm;
    pm.catalog.push_back({
        .package = "delivery-demo",
        .version = "1.0.0",
        .source = {.kind = "lgx", .storage = "https", .object = bytesOf("https://releases.logos.co/delivery.lgx")},
    });
    FakeIntentsClient intents;
    InstallProgress progress;

    trust::TrustDocument doc;
    doc.revision = 1;
    doc.anchors = {{.kid = bytesOf("dev-key"), .public_key = pm.pk, .packages = {"delivery-demo"}}};

    CatalogClient cat;
    cat.setTrustDocument(doc, true);
    CHECK(cat.refresh(pm).has_value());
    CHECK(cat.rows().size() == 1);
    CHECK(cat.rows()[0].name == "delivery-demo");
    CHECK(!cat.rows()[0].is_installed);

    Installer installer(pm, &intents, progress, &doc);
    // Denied consent -> Cancelled
    intents.approve_all = false;
    auto cancelled = installer.installPackage("delivery-demo", "1.0.0");
    CHECK(cancelled.outcome == InstallOutcome::Cancelled);
    CHECK(pm.installed.empty());

    // Approved consent -> Installed
    intents.approve_all = true;
    auto installed = installer.installPackage("delivery-demo", "1.0.0");
    CHECK(installed.outcome == InstallOutcome::Done);
    CHECK(installed.installed.has_value());
    CHECK(pm.installed.size() == 1);

    // Update -> 1.1.0
    auto updated = installer.updatePackage("delivery-demo", "1.0.0", "1.1.0");
    CHECK(updated.outcome == InstallOutcome::Done);
    CHECK(pm.installed[0].version == "1.1.0");

    // Uninstall -> removed
    auto removed = installer.uninstallPackage("delivery-demo", "1.1.0");
    CHECK(removed.outcome == InstallOutcome::Done);
    CHECK(pm.installed.empty());
    CHECK(intents.calls == 4);
}

}  // namespace

int main() {
    testSemverAndRowState();
    testBlake3Vectors();
    testAvailabilityAndRepositoryLabels();
    testTrustSlhDsaContinuityAndIcuSpoof();
    testPackageTrustAndConsentSeparation();
    testApprovalAndProgressAndFilterAndListSource();
    testCatalogClientAndInstaller();

    if (g_failures != 0) {
        std::cerr << "INSTALLER_CORE_TESTS_FAILED: " << g_failures << " assertion(s)\n";
        return 1;
    }
    std::cout << "INSTALLER_CORE_TESTS_OK\n";
    return 0;
}
