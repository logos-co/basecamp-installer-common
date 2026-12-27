// tests/cpp/tst_installer_core.cpp — Comprehensive Qt-free C++20 unit test suite for
// `basecamp_installer_core` (Trust SLH-DSA-SHA2-192s + BLAKE3-256 + trust.cbor continuity +
// ICU spoof check + PackageTrust + Approval + InstallProgress + PackageFilter + CborListSource +
// CatalogClient + PackageRequester + the route clients' requests + typed PM decoding). The route clients'
// lease: tst_route_lease.cpp.
#include <logos/installer/core/Approval.hpp>
#include <logos/installer/core/Availability.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/InstallProgress.hpp>
#include <logos/installer/core/Installer.hpp>
#include <logos/installer/core/RouteClients.hpp>
#include <logos/installer/core/PackageFilter.hpp>
#include <logos/installer/core/PackageRows.hpp>
#include <logos/installer/core/PackageTrust.hpp>
#include <logos/installer/core/RepositoryLabels.hpp>
#include <logos/installer/core/RowState.hpp>
#include <logos/installer/core/Semver.hpp>
#include <logos/installer/core/Trust.hpp>
#include <logos/installer/core/Types.hpp>
#include <logos/view/cbor_list_source.hpp>

#include "PmRecords.hpp"
#include "intents_module_client.hpp"
#include "lcn_NS_storage_fetch_client.hpp"
#include "logos_package_manager_client.hpp"
#include "intent_poll.hpp"

#include <unicode/putil.h>
#include <unicode/unorm2.h>
#include <unicode/uspoof.h>
#include <unicode/utf16.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <utility>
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

// A catalog entry names no variants: that a version has nothing for this system is known once the Package Manager has
// refused it for that.
void testNothingForThisSystem() {
    const auto entry = [](const char* version, const char* object) {
        CatalogEntryRecord e;
        e.package = "notes";
        e.version = version;
        e.source.kind = "lgx";
        e.source.storage = "local";
        e.source.object = bytesOf(object);
        return e;
    };
    using logos::sdk::Failure;
    const Failure refused(logos::sdk::ErrorCode::Module, "incompatible-platform: no variant for this platform");
    const Failure unreachable(logos::sdk::ErrorCode::Module, "source-unavailable");
    const std::vector<CatalogEntryRecord> both = {entry("2.0.0", "b"), entry("1.0.0", "a")};
    const auto shows = [](const CatalogClient& c, RowAction action, NotAvailableReason reason) {
        const auto* row = c.findRow("notes");
        return row && row->row_action == action && row->not_available_reason == reason;
    };

    CatalogClient c;
    c.rebuildRows(both, {});
    c.noteInspection("notes", "2.0.0", unreachable);
    CHECK(shows(c, RowAction::Install, NotAvailableReason::Available));
    c.noteInspection("notes", "2.0.0", refused);
    CHECK(shows(c, RowAction::NotAvailable, NotAvailableReason::PlatformMismatch));
    CHECK(!isUnavailableOnThisPlatform(*c.findRow("notes")));  // it stays in the list, where the person asked for it
    c.noteInspection("notes", "2.0.0", unreachable);
    CHECK(shows(c, RowAction::NotAvailable, NotAvailableReason::PlatformMismatch));

    // The older version is another one, and the same version from the same source keeps the mark when the list is read.
    selectVersion(*c.findMutableRow("notes"), 1);
    CHECK(shows(c, RowAction::Install, NotAvailableReason::Available));
    c.rebuildRows(both, {});
    CHECK(shows(c, RowAction::NotAvailable, NotAvailableReason::PlatformMismatch));

    // Installed in the older version: no update is offered that has nothing for this system.
    InstalledPackageInput inst;
    inst.name = "notes";
    inst.version = "1.0.0";
    c.rebuildRows(both, {inst});
    CHECK(shows(c, RowAction::NoOp, NotAvailableReason::PlatformMismatch));

    // A look that went well, another source, and a person who asks to look again each take it back.
    c.noteInspection("notes", "2.0.0", std::nullopt);
    c.rebuildRows(both, {});
    CHECK(shows(c, RowAction::Install, NotAvailableReason::Available));
    c.noteInspection("notes", "2.0.0", refused);
    c.rebuildRows({entry("2.0.0", "c")}, {});
    CHECK(shows(c, RowAction::Install, NotAvailableReason::Available));
    c.noteInspection("notes", "2.0.0", refused);
    c.forgetInspections();
    c.rebuildRows({entry("2.0.0", "c")}, {});
    CHECK(shows(c, RowAction::Install, NotAvailableReason::Available));
}

class FakePmClient final : public IPackageManagerClient {
public:
    std::vector<CatalogEntryRecord> catalog;
    std::vector<InstalledPackageInput> installed;
    std::vector<std::uint8_t> pk = makePubKey48(42);
    std::vector<ModuleDeclarationInfo> modules;
    int inspections = 0;

    logos::sdk::Result<std::vector<CatalogEntryRecord>> listPackages(std::string_view) override { return catalog; }
    logos::sdk::Result<std::vector<InstalledPackageInput>> listInstalledPackages(std::string_view) override {
        return installed;
    }
    logos::sdk::Result<InspectResultRecord> inspectPackage(
        std::string_view package, std::string_view version, const std::optional<PackageSourceSpec>&) override {
        ++inspections;
        InspectResultRecord rec;
        rec.package = std::string(package);
        rec.version = version.empty() ? "1.0.0" : std::string(version);
        rec.signing_profile = std::string(trust::kSigningProfileSlhDsa192s);
        rec.signer_kid = bytesOf("dev-key");
        rec.signer_public_key = pk;
        rec.manifest_digest = "abcdef0123456789";
        rec.modules = modules;
        return rec;
    }
    logos::sdk::Result<void> watchInstalledPackages(std::function<void()>) override { return {}; }
    void stopWatching() noexcept override {}
};

class FakeFetchClient final : public IStorageFetchClient {
public:
    std::vector<std::vector<std::uint8_t>> stat_locators;
    std::vector<std::vector<std::uint8_t>> read_locators;
    std::optional<FetchFailure> fail;
    std::vector<std::uint8_t> object;

    logos::sdk::Result<StatAnswer> statObject(std::span<const std::uint8_t> locator) override {
        stat_locators.emplace_back(locator.begin(), locator.end());
        if (fail) return StatAnswer{0, fail};
        return StatAnswer{object.size(), std::nullopt};
    }
    logos::sdk::Result<ReadAnswer> readObject(std::span<const std::uint8_t> locator, std::uint64_t offset,
                                              std::uint32_t length) override {
        read_locators.emplace_back(locator.begin(), locator.end());
        if (fail) return ReadAnswer{{}, fail};
        const auto end = std::min<std::uint64_t>(object.size(), offset + length);
        return ReadAnswer{std::vector<std::uint8_t>(object.begin() + static_cast<std::ptrdiff_t>(offset),
                                                    object.begin() + static_cast<std::ptrdiff_t>(end)),
                          std::nullopt};
    }
};

class FakeIntentsClient final : public IIntentsClient {
public:
    std::vector<InstallRequestFields> installs;
    std::vector<UpgradeRequestFields> upgrades;
    std::vector<UninstallRequestFields> uninstalls;
    std::vector<std::string> invoked;
    std::vector<std::pair<std::string, std::string>> results_asked;
    std::vector<std::string> cancelled;
    std::map<std::string, IntentOutcomeRecord> outcomes;  // by handle
    std::map<std::string, logos::sdk::Failure> failures;  // by handle: no answer, or a failure answer
    int seq = 0;

    IntentTicket next() {
        ++seq;
        return IntentTicket{"h" + std::to_string(seq), "r" + std::to_string(seq), false};
    }
    logos::sdk::Result<IntentTicket> confirmInstall(const InstallRequestFields& f) override {
        installs.push_back(f);
        return next();
    }
    logos::sdk::Result<IntentTicket> confirmUpgrade(const UpgradeRequestFields& f) override {
        upgrades.push_back(f);
        return next();
    }
    logos::sdk::Result<IntentTicket> confirmUninstall(const UninstallRequestFields& f) override {
        uninstalls.push_back(f);
        return next();
    }
    logos::sdk::Result<IntentTicket> invokeIntent(std::string_view intent, std::span<const std::uint8_t>,
                                                  std::string_view) override {
        invoked.emplace_back(intent);
        return next();
    }
    logos::sdk::Result<IntentOutcomeRecord> getIntentResult(std::string_view handle, std::string_view receipt) override {
        results_asked.emplace_back(handle, receipt);
        if (auto f = failures.find(std::string(handle)); f != failures.end()) return logos::sdk::unexpected(f->second);
        auto it = outcomes.find(std::string(handle));
        if (it == outcomes.end()) return IntentOutcomeRecord{};  // still pending
        return it->second;
    }
    logos::sdk::Result<bool> cancelIntent(std::string_view handle, std::string_view) override {
        cancelled.emplace_back(handle);
        return true;
    }
    void setEvents(Events) override {}
};

void testCatalogReads() {
    std::cout << "[catalog] Reads, and the configured catalog locator only...\n";
    FakePmClient pm;
    pm.catalog.push_back({
        .package = "delivery-demo",
        .version = "1.0.0",
        .source = {.kind = "lgx", .storage = "https", .object = bytesOf("https://releases.logos.co/delivery.lgx")},
    });
    trust::TrustDocument doc;
    doc.revision = 1;
    doc.anchors = {{.kid = bytesOf("dev-key"), .public_key = pm.pk, .packages = {"delivery-demo"}}};

    CatalogClient cat;
    cat.setTrustDocument(doc, true);
    CHECK(cat.refresh(pm).has_value());
    CHECK(cat.rows().size() == 1);
    CHECK(cat.rows()[0].name == "delivery-demo");
    CHECK(!cat.rows()[0].is_installed);
    CHECK(cat.lastCatalogRead().state == CatalogClient::CatalogRead::State::NotConfigured);

    // The configured locator is the one fetched, and only it: an entry's own source in the catalog is
    // never fetched as a catalog.
    UiCatalogMetadata meta;
    meta.sequence = 7;
    UiCatalogMetadataEntry e;
    e.package = "delivery-demo";
    e.version = "1.0.0";
    e.display_name = "Delivery";
    e.standalone_source = PackageSourceSpec{.kind = "lgx", .storage = "https", .object = bytesOf("https://elsewhere.example/c.cbor")};
    meta.entries.push_back(e);
    FakeFetchClient fetch;
    fetch.object = encodeUiCatalogMetadataCbor(meta);
    const auto locator = bytesOf("https://catalog.logos.co/ui.cbor");
    CHECK(cat.refresh(pm, &fetch, locator).has_value());
    CHECK(cat.lastCatalogRead().state == CatalogClient::CatalogRead::State::Ok);
    CHECK(fetch.stat_locators.size() == 1 && fetch.stat_locators[0] == locator);
    CHECK(!fetch.read_locators.empty());
    for (const auto& l : fetch.read_locators) CHECK(l == locator);
    CHECK(cat.rows()[0].display_name == "Delivery");

    // No locator configured: nothing is fetched, no fallback.
    FakeFetchClient idle;
    idle.object = fetch.object;
    CHECK(cat.refresh(pm, &idle, {}).has_value());
    CHECK(idle.stat_locators.empty() && idle.read_locators.empty());
    CHECK(cat.lastCatalogRead().state == CatalogClient::CatalogRead::State::NotConfigured);

    // `not-ready`: "catalog not available yet", asked once.
    FakeFetchClient notready;
    notready.fail = FetchFailure{"not-ready", "starting"};
    CHECK(cat.refresh(pm, &notready, locator).has_value());
    CHECK(cat.lastCatalogRead().state == CatalogClient::CatalogRead::State::NotReady);
    CHECK(notready.stat_locators.size() == 1);

    // An unlisted host: the provider's failure as it gave it, never retried.
    FakeFetchClient unlisted;
    unlisted.fail = FetchFailure{"unavailable", "host not in allowed_hosts"};
    CHECK(cat.refresh(pm, &unlisted, locator).has_value());
    CHECK(cat.lastCatalogRead().state == CatalogClient::CatalogRead::State::Failed);
    CHECK(cat.lastCatalogRead().code == "unavailable");
    CHECK(cat.lastCatalogRead().detail == "host not in allowed_hosts");
    CHECK(unlisted.stat_locators.size() == 1 && unlisted.read_locators.empty());
}

void testRequests() {
    std::cout << "[requests] Installs are requests to the person, never store writes...\n";
    FakePmClient pm;
    RequestedPermissionInfo net;
    net.permission = "net-outbound";
    ModuleDeclarationInfo mod;
    mod.module_name = "delivery_module";
    mod.requested_permissions.push_back(net);
    pm.modules = {mod};
    trust::TrustDocument doc;
    doc.revision = 1;
    doc.anchors = {{.kid = bytesOf("dev-key"), .public_key = pm.pk, .packages = {"delivery-demo"}}};

    // Consent never fails open: no intents client, no request.
    PackageRequester none(&pm, nullptr, &doc);
    auto refused = none.requestInstall("delivery-demo", "1.0.0");
    CHECK(!refused && refused.error().code == logos::sdk::ErrorCode::NotReady);
    CHECK(!none.requestUninstall("delivery-demo", "1.0.0"));
    CHECK(!none.requestUpgrade("delivery-demo", "1.0.0", "1.1.0"));
    CHECK(!none.requestIntent("basecamp.apps.launch"));

    FakeIntentsClient intents;
    PackageRequester req(&pm, &intents, &doc);
    auto inst = req.requestInstall("delivery-demo", "1.0.0");
    CHECK(inst.has_value());
    CHECK(inst && inst->handle == "h1" && inst->kind == PendingRequest::Kind::Install);
    CHECK(intents.installs.size() == 1);
    CHECK(intents.installs[0].package_name == "delivery-demo");
    CHECK(intents.installs[0].version == "1.0.0");
    CHECK(!intents.installs[0].signer_kid.empty());
    CHECK(intents.installs[0].requested_permissions == std::vector<std::string>{"net-outbound"});
    CHECK(!intents.installs[0].source.has_value());
    CHECK(req.pendingFor("delivery-demo").has_value());

    // An address is passed as given; a file on this machine, a `local` store path or a nix source is not.
    const PackageSourceSpec addr{.kind = "lgx", .storage = "https", .object = bytesOf("https://releases.logos.co/d.lgx")};
    CHECK(req.requestInstall("delivery-demo", "1.0.0", addr).has_value());
    CHECK(intents.installs.size() == 2 && intents.installs[1].source && intents.installs[1].source->object == addr.object);
    const int before = pm.inspections;
    CHECK(!req.requestInstall("delivery-demo", "1.0.0",
                              PackageSourceSpec{.kind = "lgx", .storage = "local", .object = bytesOf("/tmp/x.lgx")}));
    CHECK(!req.requestInstall("delivery-demo", "1.0.0",
                              PackageSourceSpec{.kind = "lgx", .storage = "https", .object = bytesOf("file:///tmp/x.lgx")}));
    CHECK(!req.requestInstall("delivery-demo", "1.0.0", PackageSourceSpec{.kind = "nix", .flake_ref = "github:x/y"}));
    CHECK(!req.requestInstall("delivery-demo", "1.0.0",
                              PackageSourceSpec{.kind = "lgx", .storage = "logos-storage",
                                                .object = bytesOf("/nix/store/0000-x/x.lgx")}));
    CHECK(intents.installs.size() == 2);
    CHECK(pm.inspections == before);

    // [Fable F4] A read with a view's source asks the same: nothing is inspected for a file.
    for (const auto& bad : {PackageSourceSpec{.kind = "lgx", .storage = "local", .object = bytesOf("x.lgx")},
                            PackageSourceSpec{.kind = "lgx", .storage = "https", .object = bytesOf("file:///tmp/x.lgx")},
                            PackageSourceSpec{.kind = "lgx", .storage = "logos-storage",
                                              .object = bytesOf("/nix/store/0000-x/x.lgx")},
                            PackageSourceSpec{.kind = "nix", .flake_ref = "github:x/y"}}) {
        auto v = req.verifyPackage("delivery-demo", "1.0.0", bad);
        CHECK(!v && v.error().code == logos::sdk::ErrorCode::InvalidParams);
    }
    CHECK(pm.inspections == before);
    CHECK(req.verifyPackage("delivery-demo", "1.0.0", addr).has_value());
    CHECK(pm.inspections == before + 1);

    // Upgrade: `confirm_upgrade` with what the target adds over the installed version.
    InstalledPackageInput old;
    old.name = "delivery-demo";
    old.version = "1.0.0";
    pm.installed = {old};
    const std::size_t inst_count = intents.installs.size();
    auto up = req.requestUpgrade("delivery-demo", "1.0.0", "1.1.0");
    CHECK(up.has_value());
    CHECK(intents.upgrades.size() == 1);
    CHECK(intents.upgrades[0].from_version == "1.0.0" && intents.upgrades[0].to_version == "1.1.0");
    CHECK(intents.upgrades[0].added_permissions == std::vector<std::string>{"net-outbound"});
    CHECK(intents.installs.size() == inst_count);

    auto un = req.requestUninstall("delivery-demo", "1.0.0");
    CHECK(un.has_value());
    CHECK(intents.uninstalls.size() == 1 && intents.uninstalls[0].package_name == "delivery-demo");

    auto launch = req.requestIntent("basecamp.apps.launch");
    CHECK(launch.has_value() && launch->kind == PendingRequest::Kind::Intent);
    CHECK(intents.invoked == std::vector<std::string>{"basecamp.apps.launch"});

    // Following: pending answers nothing; settled answers the outcome, pulled with the receipt.
    CHECK(!req.settle(inst->handle).has_value());
    CHECK(intents.results_asked.back() == std::make_pair(std::string("h1"), std::string("r1")));
    intents.outcomes["h1"] = IntentOutcomeRecord{.resolved = true, .approved = false, .resolution = "denied"};
    auto settled = req.settle("h1");
    CHECK(settled && settled->outcome.resolution == "denied" && settled->request.package_name == "delivery-demo");
    CHECK(!req.settle("h1").has_value());     // settled once
    CHECK(!req.settle("other-module").has_value());  // another module's request

    // [Fable F2] A call with no answer keeps the request; intents_module no longer knowing it is an outcome
    // not known, never "failed". [Fable, fix round, point 2] No other failure answer ends it: the intents
    // client stops asking only on `unknown-handle` too.
    using logos::sdk::Failure;
    using logos::sdk::ErrorCode;
    intents.failures[up->handle] = Failure(ErrorCode::Transport, "route ended");
    CHECK(!req.settle(up->handle).has_value());
    const auto held = req.pending();
    CHECK(std::any_of(held.begin(), held.end(), [&](const PendingRequest& p) { return p.handle == up->handle; }));
    intents.failures[up->handle] = Failure(ErrorCode::Module, "unknown-handle");
    auto lost = req.settle(up->handle);
    CHECK(lost && lost->outcome.resolved && !lost->outcome.approved);
    CHECK(lost && lost->outcome.resolution == "unknown" && lost->outcome.error_code == "unknown-handle");
    CHECK(!req.settle(up->handle).has_value());  // settled once
    for (const char* other : {"bad-request: wrong receipt", "rate-limited", "unavailable", "failed"}) {
        intents.failures[launch->handle] = Failure(ErrorCode::Module, other);
        CHECK(!req.settle(launch->handle).has_value());
        const auto still = req.pending();
        CHECK(std::any_of(still.begin(), still.end(),
                          [&](const PendingRequest& p) { return p.handle == launch->handle; }));
    }
    intents.failures[launch->handle] = Failure(ErrorCode::Module, "unknown-handle");
    auto gone = req.settle(launch->handle);
    CHECK(gone && gone->outcome.resolution == "unknown");
    // A Module failure that is not an intents answer is no answer.
    auto again = req.requestUninstall("delivery-demo", "1.0.0");
    CHECK(again.has_value());
    intents.failures[again->handle] = Failure(ErrorCode::Module, "provider handler failed");
    CHECK(!req.settle(again->handle).has_value());
    CHECK(req.cancel(un->handle).has_value());
    CHECK(intents.cancelled.back() == un->handle);
    CHECK(!req.cancel("other-module").has_value());
}

void testRouteRequests() {
    std::cout << "[routes] Each client's route: generated root and schema, narrow access, its provider...\n";
    using ::logos::client::IntentsModuleClient;
    using ::logos::client::LcnNSStorageFetchClient;
    using ::logos::client::LogosPackageManagerClient;
    auto has = [](const std::optional<std::vector<std::array<std::uint8_t, 32>>>& list,
                  const std::array<std::uint8_t, 32>& root) {
        return list && std::find(list->begin(), list->end(), root) != list->end();
    };
    auto sorted = [](const std::optional<std::vector<std::array<std::uint8_t, 32>>>& list) {
        return list && std::is_sorted(list->begin(), list->end()) &&
               std::adjacent_find(list->begin(), list->end()) == list->end();
    };

    RouteClientOptions at_pm;
    at_pm.provider = logos::sdk::RouteProviderAddress{"package_manager", std::nullopt};
    const auto pmr = packageManagerReadRoute(at_pm);
    using P = LogosPackageManagerClient;
    CHECK(pmr.contract_root == P::contract_root);
    CHECK(pmr.schema_cbor.size() == P::schema_response.size());
    CHECK(pmr.request_key.empty());
    CHECK(pmr.provider && pmr.provider->provider == "package_manager");
    CHECK(pmr.access.methods && pmr.access.methods->size() == 4u && sorted(pmr.access.methods));
    CHECK(has(pmr.access.methods, P::method_root_list_packages));
    CHECK(has(pmr.access.methods, P::method_root_list_installed_packages));
    CHECK(has(pmr.access.methods, P::method_root_inspect_package));
    CHECK(has(pmr.access.methods, P::method_root_watch_installed_packages));
    CHECK(!has(pmr.access.methods, P::method_root_install_package));
    CHECK(!has(pmr.access.methods, P::method_root_update_package));
    CHECK(!has(pmr.access.methods, P::method_root_remove_package));
    CHECK(!has(pmr.access.methods, P::method_root_get_runtime_handoff));
    CHECK(pmr.access.subscribe_events && pmr.access.subscribe_events->size() == 1u &&
          (*pmr.access.subscribe_events)[0] == P::event_root_installed_packages_changed_event);
    CHECK(!has(pmr.access.subscribe_events, P::event_root_operation_progress_event));
    // [Fable F1] Left out: an empty `publish_events` lets the provider deliver nothing, the watch's hint
    // included (RUNTIME l.2923-2925, l.2937).
    CHECK(!pmr.access.publish_events.has_value());

    RouteClientOptions at_store;
    at_store.provider = logos::sdk::RouteProviderAddress{"local_store", std::nullopt};
    const auto sfr = storageFetchReadRoute(at_store);
    using S = LcnNSStorageFetchClient;
    CHECK(sfr.contract_root == S::contract_root);
    CHECK(sfr.provider && sfr.provider->provider == "local_store");
    CHECK(sfr.access.methods && sfr.access.methods->size() == 2u && sorted(sfr.access.methods));
    CHECK(has(sfr.access.methods, S::method_root_stat_object));
    CHECK(has(sfr.access.methods, S::method_root_read_object));
    CHECK(!has(sfr.access.methods, S::method_root_fetch_readiness));
    CHECK(sfr.access.subscribe_events && sfr.access.subscribe_events->empty());
    CHECK(sfr.access.publish_events && sfr.access.publish_events->empty());

    RouteClientOptions at_intents;
    at_intents.provider = logos::sdk::RouteProviderAddress{"configured_intents", std::nullopt};
    using I = IntentsModuleClient;
    const auto ir = intentsRequestRoute(at_intents, false);
    CHECK(ir.contract_root == I::contract_root);
    CHECK(ir.access.methods && ir.access.methods->size() == 5u && sorted(ir.access.methods));
    CHECK(has(ir.access.methods, I::method_root_confirm_install));
    CHECK(has(ir.access.methods, I::method_root_confirm_upgrade));
    CHECK(has(ir.access.methods, I::method_root_confirm_uninstall));
    CHECK(has(ir.access.methods, I::method_root_get_intent_result));
    CHECK(has(ir.access.methods, I::method_root_cancel_intent));
    CHECK(!has(ir.access.methods, I::method_root_invoke_intent));
    CHECK(!has(ir.access.methods, I::method_root_respond_intent));
    CHECK(!has(ir.access.methods, I::method_root_list_pending_intents));
    CHECK(!has(ir.access.methods, I::method_root_register_presenter));
    // No `intent_resolved_event` (a broadcast no rule lets a backend receive): the client asks instead.
    CHECK(ir.access.subscribe_events && ir.access.subscribe_events->empty());
    CHECK(!has(ir.access.subscribe_events, I::event_root_intent_resolved_event));
    CHECK(ir.access.publish_events && ir.access.publish_events->empty());
    CHECK(ir.provider && ir.provider->provider == "configured_intents");
    const auto iri = intentsRequestRoute(at_intents, true);
    CHECK(iri.access.methods && iri.access.methods->size() == 6u && has(iri.access.methods, I::method_root_invoke_intent));
}

// When the intents client asks again about a request it raised (intent_poll.hpp).
void testIntentPollSchedule() {
    std::cout << "[poll] unsettled requests are asked about at 1 s, 2 s later, then every 4 s...\n";
    using detail::IntentPollSchedule;
    using std::chrono::milliseconds;
    const auto t0 = IntentPollSchedule::Clock::time_point{} + std::chrono::hours(1);
    // A question that comes back at once: the schedule alone (the asks still out are below).
    auto asked = [](IntentPollSchedule& sch, IntentPollSchedule::Clock::time_point at) {
        auto d = sch.due(at);
        for (const auto& h : d) sch.back(h);
        return d;
    };
    IntentPollSchedule s;
    CHECK(!s.next().has_value());
    CHECK(asked(s, t0 + milliseconds(60000)).empty());  // nothing raised: nothing asked, ever

    s.watch("h1", t0);
    CHECK(s.next() == t0 + milliseconds(1000));
    CHECK(asked(s, t0 + milliseconds(999)).empty());
    CHECK(asked(s, t0 + milliseconds(1000)) == std::vector<std::string>{"h1"});
    CHECK(asked(s, t0 + milliseconds(1000)).empty());  // once per time
    CHECK(s.next() == t0 + milliseconds(3000));
    CHECK(asked(s, t0 + milliseconds(3000)) == std::vector<std::string>{"h1"});
    CHECK(s.next() == t0 + milliseconds(7000));
    CHECK(asked(s, t0 + milliseconds(7000)) == std::vector<std::string>{"h1"});
    CHECK(s.next() == t0 + milliseconds(11000));  // 4 s from here on
    CHECK(asked(s, t0 + milliseconds(11000)) == std::vector<std::string>{"h1"});
    CHECK(s.next() == t0 + milliseconds(15000));

    // Still asked about after a minute: a person may take that long.
    auto at = t0 + milliseconds(15000);
    for (int i = 0; i < 15; ++i, at += milliseconds(4000)) CHECK(asked(s, at) == std::vector<std::string>{"h1"});

    // Another request: from 1 s again, both asked about.
    s.watch("h2", at);
    CHECK(s.next() == at + milliseconds(1000));
    CHECK((asked(s, at + milliseconds(1000)) == std::vector<std::string>{"h1", "h2"}));

    // An answer about one leaves the other; an answer about the last stops the asking.
    s.forget("h1");
    CHECK(s.size() == 1u);
    CHECK(asked(s, at + milliseconds(3000)) == std::vector<std::string>{"h2"});
    s.forget("h2");
    CHECK(!s.next().has_value());
    CHECK(asked(s, at + milliseconds(60000)).empty());

    // [Fable F2] Asks with no answer back off: 8 s, 16 s, then every 30 s. One round counts once; an
    // answer brings the asking back to every 4 s; a new request to 1 s.
    IntentPollSchedule b;
    b.watch("h3", t0);
    CHECK(asked(b, t0 + milliseconds(1000)) == std::vector<std::string>{"h3"});
    b.unanswered(t0 + milliseconds(1010));
    CHECK(b.next() == t0 + milliseconds(1010 + 8000));
    b.unanswered(t0 + milliseconds(1020));  // the same round
    CHECK(b.next() == t0 + milliseconds(1010 + 8000));
    auto u = t0 + milliseconds(9010);
    CHECK(asked(b, u) == std::vector<std::string>{"h3"});
    CHECK(b.next() == u + milliseconds(8000));  // a backoff stays until the asks are answered
    b.unanswered(u + milliseconds(10));
    CHECK(b.next() == u + milliseconds(10 + 16000));
    u += milliseconds(10 + 16000);
    CHECK(asked(b, u) == std::vector<std::string>{"h3"});
    b.unanswered(u + milliseconds(10));
    CHECK(b.next() == u + milliseconds(10 + 30000));
    u += milliseconds(10 + 30000);
    CHECK(asked(b, u) == std::vector<std::string>{"h3"});
    b.unanswered(u + milliseconds(10));
    CHECK(b.next() == u + milliseconds(10 + 30000));  // never longer
    u += milliseconds(10 + 30000);
    CHECK(asked(b, u) == std::vector<std::string>{"h3"});
    b.answered();
    CHECK(asked(b, u + milliseconds(30000)) == std::vector<std::string>{"h3"});
    CHECK(b.next() == u + milliseconds(30000 + 4000));
    b.watch("h4", u + milliseconds(31000));
    CHECK(b.next() == u + milliseconds(31000 + 1000));

    // [Fable, fix round, point 1] A request whose last question has not come back is not asked about
    // again until it has; the times go on, and a request that has come back is asked about.
    IntentPollSchedule o;
    o.watch("h5", t0);
    o.watch("h6", t0);
    CHECK((o.due(t0 + milliseconds(1000)) == std::vector<std::string>{"h5", "h6"}));
    CHECK(o.isOut("h5") && o.isOut("h6"));
    o.back("h6");
    CHECK(o.due(t0 + milliseconds(3000)) == std::vector<std::string>{"h6"});  // h5 is still out
    CHECK(o.next() == t0 + milliseconds(7000));
    CHECK(o.due(t0 + milliseconds(7000)).empty());  // neither came back: nothing more queued
    CHECK(o.next() == t0 + milliseconds(11000));
    o.back("h5");
    o.back("h6");
    CHECK((o.due(t0 + milliseconds(11000)) == std::vector<std::string>{"h5", "h6"}));
    o.forget("h5");  // answered while out: gone, and not out
    CHECK(!o.isOut("h5") && o.size() == 1u);
    o.back("h5");    // its question returns after: nothing changes
    CHECK(o.size() == 1u);
    IntentPollSchedule idle;
    idle.unanswered(t0);  // nothing held: nothing scheduled
    CHECK(!idle.next().has_value());
}

void testTypedDecoding() {
    std::cout << "[typed] PM records are read from the generated types (M11)...\n";
    namespace pmg = ::logos::package_manager;
    pmg::Installed_package_record rec;
    rec.identity = {"delivery-demo", "1.2.0"};
    rec.variant = "darwin-arm64";
    pmg::Package_source_AR_Lgx lgx;
    lgx.storage = "https";
    lgx.object = bytesOf("https://releases.logos.co/d.lgx");
    rec.source.arm = lgx;
    for (std::size_t i = 0; i < 48; ++i) rec.signer.public_key[i] = static_cast<std::uint8_t>(i);
    rec.manifest_commitment.value_root.fill(0xab);
    ::logos::package_manifest::Module_declaration m;
    m.module = "delivery_module";
    m.artifact = "bin";
    ::logos::schema_commitment pc;
    pc.schema_root.fill(0x11);
    m.primary_contract = pc;
    ::logos::package_manifest::Requested_permission rp;
    rp.permission = "net-outbound";
    rp.reason = "relay";
    m.requested_permissions = std::vector<::logos::package_manifest::Requested_permission>{rp};
    rec.modules.push_back(m);
    pmg::Installed_artifact art;
    art.id = "bin";
    art.kind = pmg::Installed_artifact_Kind::Module_binary;
    art.local_path = "/store/bin";
    art.hash.fill(0x22);
    rec.artifacts.push_back(art);

    const auto inst = records::fromInstalledRecord(rec);
    CHECK(inst.name == "delivery-demo" && inst.version == "1.2.0" && inst.variant == "darwin-arm64");
    CHECK(inst.source_kind == "lgx" && inst.source_storage == "https");
    CHECK(inst.signer_public_key.size() == 48u && inst.signer_public_key[47] == 47);
    CHECK(inst.manifest_digest.size() == 64u && inst.manifest_digest.starts_with("abab"));
    CHECK(inst.modules.size() == 1u && inst.modules[0].module_name == "delivery_module");
    CHECK(inst.modules[0].primary_contract_root_hex.starts_with("1111"));
    CHECK(inst.modules[0].requested_permissions.size() == 1u &&
          inst.modules[0].requested_permissions[0].reason == "relay");
    CHECK(inst.artifacts.size() == 1u && inst.artifacts[0].kind == "module-binary");

    pmg::Package_catalog_entry ce;
    ce.identity = {"delivery-demo", "1.3.0"};
    pmg::Package_source_AR_Nix nix;
    nix.flake_ref = "github:logos-co/delivery";
    ce.source.arm = nix;
    const auto entry = records::fromCatalogEntry(ce);
    CHECK(entry.package == "delivery-demo" && entry.version == "1.3.0" && entry.source.kind == "nix" &&
          entry.source.flake_ref == "github:logos-co/delivery");

    pmg::Package_error err{pmg::Package_error_code::Package_unavailable, std::string("gone")};
    CHECK(records::packageFailure(err).message.value_or("") == "package-unavailable: gone");
    CHECK(records::packageErrorCode(pmg::Package_error_code::Denied) == "denied");
    pmg::Package_error denied_err{pmg::Package_error_code::Denied, std::string("consent refused")};
    CHECK(records::packageFailure(denied_err).message.value_or("") == "denied: consent refused");

    // A response decoded from its CBOR by the generated codec, not by field lookups.
    pmg::List_packages_response resp;
    pmg::List_packages_response_AR_Map_packages page;
    page.packages.push_back(ce);
    resp.arm = page;
    auto bytes = ::logos::sdk::encode(resp);
    CHECK(bytes.has_value());
    if (bytes) {
        auto back = ::logos::sdk::decode<pmg::List_packages_response>(*bytes);
        CHECK(back.has_value());
        if (back) {
            const auto* p = std::get_if<pmg::List_packages_response_AR_Map_packages>(&back->arm);
            CHECK(p && p->packages.size() == 1u && records::fromCatalogEntry(p->packages[0]).version == "1.3.0");
        }
    }
}

void testQ5ViewAppDetectionAndMeta() {
    namespace pmg = ::logos::package_manager;
    namespace mf = ::logos::package_manifest;
    namespace cbor = ::logos::sdk::cbor;

    // 1. Positive Q5 detection via manifest `path`, POSIX `local_path`, and Windows `local_path`.
    const ModuleDeclarationInfo back_mod{"storage_ui_backend", "storage_ui_backend", std::string(64, 'a'), {}, {}};
    const ModuleDeclarationInfo view_mod{"storage_ui_view", "storage_ui_view", "", {}, {}};
    const std::vector<ModuleDeclarationInfo> q5_mods{back_mod, view_mod};

    PackageArtifactInfo rel_art{"storage_ui_view-view-meta", "resource", "", "storage_ui_view/view.cbor", ""};
    CHECK(isUiAppPackage({rel_art}));
    CHECK(isUiAppPackage({rel_art}, q5_mods));

    PackageArtifactInfo posix_art{"storage_ui_view-view-meta", "resource", "/store/r/a/storage_ui_view/view.cbor", "", ""};
    CHECK(isUiAppPackage({posix_art}, q5_mods));

    PackageArtifactInfo win_art{"storage_ui_view-view-meta", "resource", "C:\\store\\r\\a\\storage_ui_view\\view.cbor", "", ""};
    CHECK(isUiAppPackage({win_art}, q5_mods));

    // 2. Anti-spoofing negative cases (`VR-C3`).
    // Non-resource kind rejected.
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "data", "", "storage_ui_view/view.cbor", ""}}, q5_mods));
    // Traversal / multi-segment / backslash in manifest relative `path` rejected.
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "resource", "", "../view.cbor", ""}}));
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "resource", "", "a/b/view.cbor", ""}}));
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "resource", "", "/storage_ui_view/view.cbor", ""}}));
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "resource", "", "storage_ui_view\\view.cbor", ""}}));
    CHECK(!isUiAppPackage({PackageArtifactInfo{"x", "resource", "", "-bad/view.cbor", ""}}));
    // Spoofed `docs/view.cbor` in a pure backend package (no matching consumer-only module) rejected.
    PackageArtifactInfo spoof_docs{"docs-meta", "resource", "", "docs/view.cbor", ""};
    CHECK(!isUiAppPackage({spoof_docs}, {back_mod}));
    // Spoofed `storage_ui_backend/view.cbor` where module is a provider (non-empty primary_contract) rejected.
    PackageArtifactInfo spoof_prov{"prov-meta", "resource", "", "storage_ui_backend/view.cbor", ""};
    CHECK(!isUiAppPackage({spoof_prov}, q5_mods));

    // 3. `parseQ5ViewMeta` positive & negative checks.
    const auto valid_view_cbor = cbor::encode(cbor::Value::map({
        {cbor::Value::text("entry"), cbor::Value::text("Main.qml")},
        {cbor::Value::text("icon"), cbor::Value::text("storage.png")},
        {cbor::Value::text("title"), cbor::Value::text("Logos Storage")},
    }));
    const auto parsed = parseQ5ViewMeta(valid_view_cbor);
    CHECK(parsed.has_value());
    if (parsed) {
        CHECK(parsed->display_name == "Logos Storage");
        CHECK(parsed->main_qml == "Main.qml");
        CHECK(parsed->icon == "storage.png");
    }
    const auto missing_title = cbor::encode(cbor::Value::map({
        {cbor::Value::text("entry"), cbor::Value::text("Main.qml")},
    }));
    CHECK(!parseQ5ViewMeta(missing_title).has_value());
    std::vector<std::uint8_t> oversize(kMaxQ5ViewCborBytes + 1u, 0xa0);
    CHECK(!parseQ5ViewMeta(oversize).has_value());

    // 4. `fromInstalledRecord` + `buildLocalPackageRow` + `buildPackageRow` (`VR-C4`), plus symlink refusal.
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "bic_q5_view_meta_test";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    std::filesystem::create_directories(tmp / "storage_ui_view", ec);
    const auto view_file = tmp / "storage_ui_view" / "view.cbor";
    {
        std::ofstream ofs(view_file, std::ios::binary);
        ofs.write(reinterpret_cast<const char*>(valid_view_cbor.data()),
                  static_cast<std::streamsize>(valid_view_cbor.size()));
    }

    pmg::Installed_package_record rec;
    rec.identity = {"logos-storage-ui", "4.0.0"};
    rec.variant = "linux-x86_64";
    pmg::Package_source_AR_Lgx lgx;
    lgx.storage = "local";
    lgx.object = std::vector<std::uint8_t>{0x01};
    rec.source.arm = lgx;
    rec.signer.public_key.fill(0x33);
    rec.manifest_commitment.value_root.fill(0x44);

    mf::Module_declaration m_back;
    m_back.module = "storage_ui_backend";
    m_back.artifact = "storage_ui_backend";
    ::logos::schema_commitment sc;
    sc.schema_root.fill(0x55);
    m_back.primary_contract = sc;
    rec.modules.push_back(m_back);

    mf::Module_declaration m_view;
    m_view.module = "storage_ui_view";
    m_view.artifact = "storage_ui_view";
    rec.modules.push_back(m_view);

    pmg::Installed_artifact a_meta;
    a_meta.id = "storage_ui_view-view-meta";
    a_meta.kind = pmg::Installed_artifact_Kind::Resource;
    a_meta.local_path = view_file.string();
    a_meta.hash.fill(0x66);
    rec.artifacts.push_back(a_meta);

    const auto inst = records::fromInstalledRecord(rec);
    CHECK(inst.app_meta.has_value());
    if (inst.app_meta) {
        CHECK(inst.app_meta->display_name == "Logos Storage");
        CHECK(inst.app_meta->main_qml == "Main.qml");
        CHECK(inst.app_meta->icon == "storage.png");
        CHECK(inst.app_meta->backend_module == "storage_ui_backend");
    }

    const auto local_row = buildLocalPackageRow(inst);
    CHECK(local_row.package_type == "app");
    CHECK(local_row.display_name == "Logos Storage");
    CHECK(local_row.module_name == "storage_ui_backend");
    CHECK(local_row.icon_url == "storage.png");

    CatalogPackageInput cat;
    cat.name = "logos-storage-ui";
    cat.package_type = "module";
    PackageVersionInfo vi;
    vi.version = "4.0.0";
    cat.versions.push_back(vi);
    const auto merged_row = buildPackageRow(cat, {{"logos-storage-ui", inst}}, {});
    CHECK(merged_row.package_type == "app");
    CHECK(merged_row.display_name == "Logos Storage");
    CHECK(merged_row.module_name == "storage_ui_backend");
    CHECK(merged_row.icon_url == "storage.png");

    // Symlink negative control: a symlinked `view.cbor` must be refused.
    std::filesystem::create_directories(tmp / "link_case" / "storage_ui_view", ec);
    const auto sym_file = tmp / "link_case" / "storage_ui_view" / "view.cbor";
#if defined(_WIN32)
    // Needs the right to make links; <filesystem> of MinGW has none.
    constexpr DWORD kUnprivileged = 0x2;  // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
    const bool linked = ::CreateSymbolicLinkW(sym_file.c_str(), view_file.c_str(), kUnprivileged) != 0;
#else
    std::filesystem::create_symlink(view_file, sym_file, ec);
    const bool linked = !ec;
#endif
    if (linked) {
        CHECK(std::ifstream(sym_file, std::ios::binary).good());
        rec.artifacts[0].local_path = sym_file.string();
        const auto sym_inst = records::fromInstalledRecord(rec);
        CHECK(!sym_inst.app_meta.has_value());
    } else {
        std::cout << "NOT TESTED: a symbolic link, which could not be made here\n";
    }

    // A path is UTF-8 on every system, whatever the person's folder is called.
    const std::string other_script = "Jos\xC3\xA9 \xD0\x96\xD1\x83\xD0\xBA \xE5\x90\x8D";
    const std::u8string named(other_script.begin(), other_script.end());
    const auto named_dir = tmp / std::filesystem::path(named) / "storage_ui_view";
    std::filesystem::create_directories(named_dir, ec);
    std::filesystem::copy_file(view_file, named_dir / "view.cbor", ec);
    CHECK(!ec);
    const std::u8string named_file = (named_dir / "view.cbor").u8string();
    rec.artifacts[0].local_path = std::string(named_file.begin(), named_file.end());
    CHECK(records::fromInstalledRecord(rec).app_meta.has_value());
    CHECK(hash::blake3_256_file(rec.artifacts[0].local_path) == hash::blake3_256(valid_view_cbor));
    CHECK(!hash::blake3_256_file("no such file \xFF").has_value());
    std::filesystem::remove_all(tmp, ec);
}

// A digest of what ICU's tables say about every code point: its compatibility form and its look-alike skeleton. The
// builds of this library carry different selections of ICU's data; the flake compares their digests.
std::string lookAlikeTables() {
    static_cast<void>(logos::trust::namesLookAlike("a", "b"));   // the library opens the tables, so they are those that it uses
    UErrorCode status = U_ZERO_ERROR;
    const UNormalizer2* const nfkc = unorm2_getNFKCInstance(&status);
    USpoofChecker* const checker = uspoof_open(&status);
    if (U_FAILURE(status)) return u_errorName(status);
    std::vector<std::uint8_t> said;
    UChar out[64];
    const auto add = [&](std::int32_t length) {
        if (U_FAILURE(status) || length > 64) length = -1;
        said.push_back(static_cast<std::uint8_t>(length));
        for (std::int32_t i = 0; i < length; ++i) {
            said.push_back(static_cast<std::uint8_t>(out[i] >> 8));
            said.push_back(static_cast<std::uint8_t>(out[i] & 0xff));
        }
    };
    for (UChar32 c = 0; c <= 0x10FFFF; ++c) {
        if (U_IS_SURROGATE(c)) continue;
        UChar in[2];
        std::int32_t n = 0;
        U16_APPEND_UNSAFE(in, n, c);
        status = U_ZERO_ERROR;
        add(unorm2_normalize(nfkc, in, n, out, 64, &status));
        status = U_ZERO_ERROR;
        add(uspoof_getSkeleton(checker, 0, in, n, out, 64, &status));
    }
    uspoof_close(checker);
    return hash::to_hex_lower(hash::blake3_256(said));
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--look-alike-tables") {
        std::cout << lookAlikeTables() << "\n";
        return 0;
    }
    // The control for the runs with ICU_DATA: ICU itself takes the table without entries from the folder.
    if (argc == 3 && std::string_view(argv[1]) == "--planted-table-counts") {
        u_setDataDirectory(argv[2]);
        UErrorCode status = U_ZERO_ERROR;
        USpoofChecker* const checker = uspoof_open(&status);
        const bool alike = uspoof_areConfusable(checker, u"Logos", -1, u"L\u043eg\u043es", -1, &status) != 0;
        uspoof_close(checker);
        std::cout << (U_SUCCESS(status) && !alike ? "PLANTED_TABLE_COUNTS" : "the planted table has no effect") << "\n";
        return U_SUCCESS(status) && !alike ? 0 : 1;
    }
    testSemverAndRowState();
    testBlake3Vectors();
    testAvailabilityAndRepositoryLabels();
    testNothingForThisSystem();
    testTrustSlhDsaContinuityAndIcuSpoof();
    testPackageTrustAndConsentSeparation();
    testApprovalAndProgressAndFilterAndListSource();
    testCatalogReads();
    testRequests();
    testRouteRequests();
    testIntentPollSchedule();
    testTypedDecoding();
    testQ5ViewAppDetectionAndMeta();

    if (g_failures != 0) {
        std::cerr << "INSTALLER_CORE_TESTS_FAILED: " << g_failures << " assertion(s)\n";
        return 1;
    }
    std::cout << "INSTALLER_CORE_TESTS_OK\n";
    return 0;
}
