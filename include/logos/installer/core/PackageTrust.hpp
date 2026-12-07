// logos/installer/core/PackageTrust.hpp — Inspection of `requested_permissions`
// (`logos-core-nim.permission-profile.v2`), `requires`, and authenticated vs untrusted
// consent payload construction ([BC-C5], BCP §5.4 l.386).
#pragma once

#include <logos/installer/core/PackageRows.hpp>
#include <logos/installer/core/Trust.hpp>

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer {

// Decoded canonical permission-profile.v2 fact (authenticated from signed manifest.cbor).
struct DecodedPermissionFact {
    std::string permission_id;     // "fs-read", "fs-write", "net-outbound", "net-listen", "process-spawn", "resources", "host-ambient"
    std::string normalized_scope;  // normalized paths / ports / scope / limits
    bool is_elevated = false;      // true for host-ambient, process-spawn, fs-write, broad net
    std::string publisher_reason;  // UNTRUSTED publisher-supplied reason (passed through shown())
};

// Decoded provider contract requirement (`modules[*].requires`).
struct DecodedRequirementFact {
    std::string module_name;
    std::string contract_root_hex;
    std::string cardinality;
};

// Strictly separated consent structure per [BC-C5] / BCP l.386 so Basecamp's
// `OverlayDialogs.qml` never mixes authenticated Runtime/PM facts with publisher strings.
struct ConsentPresentation {
    // 1. Authenticated Runtime / Package Manager facts (cryptographically bound to SLH-DSA + BLAKE3):
    struct AuthenticatedFacts {
        std::string package_name;
        std::string version;
        std::string from_version;
        std::string signing_profile;
        std::string signer_kid;
        std::string signer_public_key_hex;
        std::string signer_fingerprint;
        std::string manifest_digest;
        std::string trust_status;
        std::string trusted_publisher_label;  // non-empty ONLY when key is in trust.cbor
        std::string impersonates;
        bool blocked = false;
        std::vector<DecodedPermissionFact> permissions;
        std::vector<DecodedRequirementFact> requirements;
    } authenticated;

    // 2. Untrusted publisher-supplied display strings (sanitized via shown(), visually separated):
    struct UntrustedClaims {
        std::string claimed_signer_name;
        std::string claimed_signer_url;
        std::string claimed_display_name;
        std::string claimed_description;
        std::map<std::string, std::string> permission_reasons;  // permission_id -> sanitized reason
    } untrusted_claims;
};

// Decodes a single `requested_permission` (`permission-profile.v2`) from manifest.cbor.
DecodedPermissionFact decodeRequestedPermission(const RequestedPermissionInfo& req);

// Extracts all permission-profile.v2 facts across every module in a package.
std::vector<DecodedPermissionFact> extractPackagePermissions(
    const std::vector<ModuleDeclarationInfo>& modules);

// Extracts all `requires` contract dependencies across every module in a package.
std::vector<DecodedRequirementFact> extractPackageRequirements(
    const std::vector<ModuleDeclarationInfo>& modules);

// Builds a strict `[BC-C5]` consent presentation separating authenticated facts from
// untrusted publisher claims.
ConsentPresentation buildConsentPresentation(
    const trust::Package& pkg,
    const std::vector<ModuleDeclarationInfo>& modules,
    const trust::TrustDocument& trust_doc,
    std::string_view from_version = {},
    std::string_view claimed_display_name = {},
    std::string_view claimed_description = {},
    const trust::LogosKeys& logos = trust::defaultLogosKeys());

// Evaluates trust verdicts for every package brought by an install/upgrade plan.
std::map<std::string, trust::PackageVerdict> evaluateBroughtTrust(
    const std::vector<PackageRowData>& catalog_rows,
    const std::map<std::string, InstalledPackageInput>& installed_by_name,
    const std::vector<std::string>& brought_names,
    const trust::TrustDocument& trust_doc,
    bool trust_loaded,
    std::string_view about,
    const trust::LogosKeys& logos = trust::defaultLogosKeys());

}  // namespace logos::installer
