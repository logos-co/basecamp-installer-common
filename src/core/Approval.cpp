#include <logos/installer/core/Approval.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/RowState.hpp>

namespace logos::installer {

namespace {

const ApprovalPlanRow* findPlanRow(const std::vector<ApprovalPlanRow>& plan,
                                   const ApprovalPlanRow& target) {
    for (const auto& r : plan) {
        if (r.name == target.name && r.version == target.version
            && r.manifest_digest == target.manifest_digest) {
            return &r;
        }
    }
    return nullptr;
}

}  // namespace

ApprovalSource sourceOf(const ApprovalPayload& approval, bool file_waiting) noexcept {
    if (!approval.refusal_reason.empty()) return ApprovalSource::Refused;
    if (!approval.approved) return ApprovalSource::Unapproved;
    if (approval.file.has_value()) {
        return file_waiting ? ApprovalSource::File : ApprovalSource::Refused;
    }
    if (!approval.plan.empty()) return ApprovalSource::Catalog;
    return ApprovalSource::Unapproved;
}

std::string refusal(const ApprovalPayload& approval, bool file_waiting, std::string_view name) {
    if (!approval.refusal_reason.empty()) return approval.refusal_reason;
    if (!approval.approved) return "Install was not approved";
    if (approval.file.has_value()) {
        if (!file_waiting) return "Approved file is no longer staged";
        if (approval.file->archive_blake3_hex.empty()) return "Approved file missing BLAKE3 digest";
        return {};
    }
    if (approval.plan.empty()) return "Approval contained neither a plan nor a file";
    return malformedPlan(approval.plan, name);
}

std::string malformedPlan(const std::vector<ApprovalPlanRow>& plan, std::string_view name) {
    if (plan.empty()) return "Approval plan is empty";
    bool contains_target = false;
    for (const auto& r : plan) {
        if (r.name.empty() || r.version.empty() || r.manifest_digest.empty() || r.repository_url.empty()) {
            return "Approval plan row is missing required package identity or digest fields";
        }
        if (r.name == name) contains_target = true;
    }
    if (!name.empty() && !contains_target) {
        return "Approval plan does not include requested package " + std::string(name);
    }
    return {};
}

std::vector<ApprovalPlanRow> stillToInstall(
    const std::vector<ApprovalPlanRow>& plan,
    const std::map<std::string, InstalledPackageInput>& installed,
    std::string_view keep) {
    std::vector<ApprovalPlanRow> out;
    for (const auto& row : plan) {
        if (row.name == keep) {
            out.push_back(row);
            continue;
        }
        auto it = installed.find(row.name);
        if (it != installed.end() && it->second.version == row.version
            && it->second.manifest_digest == row.manifest_digest) {
            continue;
        }
        out.push_back(row);
    }
    return out;
}

std::string signerChanged(const VerifiedInspection& verified,
                          const std::vector<ApprovalPlanRow>& plan,
                          const ApprovalPlanRow& row) {
    if (!verified.error.empty()) return "Signature check failed: " + verified.error;
    if (!verified.valid) return "Package integrity verification failed";
    if (verified.is_signed && !verified.signature_valid) {
        return "SLH-DSA-SHA2-192s signature verification failed";
    }
    const ApprovalPlanRow* approved = findPlanRow(plan, row);
    if (!approved) return "Package is not in the approved install plan";
    if (approved->signer_public_key_hex.empty()) {
        if (verified.is_signed) return "Package was approved unsigned but arrived signed";
        return {};
    }
    if (!verified.is_signed || verified.signer_public_key_hex != approved->signer_public_key_hex) {
        return "Package signer key changed from approved SLH-DSA-SHA2-192s key";
    }
    return {};
}

std::string releaseChanged(const VerifiedInspection& inspected, const ApprovalPlanRow& row) {
    if (!inspected.error.empty()) return "Inspection failed: " + inspected.error;
    if (inspected.name != row.name || inspected.version != row.version
        || inspected.manifest_digest != row.manifest_digest) {
        return "Fetched package release does not match approved identity or manifest commitment";
    }
    return {};
}

std::string digestChanged(std::string_view archive_blake3_hex,
                          const std::vector<ApprovalPlanRow>& plan,
                          const ApprovalPlanRow& row) {
    const ApprovalPlanRow* approved = findPlanRow(plan, row);
    if (!approved) return "Package is not in the approved install plan";
    if (approved->archive_blake3_hex.empty()) return {};
    if (archive_blake3_hex.empty() || archive_blake3_hex != approved->archive_blake3_hex) {
        return "Archive BLAKE3-256 digest does not match approved release";
    }
    return {};
}

std::string fileChanged(const VerifiedInspection& inspected,
                        const ApprovedFile& approved_file,
                        std::string_view name,
                        std::string_view version,
                        std::string_view archive_blake3_hex) {
    if (!inspected.error.empty()) return "Inspection failed: " + inspected.error;
    if (approved_file.archive_blake3_hex.empty()) return "Approval missing file BLAKE3-256 digest";
    if (archive_blake3_hex != approved_file.archive_blake3_hex) {
        return "Local file BLAKE3-256 digest changed after approval";
    }
    if (inspected.name != name || inspected.version != version
        || inspected.manifest_digest != approved_file.manifest_digest) {
        return "Local file identity or manifest commitment changed after approval";
    }
    if (approved_file.signer_public_key_hex.empty()) {
        if (inspected.is_signed) return "Local file signer changed after approval";
    } else if (!inspected.is_signed || !inspected.signature_valid
               || inspected.signer_public_key_hex != approved_file.signer_public_key_hex) {
        return "Local file SLH-DSA-SHA2-192s signature changed after approval";
    }
    return {};
}

std::string blake3OfFile(const std::string& path) {
    auto d = hash::blake3_256_file(path);
    if (!d) return {};
    return hash::to_hex_lower(*d);
}

std::string notOnDisk(const std::map<std::string, InstalledPackageInput>& installed,
                      std::string_view name,
                      std::string_view version,
                      std::string_view manifest_digest) {
    auto it = installed.find(std::string(name));
    if (it == installed.end()) {
        return "Package " + std::string(name) + " was not found on disk after install";
    }
    if (it->second.version != version) {
        return "Installed version mismatch for " + std::string(name);
    }
    if (!manifest_digest.empty() && it->second.manifest_digest != manifest_digest) {
        return "Installed manifest BLAKE3-256 commitment mismatch for " + std::string(name);
    }
    return {};
}

int upgradeMode(std::string_view version, std::string_view installed_version) {
    const int cmp = versionCompare(installed_version, version);
    if (cmp < 0) return 0;  // upgrade
    if (cmp > 0) return 1;  // downgrade
    return 2;               // reinstall same version
}

}  // namespace logos::installer
