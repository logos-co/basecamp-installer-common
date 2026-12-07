#include <logos/installer/core/PackageTrust.hpp>
#include <logos/sdk/cbor.hpp>

#include <sstream>

namespace logos::installer {

namespace {

namespace cbor = ::logos::sdk::cbor;

std::string summarizeCborValue(const cbor::Value& v, int depth = 0) {
    if (depth > 4) return "...";
    switch (v.kind()) {
        case cbor::Kind::Bool:  return v.as_bool() ? "true" : "false";
        case cbor::Kind::Uint:  return std::to_string(v.arg());
        case cbor::Kind::Nint:  return "-" + std::to_string(v.arg() + 1);
        case cbor::Kind::Text:  return trust::shown(v.text_view());
        case cbor::Kind::Bytes: return std::to_string(v.data().size()) + "B";
        case cbor::Kind::Array: {
            std::string out = "[";
            for (std::size_t i = 0; i < v.items().size(); ++i) {
                if (i > 0) out += ", ";
                out += summarizeCborValue(v.items()[i], depth + 1);
            }
            out += "]";
            return out;
        }
        case cbor::Kind::Map: {
            std::string out;
            for (std::size_t i = 0; i < v.entries().size(); ++i) {
                if (i > 0) out += ", ";
                const auto& e = v.entries()[i];
                out += summarizeCborValue(e.key, depth + 1) + "=" + summarizeCborValue(e.value, depth + 1);
            }
            return out;
        }
    }
    return {};
}

bool isElevatedPermission(std::string_view perm) noexcept {
    return perm == "host-ambient" || perm == "process-spawn"
        || perm == "fs-write" || perm == "net-listen";
}

}  // namespace

DecodedPermissionFact decodeRequestedPermission(const RequestedPermissionInfo& req) {
    DecodedPermissionFact fact;
    fact.permission_id = trust::shown(req.permission);
    fact.is_elevated = isElevatedPermission(req.permission);
    fact.publisher_reason = trust::shown(req.reason);

    if (!req.constraints_summary.empty()) {
        fact.normalized_scope = trust::shown(req.constraints_summary);
    } else if (!req.constraints_cbor.empty()) {
        if (auto dec = cbor::decode(req.constraints_cbor)) {
            fact.normalized_scope = summarizeCborValue(*dec);
        } else {
            fact.normalized_scope = "<unparseable-constraints-cbor>";
            fact.is_elevated = true;
        }
    }
    if (req.permission == "net-outbound"
        && fact.normalized_scope.find("scope=any") != std::string::npos) {
        fact.is_elevated = true;
    }
    return fact;
}

std::vector<DecodedPermissionFact> extractPackagePermissions(
    const std::vector<ModuleDeclarationInfo>& modules) {
    std::vector<DecodedPermissionFact> out;
    for (const auto& mod : modules) {
        for (const auto& req : mod.requested_permissions) {
            out.push_back(decodeRequestedPermission(req));
        }
    }
    return out;
}

std::vector<DecodedRequirementFact> extractPackageRequirements(
    const std::vector<ModuleDeclarationInfo>& modules) {
    std::vector<DecodedRequirementFact> out;
    for (const auto& mod : modules) {
        for (const auto& r : mod.requires_list) {
            out.push_back({mod.module_name, r.contract_root_hex, r.cardinality});
        }
    }
    return out;
}

ConsentPresentation buildConsentPresentation(
    const trust::Package& pkg,
    const std::vector<ModuleDeclarationInfo>& modules,
    const trust::TrustDocument& trust_doc,
    std::string_view from_version,
    std::string_view claimed_display_name,
    std::string_view claimed_description,
    const trust::LogosKeys& logos) {
    const trust::TrustSummary summary = trust::summarize({pkg}, trust_doc, pkg.name, logos);
    ConsentPresentation out;

    // 1. Authenticated Runtime / Package Manager facts only:
    out.authenticated.package_name = pkg.name;
    out.authenticated.version = pkg.version;
    out.authenticated.from_version = std::string(from_version);
    out.authenticated.signing_profile = pkg.signing_profile;
    out.authenticated.signer_kid = trust::formatKid(pkg.signer_kid);
    out.authenticated.signer_fingerprint = trust::fingerprint(pkg.signer_public_key);
    out.authenticated.manifest_digest = pkg.blake3_digest;
    out.authenticated.blocked = summary.blocked;
    out.authenticated.permissions = extractPackagePermissions(modules);
    out.authenticated.requirements = extractPackageRequirements(modules);

    if (auto it = summary.by_name.find(pkg.name); it != summary.by_name.end()) {
        out.authenticated.trust_status = trust::statusName(it->second.status);
        out.authenticated.signer_public_key_hex = it->second.signer_public_key_hex;
        out.authenticated.impersonates = it->second.impersonates;
        if (it->second.status == trust::Status::Trusted || it->second.status == trust::Status::Bundled) {
            out.authenticated.trusted_publisher_label = it->second.publisher;
        }
    } else {
        out.authenticated.trust_status = trust::statusName(pkg.status);
    }

    // 2. Untrusted publisher-supplied strings strictly separated (BC-C5 / BCP l.386):
    out.untrusted_claims.claimed_signer_name = trust::shown(pkg.claimed_signer_name);
    out.untrusted_claims.claimed_signer_url = trust::shown(pkg.claimed_signer_url);
    out.untrusted_claims.claimed_display_name = trust::shown(claimed_display_name);
    out.untrusted_claims.claimed_description = trust::shown(claimed_description);
    for (const auto& perm : out.authenticated.permissions) {
        if (!perm.publisher_reason.empty()) {
            out.untrusted_claims.permission_reasons[perm.permission_id] = perm.publisher_reason;
        }
    }
    return out;
}

std::map<std::string, trust::PackageVerdict> evaluateBroughtTrust(
    const std::vector<PackageRowData>& catalog_rows,
    const std::map<std::string, InstalledPackageInput>& installed_by_name,
    const std::vector<std::string>& brought_names,
    const trust::TrustDocument& trust_doc,
    bool trust_loaded,
    std::string_view about,
    const trust::LogosKeys& logos) {
    std::vector<trust::Package> pkgs;
    pkgs.reserve(brought_names.size());

    for (const auto& name : brought_names) {
        if (name.empty()) continue;
        const PackageRowData* found_row = nullptr;
        for (const auto& r : catalog_rows) {
            if (r.name == name) {
                found_row = &r;
                break;
            }
        }
        auto inst_it = installed_by_name.find(name);
        if (found_row && found_row->row_action == RowAction::NoOp && inst_it != installed_by_name.end()) {
            const auto& inst = inst_it->second;
            pkgs.push_back(trust::fromInstalledPackage(
                name, inst.version, inst.install_type, inst.signer_profile,
                inst.signer_kid, inst.signer_public_key, inst.manifest_digest, trust_doc, logos));
            continue;
        }
        if (found_row && !found_row->available_versions.empty()) {
            const auto& v = found_row->available_versions[found_row->selected_version_index];
            pkgs.push_back(trust::fromVerifiedPackage(
                name, v.version, v.signer_profile.empty() ? trust::kSigningProfileSlhDsa192s : v.signer_profile,
                v.signer_kid, v.signer_public_key, v.manifest_digest, true, trust_doc,
                v.claimed_signer_name, v.claimed_signer_url, logos));
        } else if (inst_it != installed_by_name.end()) {
            const auto& inst = inst_it->second;
            pkgs.push_back(trust::fromInstalledPackage(
                name, inst.version, inst.install_type, inst.signer_profile,
                inst.signer_kid, inst.signer_public_key, inst.manifest_digest, trust_doc, logos));
        } else {
            trust::Package unknown;
            unknown.name = name;
            unknown.status = trust::Status::Unknown;
            pkgs.push_back(std::move(unknown));
        }
    }

    const trust::TrustSummary s = trust_loaded
        ? trust::summarize(pkgs, trust_doc, about, logos)
        : trust::summarize(trust::unchecked(std::move(pkgs)), trust::TrustDocument{}, about, logos);
    return s.by_name;
}

}  // namespace logos::installer
