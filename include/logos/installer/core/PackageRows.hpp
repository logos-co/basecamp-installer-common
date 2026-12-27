// logos/installer/core/PackageRows.hpp — Qt-free C++20 package row representation,
// `basecamp-app-meta` CBOR parsing, and LGX v1 installed/catalog merging.
#pragma once

#include <logos/installer/core/Availability.hpp>
#include <logos/installer/core/Types.hpp>
#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer {

inline constexpr std::string_view kBasecampAppMetaArtifactId = "basecamp-app-meta";
inline constexpr std::string_view kBasecampAppMetaSchema = "lcn.basecamp_app_meta.v1";
inline constexpr std::string_view kQ5ViewMetaSchema = "qt-host.presentation.1";
inline constexpr std::size_t kMaxQ5ViewCborBytes = 4096u;

struct DependencyEntry {
    std::string name;
    std::string version_requirement;  // e.g. "=1.0.0" or "^1.0.0"
    std::string signer_kid;
    bool optional = false;
};

struct PackageArtifactInfo {
    std::string id;
    std::string kind;        // "module-binary" / "resource" / "schema" / "data"
    std::string local_path;  // verified 0400 path on disk (when installed)
    std::string path;        // archive relative path
    std::string blake3_hex;  // 64-hex BLAKE3-256
};

struct RequestedPermissionInfo {
    std::string permission;  // e.g. "fs-read", "net-outbound", "host-ambient"
    std::vector<std::uint8_t> constraints_cbor;
    std::string constraints_summary;  // normalized fact summary (paths/ports/scope)
    std::string reason;               // UNTRUSTED publisher-supplied reason text
};

struct ProviderRequirementInfo {
    std::string contract_root_hex;  // 64-hex schema_root
    std::string cardinality;        // "single" / "all-runtime-visible"
};

struct ModuleDeclarationInfo {
    std::string module_name;
    std::string artifact_id;
    std::string primary_contract_root_hex;
    std::vector<ProviderRequirementInfo> requires_list;
    std::vector<RequestedPermissionInfo> requested_permissions;
};

// Host-Shell UI app metadata (`ui/basecamp-app.cbor`, `lcn.basecamp_app_meta.v1`).
// Presence of artifact `id == "basecamp-app-meta"` distinguishes UI apps from headless modules.
struct BasecampAppMeta {
    std::string schema = std::string(kBasecampAppMetaSchema);
    std::string display_name;
    std::string description;
    std::string category = "general";
    std::string main_qml = "Main.qml";
    std::string icon;
    std::string backend_module;
    std::vector<std::string> intent_actions;
    std::string min_basecamp_version = "2.0.0";
};

std::optional<BasecampAppMeta> parseBasecampAppMeta(std::span<const std::uint8_t> cbor_bytes,
                                                    std::string* error_out = nullptr);
std::vector<std::uint8_t> encodeBasecampAppMeta(const BasecampAppMeta& meta);
std::optional<BasecampAppMeta> parseQ5ViewMeta(std::span<const std::uint8_t> cbor_bytes,
                                               std::string* error_out = nullptr);

// Extracts the Q5 `<view_module>` name if `artifact` is a `kind == "resource"` entry pointing at
// `<view_module>/view.cbor` (strict two-segment `/` on `path`, or `\`->`/` normalized suffix on
// `local_path`) with a legal ASCII module identifier.
std::optional<std::string> q5ViewModuleFromArtifact(const PackageArtifactInfo& artifact);

// Returns true if `artifacts` declares a UI app package (either legacy `basecamp-app-meta` or a Q5
// `<view_module>/view.cbor` resource). When `modules` is non-empty, the Q5 `<view_module>` MUST also
// match a declared consumer-only module (`primary_contract_root_hex.empty()`).
bool isUiAppPackage(const std::vector<PackageArtifactInfo>& artifacts) noexcept;
bool isUiAppPackage(const std::vector<PackageArtifactInfo>& artifacts,
                    const std::vector<ModuleDeclarationInfo>& modules) noexcept;
const PackageArtifactInfo* findArtifactById(const std::vector<PackageArtifactInfo>& artifacts,
                                            std::string_view id) noexcept;

struct PackageVersionInfo {
    std::string version;
    std::string manifest_digest;  // 64-hex BLAKE3-256 manifest commitment / value_root
    std::uint64_t size_bytes = 0;
    std::string release_date;
    std::string source_kind = "lgx";     // "lgx" / "nix"
    std::string source_storage;          // "https" / "logos-storage" / "local"
    std::vector<std::uint8_t> source_object;
    std::vector<std::string> offered_variants;
    bool is_passive_qml_only = false;
    bool source_available = true;
    bool nothing_here = false;  // the Package Manager looked into it: no variant is for this system
    std::string required_source;
    std::string signer_profile;
    std::vector<std::uint8_t> signer_kid;
    std::vector<std::uint8_t> signer_public_key;  // 48 bytes
    std::string claimed_signer_name;
    std::string claimed_signer_url;
    std::vector<DependencyEntry> dependencies;
    std::vector<ModuleDeclarationInfo> modules;
};

struct CatalogPackageInput {
    std::string name;
    std::string module_name;
    std::string display_name;
    std::string description;
    std::string package_type = "module";  // "app" (UI app) or "module" (headless)
    std::string category = "General";
    std::string repository_url;
    std::string repository_name;
    std::string icon_url;
    std::string main_qml;
    std::vector<std::string> intent_actions;
    std::vector<PackageVersionInfo> versions;  // newest first
};

struct InstalledPackageInput {
    std::string name;
    std::string version;
    std::string variant;
    std::string manifest_digest;  // 64-hex BLAKE3-256 value_root
    std::string install_type = "user";   // "user" or "embedded"
    std::string source_kind = "lgx";
    std::string source_storage;
    std::vector<std::uint8_t> source_object;
    std::string signer_profile;
    std::vector<std::uint8_t> signer_kid;
    std::vector<std::uint8_t> signer_public_key;  // 48 bytes
    std::vector<ModuleDeclarationInfo> modules;
    std::vector<PackageArtifactInfo> artifacts;
    std::optional<BasecampAppMeta> app_meta;
};

struct PackageRowData {
    std::string name;
    std::string module_name;
    std::string display_name;
    std::string description;
    std::string package_type = "module";  // "app" or "module"
    std::string category = "General";
    std::string version;
    std::string installed_version;
    std::string manifest_digest;
    std::string installed_digest;
    std::string repository_url;
    std::string repository_name;
    std::string source_key = "local";
    std::string install_type;
    std::string icon_url;
    std::string main_qml;
    std::uint64_t size_bytes = 0;
    std::string release_date;

    InstallStatus install_status = InstallStatus::NotInstalled;
    InstallStage install_stage = InstallStage::None;
    RowAction row_action = RowAction::Install;
    NotAvailableReason not_available_reason = NotAvailableReason::Available;
    DownloadSource download_source = DownloadSource::NoSource;

    bool is_installed = false;
    bool is_local_only = false;
    bool variant_available = true;
    bool has_installable_version = true;
    bool can_uninstall = false;
    bool has_update = false;
    bool checked = false;

    std::uint32_t selected_version_index = 0;
    std::vector<PackageVersionInfo> available_versions;
    std::vector<DependencyEntry> dependencies;
    std::vector<ModuleDeclarationInfo> modules;
    std::vector<PackageArtifactInfo> artifacts;

    // Progress overlay fields
    std::uint64_t download_received = 0;
    std::uint64_t download_total = 0;
    std::string download_transport;
    bool download_fell_back = false;
    std::string error_message;

    // Trust summary fields
    std::string signer_kid;
    std::string signer_fingerprint;
    std::string trust_status = "unknown";
    std::string claimed_signer_name;
};

std::vector<std::string> renderDependencies(const std::vector<DependencyEntry>& deps);

std::string sourceKeyOf(std::string_view repository_url, std::string_view repository_name);

DownloadSource downloadSourceOf(std::string_view install_type, std::string_view storage_binding);

PackageRowData buildPackageRow(const CatalogPackageInput& catalog,
                               const std::map<std::string, InstalledPackageInput>& installed_by_name,
                               const std::vector<std::string>& valid_variants);

PackageRowData buildLocalPackageRow(const InstalledPackageInput& installed);

bool isInstalledRow(const PackageRowData& row) noexcept;
bool isUnavailableOnThisPlatform(const PackageRowData& row) noexcept;

void selectVersion(PackageRowData& row, std::uint32_t version_index);

logos::sdk::cbor::Value toCborValue(const PackageRowData& row);

}  // namespace logos::installer
