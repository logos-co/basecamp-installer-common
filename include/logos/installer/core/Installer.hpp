// logos/installer/core/Installer.hpp — Qt-free C++20 Logos Core package catalog & installer
// orchestration over `logos_package_manager`, `lcn.storage_fetch`, and `intents_module`.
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
#include <optional>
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

// Abstract client for `logos_package_manager` (`spec/mirrors/PKG/app-a.contract.cddl`).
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
    virtual logos::sdk::Result<InstalledPackageInput> installPackage(
        std::string_view package,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source,
        std::string_view progress_key) = 0;
    virtual logos::sdk::Result<InstalledPackageInput> updatePackage(
        std::string_view package,
        std::string_view current_version,
        std::string_view target_version,
        const std::optional<PackageSourceSpec>& source,
        std::string_view progress_key) = 0;
    virtual logos::sdk::Result<void> removePackage(
        std::string_view package,
        std::string_view version,
        std::string_view progress_key) = 0;
};

// Abstract client for `lcn.storage_fetch` (`https_fetch_module`, `storage_module`, `lcn_local_store`).
class IStorageFetchClient {
public:
    virtual ~IStorageFetchClient() = default;

    virtual logos::sdk::Result<std::string> fetchReadiness() = 0;
    virtual logos::sdk::Result<std::uint64_t> statObject(std::span<const std::uint8_t> locator) = 0;
    virtual logos::sdk::Result<std::vector<std::uint8_t>> readObject(
        std::span<const std::uint8_t> locator, std::uint64_t offset, std::uint32_t length) = 0;
};

// Abstract client for `intents_module` (`contracts/intents_module.cddl`).
struct IntentConsentResult {
    bool approved = false;
    std::string resolution;   // "approved", "denied", "cancelled", "failed", "expired"
    std::string handle;
    std::string receipt;
    std::string error_message;
};

class IIntentsClient {
public:
    virtual ~IIntentsClient() = default;

    virtual logos::sdk::Result<IntentConsentResult> confirmInstall(
        std::string_view package_name,
        std::string_view version,
        std::string_view signer_kid,
        const std::vector<std::string>& requested_permissions,
        std::string_view summary) = 0;

    virtual logos::sdk::Result<IntentConsentResult> confirmUpgrade(
        std::string_view package_name,
        std::string_view from_version,
        std::string_view to_version,
        std::string_view signer_kid,
        const std::vector<std::string>& added_permissions,
        std::string_view summary) = 0;

    virtual logos::sdk::Result<IntentConsentResult> confirmUninstall(
        std::string_view package_name,
        std::string_view version,
        std::string_view summary) = 0;

    virtual logos::sdk::Result<IntentConsentResult> invokeIntent(
        std::string_view intent,
        std::span<const std::uint8_t> params_cbor = {},
        std::string_view target_provider = {}) = 0;
};

// Concrete `logos::sdk::Route` adapters (Qt-free C++20, using `logos::sdk::cbor` + `Route::call_raw`).
#if defined(__GNUC__) || defined(__clang__)
#define LOGOS_INSTALLER_HIDDEN __attribute__((visibility("hidden")))
#else
#define LOGOS_INSTALLER_HIDDEN
#endif

class LOGOS_INSTALLER_HIDDEN RoutePackageManagerClient final : public IPackageManagerClient {
public:
    explicit RoutePackageManagerClient(logos::sdk::Route* route, std::uint64_t timeout_ms = 30000)
        : route_(route), timeout_ms_(timeout_ms) {}

    void setRoute(logos::sdk::Route* route) noexcept { route_ = route; }

    logos::sdk::Result<std::vector<CatalogEntryRecord>> listPackages(
        std::string_view package_filter = {}) override;
    logos::sdk::Result<std::vector<InstalledPackageInput>> listInstalledPackages(
        std::string_view package_filter = {}) override;
    logos::sdk::Result<InspectResultRecord> inspectPackage(
        std::string_view package,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source = std::nullopt) override;
    logos::sdk::Result<InstalledPackageInput> installPackage(
        std::string_view package,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source,
        std::string_view progress_key) override;
    logos::sdk::Result<InstalledPackageInput> updatePackage(
        std::string_view package,
        std::string_view current_version,
        std::string_view target_version,
        const std::optional<PackageSourceSpec>& source,
        std::string_view progress_key) override;
    logos::sdk::Result<void> removePackage(
        std::string_view package,
        std::string_view version,
        std::string_view progress_key) override;

private:
    logos::sdk::Route* route_ = nullptr;
    std::uint64_t timeout_ms_ = 30000;
};

class LOGOS_INSTALLER_HIDDEN RouteStorageFetchClient final : public IStorageFetchClient {
public:
    explicit RouteStorageFetchClient(logos::sdk::Route* route, std::uint64_t timeout_ms = 30000)
        : route_(route), timeout_ms_(timeout_ms) {}

    void setRoute(logos::sdk::Route* route) noexcept { route_ = route; }

    logos::sdk::Result<std::string> fetchReadiness() override;
    logos::sdk::Result<std::uint64_t> statObject(std::span<const std::uint8_t> locator) override;
    logos::sdk::Result<std::vector<std::uint8_t>> readObject(
        std::span<const std::uint8_t> locator, std::uint64_t offset, std::uint32_t length) override;

private:
    logos::sdk::Route* route_ = nullptr;
    std::uint64_t timeout_ms_ = 30000;
};

class LOGOS_INSTALLER_HIDDEN RouteIntentsClient final : public IIntentsClient {
public:
    explicit RouteIntentsClient(logos::sdk::Route* route, std::uint64_t timeout_ms = 30000)
        : route_(route), timeout_ms_(timeout_ms) {}

    void setRoute(logos::sdk::Route* route) noexcept { route_ = route; }

    logos::sdk::Result<IntentConsentResult> confirmInstall(
        std::string_view package_name,
        std::string_view version,
        std::string_view signer_kid,
        const std::vector<std::string>& requested_permissions,
        std::string_view summary) override;
    logos::sdk::Result<IntentConsentResult> confirmUpgrade(
        std::string_view package_name,
        std::string_view from_version,
        std::string_view to_version,
        std::string_view signer_kid,
        const std::vector<std::string>& added_permissions,
        std::string_view summary) override;
    logos::sdk::Result<IntentConsentResult> confirmUninstall(
        std::string_view package_name,
        std::string_view version,
        std::string_view summary) override;
    logos::sdk::Result<IntentConsentResult> invokeIntent(
        std::string_view intent,
        std::span<const std::uint8_t> params_cbor = {},
        std::string_view target_provider = {}) override;

private:
    logos::sdk::Route* route_ = nullptr;
    std::uint64_t timeout_ms_ = 30000;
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

    // Fetches installed + available packages from `pm` and optional UI catalog metadata from
    // `storage_fetch` (if `ui_catalog_locator` is non-empty), rebuilding merged `rows()`.
    logos::sdk::Result<void> refresh(IPackageManagerClient& pm,
                                     IStorageFetchClient* storage_fetch = nullptr,
                                     std::span<const std::uint8_t> ui_catalog_locator = {});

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

    // Overlay `InstallProgress` state onto rows (stage, bytes, error, status).
    void applyProgress(const InstallProgress& progress);

private:
    std::vector<std::string> valid_variants_;
    trust::TrustDocument trust_doc_;
    bool trust_loaded_ = false;
    std::vector<PackageRowData> rows_;
    std::map<std::string, InstalledPackageInput> installed_by_name_;
    std::vector<RepositoryInfo> repositories_;
};

// High-level Qt-free installer coordinator driving consent (`intents_module`) +
// package operations (`logos_package_manager`) + `InstallProgress` updates.
enum class InstallOutcome : std::uint32_t {
    Done      = 0,
    Cancelled = 1,
    Failed    = 2,
};

struct OperationOutcome {
    std::string package_name;
    InstallOutcome outcome = InstallOutcome::Done;
    std::string error;
    std::optional<InstalledPackageInput> installed;
    std::optional<ConsentPresentation> consent;
};

class Installer {
public:
    Installer(IPackageManagerClient& pm,
              IIntentsClient* intents,
              InstallProgress& progress,
              const trust::TrustDocument* trust_doc = nullptr)
        : pm_(pm), intents_(intents), progress_(progress), trust_doc_(trust_doc) {}

    void setTrustDocument(const trust::TrustDocument* doc) noexcept { trust_doc_ = doc; }

    // Inspects & verifies a package, building strict `[BC-C5]` ConsentPresentation.
    logos::sdk::Result<ConsentPresentation> verifyPackage(
        std::string_view package_name,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source = std::nullopt,
        std::string_view from_version = {});

    // Inspect -> confirm_install via intents_module -> install_package via logos_package_manager.
    OperationOutcome installPackage(
        std::string_view package_name,
        std::string_view version,
        std::string_view repository_url = {},
        const std::optional<PackageSourceSpec>& explicit_source = std::nullopt,
        bool skip_consent = false);

    // Inspect -> confirm_upgrade via intents_module -> update_package via logos_package_manager.
    OperationOutcome updatePackage(
        std::string_view package_name,
        std::string_view current_version,
        std::string_view target_version,
        std::string_view repository_url = {},
        const std::optional<PackageSourceSpec>& explicit_source = std::nullopt,
        bool skip_consent = false);

    // confirm_uninstall via intents_module -> remove_package via logos_package_manager.
    OperationOutcome uninstallPackage(
        std::string_view package_name,
        std::string_view installed_version,
        bool skip_consent = false);

    // Forwards `logos_package_manager.operation_progress_event` fields into `InstallProgress`.
    void handleOperationProgress(std::string_view progress_key,
                                 std::string_view phase,
                                 std::uint64_t bytes_completed,
                                 std::uint64_t bytes_total);

private:
    std::string nextProgressKey(std::string_view package_name);

    IPackageManagerClient& pm_;
    IIntentsClient* intents_ = nullptr;
    InstallProgress& progress_;
    const trust::TrustDocument* trust_doc_ = nullptr;
    std::uint64_t seq_ = 0;
    std::map<std::string, std::string> key_to_package_;
};

}  // namespace logos::installer
