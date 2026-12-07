// logos/installer/core/Approval.hpp — Holding installs/upgrades to Basecamp-approved plans
// using SLH-DSA-SHA2-192s signer keys and BLAKE3-256 digests (Qt-free C++20).
#pragma once

#include <logos/installer/core/PackageRows.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer {

enum class ApprovalSource : std::uint8_t {
    File,
    Catalog,
    Refused,
    Unapproved,
};

struct ApprovalPlanRow {
    std::string name;
    std::string version;
    std::string manifest_digest;      // 64-hex BLAKE3-256 value_root
    std::string repository_url;
    std::string signer_public_key_hex;  // 96-hex (48-byte SLH-DSA-SHA2-192s) or empty if unsigned
    std::string archive_blake3_hex;     // optional 64-hex BLAKE3-256 of .lgx archive
    bool optional = false;
};

struct ApprovedFile {
    std::string manifest_digest;
    std::string signer_public_key_hex;
    std::string archive_blake3_hex;
};

struct ApprovalPayload {
    bool approved = false;
    std::string change_id;
    std::string refusal_reason;
    std::vector<ApprovalPlanRow> plan;
    std::optional<ApprovedFile> file;
};

struct VerifiedInspection {
    bool valid = false;
    std::string error;
    std::string name;
    std::string version;
    std::string manifest_digest;
    bool is_signed = false;
    bool signature_valid = false;
    std::string signer_public_key_hex;
};

ApprovalSource sourceOf(const ApprovalPayload& approval, bool file_waiting) noexcept;

std::string refusal(const ApprovalPayload& approval, bool file_waiting, std::string_view name);

std::string malformedPlan(const std::vector<ApprovalPlanRow>& plan, std::string_view name);

// Filters out plan rows already installed at the exact approved version + BLAKE3 digest,
// keeping `keep` (the explicitly upgraded/reinstalled package).
std::vector<ApprovalPlanRow> stillToInstall(
    const std::vector<ApprovalPlanRow>& plan,
    const std::map<std::string, InstalledPackageInput>& installed,
    std::string_view keep);

std::string signerChanged(const VerifiedInspection& verified,
                          const std::vector<ApprovalPlanRow>& plan,
                          const ApprovalPlanRow& row);

std::string releaseChanged(const VerifiedInspection& inspected, const ApprovalPlanRow& row);

std::string digestChanged(std::string_view archive_blake3_hex,
                          const std::vector<ApprovalPlanRow>& plan,
                          const ApprovalPlanRow& row);

std::string fileChanged(const VerifiedInspection& inspected,
                        const ApprovedFile& approved_file,
                        std::string_view name,
                        std::string_view version,
                        std::string_view archive_blake3_hex);

// Computes lowercase hex BLAKE3-256 of the file at `path`, or empty string on error.
std::string blake3OfFile(const std::string& path);

std::string notOnDisk(const std::map<std::string, InstalledPackageInput>& installed,
                      std::string_view name,
                      std::string_view version,
                      std::string_view manifest_digest);

// 0 upgrade, 1 downgrade, 2 reinstall same version.
int upgradeMode(std::string_view version, std::string_view installed_version);

}  // namespace logos::installer
