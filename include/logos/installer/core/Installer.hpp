// logos/installer/core/Installer.hpp — Qt-free C++20 Logos Core package catalog over
// `logos_package_manager` and `lcn.storage_fetch` reads, and install requests through `intents_module`.
#pragma once

#include <logos/installer/core/Approval.hpp>
#include <logos/installer/core/InstallProgress.hpp>
#include <logos/installer/core/PackageFilter.hpp>
#include <logos/installer/core/PackageRows.hpp>
#include <logos/installer/core/PackageTrust.hpp>
#include <logos/installer/core/RepositoryLabels.hpp>
#include <logos/installer/core/Trust.hpp>
#include <logos/sdk/cbor.hpp>
#include <logos/sdk/consumer.hpp>
#include <logos/sdk/expected.hpp>
#include <logos/sdk/failure.hpp>
#include <logos/view/cbor_list_source.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer {

// Canonical LGX v1 package source (`logos.package_manager.package_source`).
struct PackageSourceSpec {
    std::string kind = "lgx";             // "lgx" or "nix"
    std::string storage;                  // "https", "logos-storage", "local"
    std::vector<std::uint8_t> object;     // URL bytes, CID bytes, or local store locator
    std::string flake_ref;                // when kind == "nix"
    std::string attr;
};

struct CatalogEntryRecord {
    std::string package;
    std::string version;
    PackageSourceSpec source;
};

struct InspectResultRecord {
    std::string package;
    std::string version;
    std::string signing_profile;
    std::vector<std::uint8_t> signer_kid;
    std::vector<std::uint8_t> signer_public_key;  // 48 bytes
    std::string manifest_digest;
    std::vector<std::string> offered_variants;
    std::vector<DependencyEntry> dependencies;
    std::vector<ModuleDeclarationInfo> modules;
    std::vector<PackageArtifactInfo> artifacts;
    std::optional<BasecampAppMeta> app_meta;
};

// Untrusted UI discovery index (`lcn.ui_catalog_metadata.v1`, [AD-4], [BC-C9]).
struct UiCatalogMetadataEntry {
    std::string package;
    std::string version;
    std::string display_name;
    std::string description;
    std::string category;
    std::string package_type;    // "app" or "module"
    std::string icon_url;
    std::string main_qml;
    std::string repository_url;
    std::string repository_name;
    std::uint64_t size_bytes = 0;
    std::string release_date;
    std::string claimed_signer_name;
    std::string claimed_signer_url;
    std::vector<std::string> offered_variants;
    std::optional<PackageSourceSpec> standalone_source;  // explicit immutable source per [BC-C9]
};

struct UiCatalogMetadata {
    std::string format = "lcn.ui_catalog_metadata.v1";
    std::uint64_t sequence = 0;
    std::vector<RepositoryInfo> repositories;
    std::vector<UiCatalogMetadataEntry> entries;
};

std::optional<UiCatalogMetadata> parseUiCatalogMetadataCbor(std::span<const std::uint8_t> cbor_bytes,
                                                            std::string* error_out = nullptr);
std::vector<std::uint8_t> encodeUiCatalogMetadataCbor(const UiCatalogMetadata& meta);

// ── Reads: `logos_package_manager` (spec App A) ─────────────────────────────
// The reads a Basecamp backend makes. It never writes the store: an install, upgrade or removal is a
// request to the person, through `intents_module` (`IIntentsClient`), that the shell carries out.
class IPackageManagerClient {
public:
    virtual ~IPackageManagerClient() = default;

    virtual logos::sdk::Result<std::vector<CatalogEntryRecord>> listPackages(
        std::string_view package_filter = {}) = 0;
    virtual logos::sdk::Result<std::vector<InstalledPackageInput>> listInstalledPackages(
        std::string_view package_filter = {}) = 0;
    virtual logos::sdk::Result<InspectResultRecord> inspectPackage(
        std::string_view package,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source = std::nullopt) = 0;

    // `watch_installed_packages` + `installed_packages_changed_event` [SPEC PKG l.1760-1761]: the event
    // comes only through the watch's own call. `on_changed` runs, off the SDK's threads, after each event
    // and after each new watch that replaces one that ended; the caller queries again. A watch whose
    // events the Runtime ends is one that ended. A watch that could not start is retried later;
    // `stopWatching` ends it.
    virtual logos::sdk::Result<void> watchInstalledPackages(std::function<void()> on_changed) = 0;
    virtual void stopWatching() noexcept = 0;
};

// ── Reads: `lcn.storage_fetch` (`https_fetch_module`, `storage_module`, `lcn_local_store`) ────────
// A provider's answer: the size or bytes, or the failure exactly as the provider gave it.
struct FetchFailure {
    std::string code;    // "invalid-length" / "invalid-locator" / "not-ready" / "unavailable" / "out-of-range"
    std::string detail;
};

struct StatAnswer {
    std::uint64_t size = 0;
    std::optional<FetchFailure> failure;
};

struct ReadAnswer {
    std::vector<std::uint8_t> data;
    std::optional<FetchFailure> failure;
};

class IStorageFetchClient {
public:
    virtual ~IStorageFetchClient() = default;

    virtual logos::sdk::Result<StatAnswer> statObject(std::span<const std::uint8_t> locator) = 0;
    virtual logos::sdk::Result<ReadAnswer> readObject(
        std::span<const std::uint8_t> locator, std::uint64_t offset, std::uint32_t length) = 0;
};

// ── Requests: `intents_module` ──────────────────────────────────────────────
// A request answers at once with a handle and a receipt; the person decides later. The requester
// asks about it until it is settled, and pulls the outcome with the receipt (intents_module
// docs/design.md, "Results are pulled with a receipt"); see `Events` below.
struct IntentTicket {
    std::string handle;
    std::string receipt;
    bool resolved = false;
};

struct IntentOutcomeRecord {
    bool resolved = false;
    bool approved = false;
    std::string resolution;  // "approved" / "denied" / "cancelled" / "failed" / "expired", or "unknown":
                             // intents_module no longer knows the request, so what was done is not known
    std::string responder;
    std::vector<std::uint8_t> result_cbor;
    std::string error_code;
    std::string error_message;
};

// An `lgx` source given by address (`intents.package_source`): never a file on this machine.
struct LgxAddress {
    std::string storage;
    std::vector<std::uint8_t> object;
};

// The requester's words. `signer_kid`, `requested_permissions` and `summary` are what the catalog and the
// inspection claim; the shell verifies the package itself before it installs anything.
struct InstallRequestFields {
    std::string package_name;
    std::string version;
    std::string signer_kid;
    std::vector<std::string> requested_permissions;
    std::string summary;
    std::optional<LgxAddress> source;
};

struct UpgradeRequestFields {
    std::string package_name;
    std::string from_version;
    std::string to_version;
    std::string signer_kid;
    std::vector<std::string> added_permissions;
    std::string summary;
    std::optional<LgxAddress> source;
};

struct UninstallRequestFields {
    std::string package_name;
    std::string version;
    std::string summary;
};

class IIntentsClient {
public:
    virtual ~IIntentsClient() = default;

    virtual logos::sdk::Result<IntentTicket> confirmInstall(const InstallRequestFields& fields) = 0;
    virtual logos::sdk::Result<IntentTicket> confirmUpgrade(const UpgradeRequestFields& fields) = 0;
    virtual logos::sdk::Result<IntentTicket> confirmUninstall(const UninstallRequestFields& fields) = 0;
    virtual logos::sdk::Result<IntentTicket> invokeIntent(
        std::string_view intent,
        std::span<const std::uint8_t> params_cbor = {},
        std::string_view target_provider = {}) = 0;
    virtual logos::sdk::Result<IntentOutcomeRecord> getIntentResult(std::string_view handle,
                                                                   std::string_view receipt) = 0;
    virtual logos::sdk::Result<bool> cancelIntent(std::string_view handle, std::string_view receipt) = 0;

    // `on_check(handle)` runs, off the SDK's threads, when a request this client raised and that is not
    // settled is due to be asked about (`getIntentResult`): 1 s after it was raised, 2 s later, then
    // every 4 s, until `get_intent_result` answers that it is settled or that the handle is unknown. A
    // request whose last check has not returned is not due again until it has. Not
    // `intent_resolved_event`: a broadcast no rule lets a backend receive (basecamp-fixes, 2026-12-10).
    struct Events {
        std::function<void(const std::string& handle)> on_check;
    };
    virtual void setEvents(Events events) = 0;
};

// Catalog aggregator merging `logos_package_manager` installed & catalog entries with
// optional untrusted `lcn.ui_catalog_metadata.v1` discovery metadata ([BC-C9]).
class CatalogClient {
public:
    CatalogClient() = default;

    void setValidVariants(std::vector<std::string> variants) { valid_variants_ = std::move(variants); }
    const std::vector<std::string>& validVariants() const noexcept { return valid_variants_; }

    void setTrustDocument(trust::TrustDocument doc, bool loaded = true) {
        trust_doc_ = std::move(doc);
        trust_loaded_ = loaded;
    }
    const trust::TrustDocument& trustDocument() const noexcept { return trust_doc_; }
    bool trustLoaded() const noexcept { return trust_loaded_; }

    // Fetches installed + available packages from `pm` and the UI catalog metadata from
    // `storage_fetch` at `ui_catalog_locator`, rebuilding merged `rows()`. The locator is the one the
    // backend's protected configuration names: nothing a view or the catalog says replaces it, and no
    // other locator is tried. A failed read is never retried here; `lastCatalogRead()` says why.
    logos::sdk::Result<void> refresh(IPackageManagerClient& pm,
                                     IStorageFetchClient* storage_fetch = nullptr,
                                     std::span<const std::uint8_t> ui_catalog_locator = {});

    // How the last `refresh` read the UI catalog metadata.
    struct CatalogRead {
        enum class State : std::uint8_t {
            NotConfigured = 0,  // no locator configured (or no fetch client): no metadata, nothing fetched
            Ok = 1,
            NotReady = 2,       // the provider answered `not-ready`: "catalog not available yet", try later
            Failed = 3,         // any other failure, as the provider (or the route) gave it
        };
        State state = State::NotConfigured;
        std::string code;
        std::string detail;
    };
    const CatalogRead& lastCatalogRead() const noexcept { return catalog_read_; }

    // Pure in-memory rebuild (also used by unit tests and incremental updates).
    void rebuildRows(const std::vector<CatalogEntryRecord>& catalog_entries,
                     const std::vector<InstalledPackageInput>& installed_packages,
                     const std::optional<UiCatalogMetadata>& ui_meta = std::nullopt);

    const std::vector<PackageRowData>& rows() const noexcept { return rows_; }
    std::vector<PackageRowData>& mutableRows() noexcept { return rows_; }
    const std::map<std::string, InstalledPackageInput>& installedByName() const noexcept {
        return installed_by_name_;
    }
    const std::vector<RepositoryInfo>& repositories() const noexcept { return repositories_; }

    // Finds a row by package name and optional repository URL.
    const PackageRowData* findRow(std::string_view name, std::string_view repository_url = {}) const;
    PackageRowData* findMutableRow(std::string_view name, std::string_view repository_url = {});

    // What came of looking into a version. A catalog entry names no variants, so only the Package Manager's own refusal
    // tells that a version has nothing for this system: its row then says NotAvailableReason::PlatformMismatch. A look
    // that went well (no failure) takes that back; any other failure says nothing about it. `rebuildRows` keeps it as long as the
    // catalog names the same source for the version; `forgetInspections` is for a person who asks to look again.
    void noteInspection(std::string_view name, std::string_view version,
                        const std::optional<logos::sdk::Failure>& refused);
    void forgetInspections() { nothing_here_.clear(); }

    // Overlay `InstallProgress` state onto rows (stage, bytes, error, status).
    void applyProgress(const InstallProgress& progress);

private:
    std::vector<std::string> valid_variants_;
    trust::TrustDocument trust_doc_;
    bool trust_loaded_ = false;
    std::vector<PackageRowData> rows_;
    std::map<std::string, InstalledPackageInput> installed_by_name_;
    std::vector<RepositoryInfo> repositories_;
    std::set<std::vector<std::string>> nothing_here_;  // name, version, and the source: storage binding, object
    CatalogRead catalog_read_;
};

// ── Requests: what a backend asks the person ────────────────────────────────
// A backend never installs, upgrades or removes: it raises the matching `confirm_*` with the names the
// shell needs, answers its view with the handle, and follows the request to its outcome. Progress is
// the shell's. With no intents client a request fails: consent never fails open.
struct PendingRequest {
    enum class Kind : std::uint8_t { Install = 0, Upgrade = 1, Uninstall = 2, Intent = 3 };
    Kind kind = Kind::Install;
    std::string handle;
    std::string package_name;  // empty for an `invoke_intent` request
    std::string version;       // the version asked for (the target of an upgrade)
};

struct SettledRequest {
    PendingRequest request;
    IntentOutcomeRecord outcome;
};

class PackageRequester {
public:
    PackageRequester(IPackageManagerClient* pm, IIntentsClient* intents, const trust::TrustDocument* trust_doc = nullptr)
        : pm_(pm), intents_(intents), trust_doc_(trust_doc) {}

    void setTrustDocument(const trust::TrustDocument* doc) noexcept { trust_doc_ = doc; }

    // Inspects a package (a read) and builds its `[BC-C5]` ConsentPresentation. A source is refused as a
    // request's is (`addressRefusal`), before anything is read.
    logos::sdk::Result<ConsentPresentation> verifyPackage(
        std::string_view package_name,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source = std::nullopt,
        std::string_view from_version = {});

    // `confirm_install`: inspects the package, refuses one the trust policy blocks, and asks. A
    // source is an `lgx` address only (`kind: "lgx"`, never `storage: "local"` or a `file:` URL).
    // Answers the handle; the receipt stays here.
    logos::sdk::Result<PendingRequest> requestInstall(std::string_view package_name,
                                                      std::string_view version,
                                                      const std::optional<PackageSourceSpec>& source = std::nullopt);

    // `confirm_upgrade` (never `update_package`). Built and tested; the views offer no upgrade until the
    // core supports it.
    logos::sdk::Result<PendingRequest> requestUpgrade(std::string_view package_name,
                                                      std::string_view from_version,
                                                      std::string_view to_version,
                                                      const std::optional<PackageSourceSpec>& source = std::nullopt);

    // `confirm_uninstall`.
    logos::sdk::Result<PendingRequest> requestUninstall(std::string_view package_name, std::string_view version);

    // `invoke_intent` (App Manager's `basecamp.apps.launch`).
    logos::sdk::Result<PendingRequest> requestIntent(std::string_view intent,
                                                     std::span<const std::uint8_t> params_cbor = {},
                                                     std::string_view target_provider = {});

    // Pulls the outcome of a request this requester raised, once it settled (`get_intent_result` with
    // the receipt). Answers nothing for another module's handle, while it is still pending, or when the call
    // got no answer (it is asked about again). Of the failure answers, only `unknown-handle` settles it, as
    // "unknown" (Fable F2): the intents client stops asking on the same answer. Any other failure says
    // nothing of the outcome; the request stays held and is asked about again.
    std::optional<SettledRequest> settle(std::string_view handle);
    // Pulls every pending request's outcome.
    std::vector<SettledRequest> settleAll();

    // `cancel_intent` for a request this requester raised. It settles nothing: an accepted cancel brings
    // the next check forward, and `settle` reads the "cancelled" outcome.
    logos::sdk::Result<bool> cancel(std::string_view handle);

    std::vector<PendingRequest> pending() const;
    std::optional<PendingRequest> pendingFor(std::string_view package_name) const;

private:
    logos::sdk::Result<PendingRequest> remember(PendingRequest req, logos::sdk::Result<IntentTicket> ticket);

    IPackageManagerClient* pm_ = nullptr;
    IIntentsClient* intents_ = nullptr;
    const trust::TrustDocument* trust_doc_ = nullptr;
    struct Held {
        PendingRequest request;
        std::string receipt;
    };
    mutable std::mutex mu_;
    std::map<std::string, Held> held_;  // by handle
};

// Why an address is not a source a backend may request or inspect: empty when it is one. Refuses a source
// that is not `lgx`, half an address, the binding named `local` (managed mode's name; the shell's guard is
// the one that counts), a `file:` URL and a Nix store path.
std::string addressRefusal(const PackageSourceSpec& source);

}  // namespace logos::installer
