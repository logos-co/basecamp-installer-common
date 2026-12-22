// src/core/PmRecords.hpp — the generated `logos_package_manager` and `intents_module` types, read into
// this library's records (M11: typed decoding, no lenient CBOR). Private: it includes generated headers.
#pragma once

#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/Installer.hpp>

#include "intents_module.hpp"
#include "logos_package_manager.hpp"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::installer::records {

inline std::optional<std::vector<std::uint8_t>> readSmallRegularFileNoFollow(const std::string& path,
                                                                             std::size_t max_bytes) {
    if (path.empty() || max_bytes == 0u) return std::nullopt;
#if defined(_WIN32)
    const int need = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                           path.data(), static_cast<int>(path.size()), nullptr, 0);
    if (need <= 0) return std::nullopt;
    std::wstring wpath(static_cast<std::size_t>(need), L'\0');
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                              path.data(), static_cast<int>(path.size()), wpath.data(), need) != need) {
        return std::nullopt;
    }
    HANDLE h = ::CreateFileW(wpath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    if (::GetFileType(h) != FILE_TYPE_DISK) {
        ::CloseHandle(h);
        return std::nullopt;
    }
    FILE_BASIC_INFO binfo{};
    if (!::GetFileInformationByHandleEx(h, FileBasicInfo, &binfo, sizeof(binfo)) ||
        (binfo.FileAttributes &
         (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0) {
        ::CloseHandle(h);
        return std::nullopt;
    }
    LARGE_INTEGER fsize{};
    if (!::GetFileSizeEx(h, &fsize) || fsize.QuadPart < 0 ||
        static_cast<std::uint64_t>(fsize.QuadPart) > static_cast<std::uint64_t>(max_bytes)) {
        ::CloseHandle(h);
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(fsize.QuadPart));
    std::size_t off = 0;
    while (off < out.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(out.size() - off, 65536u));
        DWORD got = 0;
        if (!::ReadFile(h, out.data() + off, chunk, &got, nullptr)) {
            ::CloseHandle(h);
            return std::nullopt;
        }
        if (got == 0) break;
        off += static_cast<std::size_t>(got);
    }
    ::CloseHandle(h);
    if (off != out.size()) return std::nullopt;
    return out;
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return std::nullopt;
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        static_cast<std::uint64_t>(st.st_size) > static_cast<std::uint64_t>(max_bytes)) {
        ::close(fd);
        return std::nullopt;
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(st.st_size));
    std::size_t off = 0;
    while (off < out.size()) {
        const ssize_t n = ::read(fd, out.data() + off, out.size() - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return std::nullopt;
        }
        if (n == 0) break;
        off += static_cast<std::size_t>(n);
    }
    ::close(fd);
    if (off != out.size()) return std::nullopt;
    return out;
#endif
}

inline bool isDeclaredConsumerOnlyModule(const std::vector<ModuleDeclarationInfo>& modules,
                                         std::string_view name) noexcept {
    for (const auto& m : modules) {
        if (m.module_name == name && m.primary_contract_root_hex.empty()) return true;
    }
    return false;
}

inline std::string selectPairedBackendModule(const std::vector<ModuleDeclarationInfo>& modules,
                                             std::string_view view_module) {
    std::string fallback;
    for (const auto& m : modules) {
        if (m.module_name == view_module || m.module_name.empty()) continue;
        if (m.module_name.ends_with("_backend")) return m.module_name;
        if (fallback.empty()) fallback = m.module_name;
    }
    return fallback;
}

namespace pm = ::logos::package_manager;
namespace manifest = ::logos::package_manifest;

inline std::string hexOf(const std::array<std::uint8_t, 32>& bytes) { return hash::to_hex_lower(bytes); }

inline std::string cardinalityText(manifest::Provider_requirement_Cardinality c) {
    return c == manifest::Provider_requirement_Cardinality::All_runtime_visible ? "all-runtime-visible" : "single";
}

inline std::string manifestArtifactKind(manifest::Manifest_artifact_Kind k) {
    switch (k) {
        case manifest::Manifest_artifact_Kind::Data: return "data";
        case manifest::Manifest_artifact_Kind::Module_binary: return "module-binary";
        case manifest::Manifest_artifact_Kind::Resource: return "resource";
        case manifest::Manifest_artifact_Kind::Schema: return "schema";
    }
    return "data";
}

inline std::string installedArtifactKind(pm::Installed_artifact_Kind k) {
    switch (k) {
        case pm::Installed_artifact_Kind::Data: return "data";
        case pm::Installed_artifact_Kind::Module_binary: return "module-binary";
        case pm::Installed_artifact_Kind::Resource: return "resource";
        case pm::Installed_artifact_Kind::Schema: return "schema";
    }
    return "data";
}

inline std::string packageErrorCode(pm::Package_error_code c) {
    switch (c) {
        case pm::Package_error_code::Artifact_integrity_failed: return "artifact-integrity-failed";
        case pm::Package_error_code::Denied: return "denied";
        case pm::Package_error_code::Dependency_unavailable: return "dependency-unavailable";
        case pm::Package_error_code::Incompatible_platform: return "incompatible-platform";
        case pm::Package_error_code::Invalid_package: return "invalid-package";
        case pm::Package_error_code::Invalid_request: return "invalid-request";
        case pm::Package_error_code::Package_conflict: return "package-conflict";
        case pm::Package_error_code::Package_in_use: return "package-in-use";
        case pm::Package_error_code::Package_not_installed: return "package-not-installed";
        case pm::Package_error_code::Package_unavailable: return "package-unavailable";
        case pm::Package_error_code::Signature_verification_failed: return "signature-verification-failed";
        case pm::Package_error_code::Unsupported_manifest: return "unsupported-manifest";
        case pm::Package_error_code::Unsupported_source: return "unsupported-source";
    }
    return "invalid-request";
}

// A `package_error` answer as a Module failure: "<code>" or "<code>: <message>".
inline ::logos::sdk::Failure packageFailure(const pm::Package_error& e) {
    std::string msg = packageErrorCode(e.code);
    if (e.message && !e.message->empty()) msg += ": " + *e.message;
    return ::logos::sdk::Failure(::logos::sdk::ErrorCode::Module, std::move(msg));
}

inline PackageSourceSpec fromSource(const pm::Package_source& src) {
    PackageSourceSpec s;
    if (const auto* lgx = std::get_if<pm::Package_source_AR_Lgx>(&src.arm)) {
        s.kind = "lgx";
        s.storage = lgx->storage;
        s.object = lgx->object;
    } else if (const auto* nix = std::get_if<pm::Package_source_AR_Nix>(&src.arm)) {
        s.kind = "nix";
        s.flake_ref = nix->flake_ref;
        s.attr = nix->attr.value_or("");
    }
    return s;
}

inline pm::Package_source toSource(const PackageSourceSpec& s) {
    pm::Package_source out;
    if (s.kind == "nix") {
        pm::Package_source_AR_Nix nix;
        nix.flake_ref = s.flake_ref;
        if (!s.attr.empty()) nix.attr = s.attr;
        out.arm = std::move(nix);
    } else {
        pm::Package_source_AR_Lgx lgx;
        lgx.storage = s.storage;
        lgx.object = s.object;
        out.arm = std::move(lgx);
    }
    return out;
}

inline std::vector<ModuleDeclarationInfo> fromModules(const std::vector<manifest::Module_declaration>& mods) {
    std::vector<ModuleDeclarationInfo> out;
    out.reserve(mods.size());
    for (const auto& m : mods) {
        ModuleDeclarationInfo info;
        info.module_name = m.module;
        info.artifact_id = m.artifact;
        if (m.primary_contract) info.primary_contract_root_hex = hexOf(m.primary_contract->schema_root);
        if (m.requires_) {
            for (const auto& r : *m.requires_) {
                ProviderRequirementInfo pri;
                pri.cardinality = cardinalityText(r.cardinality);
                pri.contract_root_hex = hexOf(r.contract.schema_root);
                info.requires_list.push_back(std::move(pri));
            }
        }
        if (m.requested_permissions) {
            for (const auto& p : *m.requested_permissions) {
                RequestedPermissionInfo rpi;
                rpi.permission = p.permission;
                rpi.constraints_cbor = p.constraints;
                rpi.reason = p.reason.value_or("");
                info.requested_permissions.push_back(std::move(rpi));
            }
        }
        out.push_back(std::move(info));
    }
    return out;
}

inline CatalogEntryRecord fromCatalogEntry(const pm::Package_catalog_entry& e) {
    CatalogEntryRecord rec;
    rec.package = e.identity.package;
    rec.version = e.identity.version;
    rec.source = fromSource(e.source);
    return rec;
}

inline InstalledPackageInput fromInstalledRecord(const pm::Installed_package_record& rec) {
    InstalledPackageInput inst;
    inst.name = rec.identity.package;
    inst.version = rec.identity.version;
    inst.variant = rec.variant;
    const PackageSourceSpec src = fromSource(rec.source);
    inst.source_kind = src.kind;
    inst.source_storage = src.storage;
    inst.source_object = src.object;
    inst.signer_profile = std::string(trust::kSigningProfileSlhDsa192s);  // the one profile App A allows
    inst.signer_public_key.assign(rec.signer.public_key.begin(), rec.signer.public_key.end());
    inst.manifest_digest = hexOf(rec.manifest_commitment.value_root);
    inst.modules = fromModules(rec.modules);
    std::string q5_view_module;
    std::string q5_view_cbor_path;
    for (const auto& a : rec.artifacts) {
        PackageArtifactInfo info;
        info.id = a.id;
        info.kind = installedArtifactKind(a.kind);
        info.local_path = a.local_path;
        info.blake3_hex = hexOf(a.hash);
        if (info.id == kBasecampAppMetaArtifactId && !info.local_path.empty()) {
            if (auto bytes = readSmallRegularFileNoFollow(info.local_path, 65536u)) {
                if (auto meta = parseBasecampAppMeta(*bytes)) inst.app_meta = std::move(*meta);
            }
        } else if (q5_view_cbor_path.empty() && !info.local_path.empty()) {
            if (auto mod = q5ViewModuleFromArtifact(info);
                mod && isDeclaredConsumerOnlyModule(inst.modules, *mod)) {
                q5_view_module = std::move(*mod);
                q5_view_cbor_path = info.local_path;
            }
        }
        inst.artifacts.push_back(std::move(info));
    }
    if (!inst.app_meta.has_value() && !q5_view_cbor_path.empty()) {
        if (auto bytes = readSmallRegularFileNoFollow(q5_view_cbor_path, kMaxQ5ViewCborBytes)) {
            if (auto meta = parseQ5ViewMeta(*bytes)) {
                meta->backend_module = selectPairedBackendModule(inst.modules, q5_view_module);
                inst.app_meta = std::move(*meta);
            }
        }
    }
    return inst;
}

inline InspectResultRecord fromInspectRecord(const pm::Package_inspect_record& r) {
    InspectResultRecord out;
    out.signing_profile = std::string(trust::kSigningProfileSlhDsa192s);
    out.signer_public_key.assign(r.signer.public_key.begin(), r.signer.public_key.end());
    out.manifest_digest = hexOf(r.manifest_commitment.value_root);
    const manifest::Manifest& mf = r.manifest;
    out.package = mf.package;
    out.version = mf.version;
    out.modules = fromModules(mf.modules);
    for (const auto& v : mf.variants) {
        if (!v.id.empty()) out.offered_variants.push_back(v.id);
        for (const auto& a : v.artifacts) {
            PackageArtifactInfo info;
            info.id = a.id;
            info.kind = manifestArtifactKind(a.kind);
            info.path = a.path;
            info.blake3_hex = hexOf(a.hash);
            out.artifacts.push_back(std::move(info));
        }
    }
    if (mf.dependencies) {
        for (const auto& d : *mf.dependencies) {
            DependencyEntry de;
            de.name = d.package;
            de.version_requirement =
                (d.requirement.kind == manifest::Package_version_requirement_Kind::Exact ? "=" : "^") +
                d.requirement.version;
            out.dependencies.push_back(std::move(de));
        }
    }
    return out;
}

// ── intents_module ──────────────────────────────────────────────────────────

inline std::string resolutionText(::intents::Resolution_kind r) {
    switch (r) {
        case ::intents::Resolution_kind::Approved: return "approved";
        case ::intents::Resolution_kind::Cancelled: return "cancelled";
        case ::intents::Resolution_kind::Denied: return "denied";
        case ::intents::Resolution_kind::Expired: return "expired";
        case ::intents::Resolution_kind::Failed: return "failed";
    }
    return "failed";
}

inline std::string intentsErrorCode(::intents::Error_code c) {
    switch (c) {
        case ::intents::Error_code::Already_claimed: return "already-claimed";
        case ::intents::Error_code::Bad_request: return "bad-request";
        case ::intents::Error_code::Cancelled: return "cancelled";
        case ::intents::Error_code::Failed: return "failed";
        case ::intents::Error_code::Not_declared: return "not-declared";
        case ::intents::Error_code::Rate_limited: return "rate-limited";
        case ::intents::Error_code::Timeout: return "timeout";
        case ::intents::Error_code::Unauthorised: return "unauthorised";
        case ::intents::Error_code::Unavailable: return "unavailable";
        case ::intents::Error_code::Unknown_handle: return "unknown-handle";
    }
    return "failed";
}

// An `intents.failure` answer as a Module failure: "<code>" or "<code>: <detail>".
inline ::logos::sdk::Failure intentsFailure(const ::intents::Failure& f) {
    std::string msg = intentsErrorCode(f.code);
    if (f.detail && !f.detail->empty()) msg += ": " + *f.detail;
    return ::logos::sdk::Failure(::logos::sdk::ErrorCode::Module, std::move(msg));
}

inline std::optional<::intents::Package_source> toIntentsSource(const std::optional<LgxAddress>& a) {
    if (!a) return std::nullopt;
    ::intents::Package_source s;
    s.storage = a->storage;
    s.object = a->object;
    return s;
}

template <class V>
inline std::optional<std::vector<std::string>> nonEmpty(const V& v) {
    if (v.empty()) return std::nullopt;
    return std::vector<std::string>(v.begin(), v.end());
}

inline std::optional<std::string> nonEmpty(const std::string& s) {
    if (s.empty()) return std::nullopt;
    return s;
}

inline ::intents::Confirm_install_request toConfirmInstall(const InstallRequestFields& f) {
    ::intents::Confirm_install_request r;
    r.package_name = f.package_name;
    r.version = f.version;
    r.signer_kid = f.signer_kid;
    r.requested_permissions = nonEmpty(f.requested_permissions);
    r.summary = nonEmpty(f.summary);
    r.source = toIntentsSource(f.source);
    return r;
}

inline ::intents::Confirm_upgrade_request toConfirmUpgrade(const UpgradeRequestFields& f) {
    ::intents::Confirm_upgrade_request r;
    r.package_name = f.package_name;
    r.from_version = f.from_version;
    r.to_version = f.to_version;
    r.signer_kid = f.signer_kid;
    r.added_permissions = nonEmpty(f.added_permissions);
    r.summary = nonEmpty(f.summary);
    r.source = toIntentsSource(f.source);
    return r;
}

inline ::intents::Confirm_uninstall_request toConfirmUninstall(const UninstallRequestFields& f) {
    ::intents::Confirm_uninstall_request r;
    r.package_name = f.package_name;
    r.version = f.version;
    r.summary = nonEmpty(f.summary);
    return r;
}

inline IntentOutcomeRecord fromOutcome(::intents::Request_state state, const std::optional<::intents::Intent_outcome>& o) {
    IntentOutcomeRecord rec;
    rec.resolved = state == ::intents::Request_state::Resolved;
    if (o) {
        rec.approved = o->approved;
        rec.resolution = resolutionText(o->resolution);
        rec.responder = o->responder.value_or("");
        rec.result_cbor = o->result_cbor.value_or(std::vector<std::uint8_t>{});
        rec.error_code = o->error_code ? intentsErrorCode(*o->error_code) : std::string{};
        rec.error_message = o->error_message.value_or("");
    }
    return rec;
}

}  // namespace logos::installer::records
