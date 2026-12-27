#include <logos/installer/core/PackageRows.hpp>
#include <logos/installer/core/RowState.hpp>
#include <logos/installer/core/Trust.hpp>

#include <algorithm>
#include <cctype>

namespace logos::installer {

namespace {

namespace cbor = ::logos::sdk::cbor;

const cbor::Value* mapField(const cbor::Value& map, std::string_view key) {
    if (map.kind() != cbor::Kind::Map) return nullptr;
    return map.find(key);
}

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

const InstalledPackageInput* findInstalledCaseAware(
    const std::map<std::string, InstalledPackageInput>& installed_by_name,
    std::string_view name) {
    if (auto it = installed_by_name.find(std::string(name)); it != installed_by_name.end()) {
        return &it->second;
    }
    const std::string lower = asciiLower(name);
    for (const auto& [k, v] : installed_by_name) {
        if (asciiLower(k) == lower) return &v;
    }
    return nullptr;
}

VersionAvailabilityInput toAvailabilityInput(const PackageVersionInfo& v) {
    VersionAvailabilityInput in;
    in.offered_variants = v.offered_variants;
    in.is_passive_qml_only = v.is_passive_qml_only;
    in.source_available = v.source_available;
    in.required_source = v.required_source;
    return in;
}

bool isValidQ5ViewModuleName(std::string_view name) noexcept {
    if (name.empty() || name.size() > 64u) return false;
    const unsigned char c0 = static_cast<unsigned char>(name[0]);
    const bool first_ok =
        (c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || (c0 >= '0' && c0 <= '9') || c0 == '_';
    if (!first_ok) return false;
    for (char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

bool hasConsumerOnlyModule(const std::vector<ModuleDeclarationInfo>& modules, std::string_view name) noexcept {
    for (const auto& m : modules) {
        if (m.module_name == name && m.primary_contract_root_hex.empty()) return true;
    }
    return false;
}

std::string truncateText(std::string_view sv, std::size_t max_len) {
    if (sv.size() <= max_len) return std::string(sv);
    return std::string(sv.substr(0, max_len));
}

}  // namespace

std::optional<BasecampAppMeta> parseBasecampAppMeta(std::span<const std::uint8_t> cbor_bytes,
                                                    std::string* error_out) {
    auto fail = [&](std::string msg) -> std::optional<BasecampAppMeta> {
        if (error_out) *error_out = std::move(msg);
        return std::nullopt;
    };
    auto dec = cbor::decode(cbor_bytes);
    if (!dec) return fail(std::string("invalid basecamp-app.cbor: ") + dec.error().what);
    if (dec->kind() != cbor::Kind::Map) return fail("basecamp-app.cbor root must be a CBOR map");

    BasecampAppMeta meta;
    if (const auto* f = mapField(*dec, "schema"); f && f->kind() == cbor::Kind::Text) {
        if (f->text_view() != kBasecampAppMetaSchema) {
            return fail("unsupported basecamp-app-meta schema: " + std::string(f->text_view()));
        }
        meta.schema = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "display_name"); f && f->kind() == cbor::Kind::Text) {
        meta.display_name = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "description"); f && f->kind() == cbor::Kind::Text) {
        meta.description = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "category"); f && f->kind() == cbor::Kind::Text) {
        meta.category = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "main_qml"); f && f->kind() == cbor::Kind::Text) {
        meta.main_qml = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "icon"); f && f->kind() == cbor::Kind::Text) {
        meta.icon = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "backend_module"); f && f->kind() == cbor::Kind::Text) {
        meta.backend_module = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "min_basecamp_version"); f && f->kind() == cbor::Kind::Text) {
        meta.min_basecamp_version = std::string(f->text_view());
    }
    if (const auto* f = mapField(*dec, "intent_actions"); f && f->kind() == cbor::Kind::Array) {
        for (const auto& item : f->items()) {
            if (item.kind() == cbor::Kind::Text) meta.intent_actions.emplace_back(item.text_view());
        }
    }
    return meta;
}

std::vector<std::uint8_t> encodeBasecampAppMeta(const BasecampAppMeta& meta) {
    std::vector<cbor::Value> intents;
    intents.reserve(meta.intent_actions.size());
    for (const auto& act : meta.intent_actions) intents.push_back(cbor::Value::text(act));
    return cbor::encode(cbor::Value::map({
        {cbor::Value::text("schema"), cbor::Value::text(meta.schema)},
        {cbor::Value::text("display_name"), cbor::Value::text(meta.display_name)},
        {cbor::Value::text("description"), cbor::Value::text(meta.description)},
        {cbor::Value::text("category"), cbor::Value::text(meta.category)},
        {cbor::Value::text("main_qml"), cbor::Value::text(meta.main_qml)},
        {cbor::Value::text("icon"), cbor::Value::text(meta.icon)},
        {cbor::Value::text("backend_module"), cbor::Value::text(meta.backend_module)},
        {cbor::Value::text("intent_actions"), cbor::Value::array(std::move(intents))},
        {cbor::Value::text("min_basecamp_version"), cbor::Value::text(meta.min_basecamp_version)},
    }));
}

std::optional<BasecampAppMeta> parseQ5ViewMeta(std::span<const std::uint8_t> cbor_bytes,
                                               std::string* error_out) {
    auto fail = [&](std::string msg) -> std::optional<BasecampAppMeta> {
        if (error_out) *error_out = std::move(msg);
        return std::nullopt;
    };
    if (cbor_bytes.empty() || cbor_bytes.size() > kMaxQ5ViewCborBytes) {
        return fail("view.cbor is empty or exceeds maximum allowed size");
    }
    auto dec = cbor::decode(cbor_bytes);
    if (!dec) return fail(std::string("invalid view.cbor: ") + dec.error().what);
    if (dec->kind() != cbor::Kind::Map) return fail("view.cbor root must be a CBOR map");

    const auto* entry_f = mapField(*dec, "entry");
    const auto* title_f = mapField(*dec, "title");
    if (!entry_f || entry_f->kind() != cbor::Kind::Text || entry_f->text_view().empty() ||
        !title_f || title_f->kind() != cbor::Kind::Text || title_f->text_view().empty()) {
        return fail("view.cbor missing required entry or title");
    }

    BasecampAppMeta meta;
    meta.schema = std::string(kQ5ViewMetaSchema);
    meta.display_name = truncateText(title_f->text_view(), 128u);
    meta.main_qml = truncateText(entry_f->text_view(), 256u);
    if (const auto* icon_f = mapField(*dec, "icon"); icon_f && icon_f->kind() == cbor::Kind::Text) {
        meta.icon = truncateText(icon_f->text_view(), 256u);
    }
    return meta;
}

std::optional<std::string> q5ViewModuleFromArtifact(const PackageArtifactInfo& artifact) {
    if (artifact.kind != "resource") return std::nullopt;
    constexpr std::string_view kSuffix = "/view.cbor";
    if (!artifact.path.empty()) {
        // Manifest relative path: strict two-segment `<mod>/view.cbor` with forward slash only.
        const std::string_view p = artifact.path;
        if (p.find('\\') == std::string_view::npos && p.size() > kSuffix.size() && p.ends_with(kSuffix)) {
            const std::string_view mod = p.substr(0, p.size() - kSuffix.size());
            if (mod.find('/') == std::string_view::npos && isValidQ5ViewModuleName(mod)) {
                return std::string(mod);
            }
        }
        return std::nullopt;
    }
    if (!artifact.local_path.empty()) {
        std::string norm = artifact.local_path;
        for (char& c : norm) {
            if (c == '\\') c = '/';
        }
        const std::string_view p = norm;
        if (p.size() > kSuffix.size() && p.ends_with(kSuffix)) {
            const std::string_view parent = p.substr(0, p.size() - kSuffix.size());
            const std::size_t slash = parent.rfind('/');
            const std::string_view mod =
                (slash == std::string_view::npos) ? parent : parent.substr(slash + 1u);
            if (isValidQ5ViewModuleName(mod)) return std::string(mod);
        }
    }
    return std::nullopt;
}

bool isUiAppPackage(const std::vector<PackageArtifactInfo>& artifacts) noexcept {
    if (findArtifactById(artifacts, kBasecampAppMetaArtifactId) != nullptr) return true;
    try {
        for (const auto& a : artifacts) {
            if (q5ViewModuleFromArtifact(a).has_value()) return true;
        }
    } catch (...) {
        return false;
    }
    return false;
}

bool isUiAppPackage(const std::vector<PackageArtifactInfo>& artifacts,
                    const std::vector<ModuleDeclarationInfo>& modules) noexcept {
    if (findArtifactById(artifacts, kBasecampAppMetaArtifactId) != nullptr) return true;
    if (modules.empty()) return isUiAppPackage(artifacts);
    try {
        for (const auto& a : artifacts) {
            if (const auto mod = q5ViewModuleFromArtifact(a)) {
                if (hasConsumerOnlyModule(modules, *mod)) return true;
            }
        }
    } catch (...) {
        return false;
    }
    return false;
}

const PackageArtifactInfo* findArtifactById(const std::vector<PackageArtifactInfo>& artifacts,
                                            std::string_view id) noexcept {
    for (const auto& a : artifacts) {
        if (a.id == id) return &a;
    }
    return nullptr;
}

std::vector<std::string> renderDependencies(const std::vector<DependencyEntry>& deps) {
    std::vector<std::string> out;
    out.reserve(deps.size());
    for (const auto& d : deps) {
        std::string line = d.name;
        if (!d.version_requirement.empty()) {
            line += " " + d.version_requirement;
        }
        if (!d.signer_kid.empty()) {
            line += " [signer=" + d.signer_kid + "]";
        }
        out.push_back(std::move(line));
    }
    return out;
}

std::string sourceKeyOf(std::string_view repository_url, std::string_view repository_name) {
    if (!repository_url.empty()) return std::string(repository_url);
    if (!repository_name.empty()) return std::string(repository_name);
    return "local";
}

DownloadSource downloadSourceOf(std::string_view install_type, std::string_view storage_binding) {
    if (install_type == "embedded") return DownloadSource::Builtin;
    if (storage_binding == "logos-storage" || storage_binding == "storage") {
        return DownloadSource::Storage;
    }
    if (storage_binding == "local" || storage_binding == "lcn-local-store" || storage_binding == "file") {
        return DownloadSource::LocalFile;
    }
    if (storage_binding == "https" || storage_binding == "http" || storage_binding == "github") {
        return DownloadSource::GitHub;
    }
    return install_type.empty() ? DownloadSource::NoSource : DownloadSource::GitHub;
}

PackageRowData buildPackageRow(const CatalogPackageInput& catalog,
                               const std::map<std::string, InstalledPackageInput>& installed_by_name,
                               const std::vector<std::string>& valid_variants) {
    PackageRowData row;
    row.name = catalog.name;
    row.module_name = catalog.module_name.empty() ? catalog.name : catalog.module_name;
    row.display_name = catalog.display_name.empty() ? catalog.name : catalog.display_name;
    row.description = catalog.description;
    row.package_type = catalog.package_type.empty() ? "module" : catalog.package_type;
    row.category = catalog.category.empty() ? "General" : catalog.category;
    row.repository_url = catalog.repository_url;
    row.repository_name = catalog.repository_name;
    row.source_key = sourceKeyOf(catalog.repository_url, catalog.repository_name);
    row.icon_url = catalog.icon_url;
    row.main_qml = catalog.main_qml;
    row.available_versions = catalog.versions;

    std::vector<VersionAvailabilityInput> avail_inputs;
    avail_inputs.reserve(catalog.versions.size());
    for (const auto& v : catalog.versions) avail_inputs.push_back(toAvailabilityInput(v));
    const Availability avail = availabilityOf(avail_inputs, valid_variants);
    row.variant_available = avail.variant_available;
    row.has_installable_version = avail.has_installable_version;

    const InstalledPackageInput* inst = findInstalledCaseAware(installed_by_name, row.name);
    if (inst) {
        row.is_installed = true;
        row.installed_version = inst->version;
        row.installed_digest = inst->manifest_digest;
        row.install_type = inst->install_type;
        row.download_source = downloadSourceOf(inst->install_type, inst->source_storage);
        row.artifacts = inst->artifacts;
        if (isUiAppPackage(inst->artifacts, inst->modules)) {
            row.package_type = "app";
        }
        if (inst->app_meta) {
            if (!inst->app_meta->display_name.empty()) row.display_name = inst->app_meta->display_name;
            if (!inst->app_meta->description.empty()) row.description = inst->app_meta->description;
            if (!inst->app_meta->category.empty()) row.category = inst->app_meta->category;
            if (!inst->app_meta->main_qml.empty()) row.main_qml = inst->app_meta->main_qml;
            if (row.icon_url.empty() && !inst->app_meta->icon.empty()) row.icon_url = inst->app_meta->icon;
            if (!inst->app_meta->backend_module.empty()) row.module_name = inst->app_meta->backend_module;
        }
    }

    if (!row.available_versions.empty()) {
        const auto& newest = row.available_versions.front();
        row.has_update = hasUpdateAvailable(row.is_installed, row.installed_version, newest.version);
        row.not_available_reason = avail.variant_reason;
        selectVersion(row, 0);
        if (row.not_available_reason != NotAvailableReason::Available && !row.is_installed) {
            row.row_action = RowAction::NotAvailable;
        }
    } else if (inst) {
        row.version = inst->version;
        row.manifest_digest = inst->manifest_digest;
        row.install_status = InstallStatus::Installed;
        row.row_action = RowAction::NoOp;
        row.can_uninstall = canUninstall(row.install_type, row.install_status);
        row.signer_kid = trust::formatKid(inst->signer_kid);
        row.signer_fingerprint = trust::fingerprint(inst->signer_public_key);
    }
    return row;
}

PackageRowData buildLocalPackageRow(const InstalledPackageInput& installed) {
    PackageRowData row;
    row.name = installed.name;
    row.module_name = installed.name;
    row.display_name = installed.name;
    row.package_type = isUiAppPackage(installed.artifacts, installed.modules) ? "app" : "module";
    row.category = "General";
    if (installed.app_meta) {
        if (!installed.app_meta->display_name.empty()) row.display_name = installed.app_meta->display_name;
        if (!installed.app_meta->description.empty()) row.description = installed.app_meta->description;
        if (!installed.app_meta->category.empty()) row.category = installed.app_meta->category;
        if (!installed.app_meta->main_qml.empty()) row.main_qml = installed.app_meta->main_qml;
        if (!installed.app_meta->icon.empty()) row.icon_url = installed.app_meta->icon;
        if (!installed.app_meta->backend_module.empty()) row.module_name = installed.app_meta->backend_module;
    } else if (!installed.modules.empty()) {
        row.module_name = installed.modules.front().module_name;
    }
    row.version = installed.version;
    row.installed_version = installed.version;
    row.manifest_digest = installed.manifest_digest;
    row.installed_digest = installed.manifest_digest;
    row.repository_name = "local";
    row.source_key = "local";
    row.install_type = installed.install_type;
    row.is_installed = true;
    row.is_local_only = true;
    row.variant_available = true;
    row.has_installable_version = true;
    row.install_status = InstallStatus::Installed;
    row.row_action = RowAction::NoOp;
    row.download_source = downloadSourceOf(installed.install_type, installed.source_storage);
    row.can_uninstall = canUninstall(installed.install_type, row.install_status);
    row.modules = installed.modules;
    row.artifacts = installed.artifacts;
    row.signer_kid = trust::formatKid(installed.signer_kid);
    row.signer_fingerprint = trust::fingerprint(installed.signer_public_key);
    return row;
}

bool isInstalledRow(const PackageRowData& row) noexcept {
    return row.is_installed;
}

bool isUnavailableOnThisPlatform(const PackageRowData& row) noexcept {
    return isUnavailableOnThisPlatform(row.has_installable_version, row.is_installed);
}

void selectVersion(PackageRowData& row, std::uint32_t version_index) {
    if (row.available_versions.empty()) return;
    const std::uint32_t clamped = std::min<std::uint32_t>(
        version_index, static_cast<std::uint32_t>(row.available_versions.size() - 1));
    row.selected_version_index = clamped;
    const auto& picked = row.available_versions[clamped];
    row.version = picked.version;
    row.manifest_digest = picked.manifest_digest;
    row.size_bytes = picked.size_bytes;
    row.release_date = picked.release_date;
    row.dependencies = picked.dependencies;
    if (!picked.modules.empty()) row.modules = picked.modules;
    row.signer_kid = trust::formatKid(picked.signer_kid);
    row.signer_fingerprint = trust::fingerprint(picked.signer_public_key);
    row.claimed_signer_name = trust::shown(picked.claimed_signer_name);
    if (!row.is_installed) {
        row.download_source = downloadSourceOf("", picked.source_storage);
    }

    // Without a variant in what the catalog says, the reason is the package's and stays.
    if (picked.nothing_here) {
        row.not_available_reason = NotAvailableReason::PlatformMismatch;
    } else if (row.variant_available) {
        row.not_available_reason = picked.source_available ? NotAvailableReason::Available
                                                             : sourceUnavailableReason(picked.required_source);
    }
    const bool avail_now = row.variant_available && row.not_available_reason == NotAvailableReason::Available;
    if (row.install_status != InstallStatus::Installing && row.install_status != InstallStatus::Failed) {
        row.install_status = installStatusOf(row.is_installed, row.installed_version,
                                             row.installed_digest, picked.version,
                                             picked.manifest_digest);
    }
    row.row_action = resolveRowAction(row.is_installed, avail_now, row.install_status,
                                      row.installed_version, row.installed_digest,
                                      picked.version, picked.manifest_digest);
    row.can_uninstall = canUninstall(row.install_type, row.install_status);
}

cbor::Value toCborValue(const PackageRowData& row) {
    return cbor::Value::map({
        {cbor::Value::text("name"), cbor::Value::text(row.name)},
        {cbor::Value::text("module_name"), cbor::Value::text(row.module_name)},
        {cbor::Value::text("display_name"), cbor::Value::text(row.display_name)},
        {cbor::Value::text("description"), cbor::Value::text(row.description)},
        {cbor::Value::text("package_type"), cbor::Value::text(row.package_type)},
        {cbor::Value::text("category"), cbor::Value::text(row.category)},
        {cbor::Value::text("version"), cbor::Value::text(row.version)},
        {cbor::Value::text("installed_version"), cbor::Value::text(row.installed_version)},
        {cbor::Value::text("manifest_digest"), cbor::Value::text(row.manifest_digest)},
        {cbor::Value::text("repository_url"), cbor::Value::text(row.repository_url)},
        {cbor::Value::text("source_key"), cbor::Value::text(row.source_key)},
        {cbor::Value::text("install_status"), cbor::Value::uint(toUInt(row.install_status))},
        {cbor::Value::text("install_stage"), cbor::Value::uint(toUInt(row.install_stage))},
        {cbor::Value::text("row_action"), cbor::Value::uint(toUInt(row.row_action))},
        {cbor::Value::text("not_available_reason"), cbor::Value::uint(toUInt(row.not_available_reason))},
        {cbor::Value::text("download_source"), cbor::Value::uint(toUInt(row.download_source))},
        {cbor::Value::text("is_installed"), cbor::Value::boolean(row.is_installed)},
        {cbor::Value::text("can_uninstall"), cbor::Value::boolean(row.can_uninstall)},
        {cbor::Value::text("has_update"), cbor::Value::boolean(row.has_update)},
        {cbor::Value::text("selected_version_index"), cbor::Value::uint(row.selected_version_index)},
        {cbor::Value::text("version_count"), cbor::Value::uint(row.available_versions.size())},
        {cbor::Value::text("download_received"), cbor::Value::uint(row.download_received)},
        {cbor::Value::text("download_total"), cbor::Value::uint(row.download_total)},
        {cbor::Value::text("signer_kid"), cbor::Value::text(row.signer_kid)},
        {cbor::Value::text("signer_fingerprint"), cbor::Value::text(row.signer_fingerprint)},
        {cbor::Value::text("trust_status"), cbor::Value::text(row.trust_status)},
        {cbor::Value::text("claimed_signer_name"), cbor::Value::text(row.claimed_signer_name)},
        {cbor::Value::text("icon_url"), cbor::Value::text(row.icon_url)},
        {cbor::Value::text("error_message"), cbor::Value::text(row.error_message)},
    });
}

}  // namespace logos::installer
