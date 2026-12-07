#include <logos/installer/core/Installer.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/RowState.hpp>

#include <algorithm>
#include <fstream>
#include <set>

namespace logos::installer {

namespace {

namespace cbor = ::logos::sdk::cbor;
using ::logos::sdk::ErrorCode;
using ::logos::sdk::Failure;
using ::logos::sdk::Result;
using ::logos::sdk::unexpected;

Failure modErr(std::string msg) { return Failure(ErrorCode::Module, std::move(msg)); }
Failure notReadyErr(std::string msg) { return Failure(ErrorCode::NotReady, std::move(msg)); }
std::string failMsg(const Failure& f) { return f.message.value_or("error"); }

const cbor::Value* mapField(const cbor::Value& map, std::string_view key) {
    if (map.kind() != cbor::Kind::Map) return nullptr;
    return map.find(key);
}

std::string textOr(const cbor::Value& map, std::string_view key, std::string_view def = {}) {
    if (const auto* f = mapField(map, key); f && f->kind() == cbor::Kind::Text) {
        return std::string(f->text_view());
    }
    return std::string(def);
}

std::uint64_t uintOr(const cbor::Value& map, std::string_view key, std::uint64_t def = 0) {
    if (const auto* f = mapField(map, key); f && f->kind() == cbor::Kind::Uint) return f->arg();
    return def;
}

bool boolOr(const cbor::Value& map, std::string_view key, bool def = false) {
    if (const auto* f = mapField(map, key); f && f->kind() == cbor::Kind::Bool) return f->as_bool();
    return def;
}

std::vector<std::uint8_t> bytesOr(const cbor::Value& map, std::string_view key) {
    if (const auto* f = mapField(map, key); f && f->kind() == cbor::Kind::Bytes) {
        return std::vector<std::uint8_t>(f->data().begin(), f->data().end());
    }
    return {};
}

cbor::Value encodeSource(const PackageSourceSpec& src) {
    if (src.kind == "nix") {
        std::vector<cbor::Entry> entries = {
            {cbor::Value::text("kind"), cbor::Value::text("nix")},
            {cbor::Value::text("flake_ref"), cbor::Value::text(src.flake_ref)},
        };
        if (!src.attr.empty()) {
            entries.push_back({cbor::Value::text("attr"), cbor::Value::text(src.attr)});
        }
        return cbor::Value::map(std::move(entries));
    }
    return cbor::Value::map({
        {cbor::Value::text("kind"), cbor::Value::text("lgx")},
        {cbor::Value::text("storage"), cbor::Value::text(src.storage)},
        {cbor::Value::text("object"), cbor::Value::bytes(src.object)},
    });
}

PackageSourceSpec decodeSource(const cbor::Value& v) {
    PackageSourceSpec s;
    s.kind = textOr(v, "kind", "lgx");
    s.storage = textOr(v, "storage");
    s.object = bytesOr(v, "object");
    s.flake_ref = textOr(v, "flake_ref");
    s.attr = textOr(v, "attr");
    return s;
}

std::vector<ModuleDeclarationInfo> decodeModules(const cbor::Value* arr) {
    std::vector<ModuleDeclarationInfo> out;
    if (!arr || arr->kind() != cbor::Kind::Array) return out;
    for (const auto& item : arr->items()) {
        if (item.kind() != cbor::Kind::Map) continue;
        ModuleDeclarationInfo m;
        m.module_name = textOr(item, "module");
        m.artifact_id = textOr(item, "artifact");
        if (const auto* pc = mapField(item, "primary_contract"); pc && pc->kind() == cbor::Kind::Map) {
            m.primary_contract_root_hex = hash::to_hex_lower(bytesOr(*pc, "schema_root"));
        }
        if (const auto* reqs = mapField(item, "requires"); reqs && reqs->kind() == cbor::Kind::Array) {
            for (const auto& r : reqs->items()) {
                if (r.kind() != cbor::Kind::Map) continue;
                ProviderRequirementInfo pri;
                pri.cardinality = textOr(r, "cardinality", "single");
                if (const auto* c = mapField(r, "contract"); c && c->kind() == cbor::Kind::Map) {
                    pri.contract_root_hex = hash::to_hex_lower(bytesOr(*c, "schema_root"));
                }
                m.requires_list.push_back(std::move(pri));
            }
        }
        if (const auto* perms = mapField(item, "requested_permissions"); perms && perms->kind() == cbor::Kind::Array) {
            for (const auto& p : perms->items()) {
                if (p.kind() != cbor::Kind::Map) continue;
                RequestedPermissionInfo rpi;
                rpi.permission = textOr(p, "permission");
                rpi.constraints_cbor = bytesOr(p, "constraints");
                rpi.reason = textOr(p, "reason");
                m.requested_permissions.push_back(std::move(rpi));
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}

InstalledPackageInput decodeInstalledRecord(const cbor::Value& rec) {
    InstalledPackageInput inst;
    if (const auto* id = mapField(rec, "identity"); id && id->kind() == cbor::Kind::Map) {
        inst.name = textOr(*id, "package");
        inst.version = textOr(*id, "version");
    }
    inst.variant = textOr(rec, "variant");
    if (const auto* src = mapField(rec, "source"); src && src->kind() == cbor::Kind::Map) {
        const auto s = decodeSource(*src);
        inst.source_kind = s.kind;
        inst.source_storage = s.storage;
        inst.source_object = s.object;
    }
    if (const auto* sig = mapField(rec, "signer"); sig && sig->kind() == cbor::Kind::Map) {
        inst.signer_profile = textOr(*sig, "profile");
        inst.signer_public_key = bytesOr(*sig, "public_key");
    }
    if (const auto* mc = mapField(rec, "manifest_commitment"); mc && mc->kind() == cbor::Kind::Map) {
        inst.manifest_digest = hash::to_hex_lower(bytesOr(*mc, "value_root"));
    }
    inst.modules = decodeModules(mapField(rec, "modules"));
    if (const auto* arts = mapField(rec, "artifacts"); arts && arts->kind() == cbor::Kind::Array) {
        for (const auto& a : arts->items()) {
            if (a.kind() != cbor::Kind::Map) continue;
            PackageArtifactInfo info;
            info.id = textOr(a, "id");
            info.kind = textOr(a, "kind");
            info.local_path = textOr(a, "local_path");
            info.blake3_hex = hash::to_hex_lower(bytesOr(a, "hash"));
            if (info.id == kBasecampAppMetaArtifactId && !info.local_path.empty()) {
                std::ifstream ifs(info.local_path, std::ios::binary);
                if (ifs) {
                    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                                                    std::istreambuf_iterator<char>());
                    if (auto meta = parseBasecampAppMeta(bytes)) {
                        inst.app_meta = std::move(*meta);
                    }
                }
            }
            inst.artifacts.push_back(std::move(info));
        }
    }
    return inst;
}

std::optional<Failure> checkPmError(const cbor::Value& resp) {
    if (const auto* err = mapField(resp, "error"); err && err->kind() == cbor::Kind::Map) {
        const std::string code = textOr(*err, "code", "unknown-error");
        const std::string msg = textOr(*err, "message");
        return modErr(msg.empty() ? code : (code + ": " + msg));
    }
    return std::nullopt;
}

}  // namespace

std::optional<UiCatalogMetadata> parseUiCatalogMetadataCbor(std::span<const std::uint8_t> cbor_bytes,
                                                            std::string* error_out) {
    auto fail = [&](std::string msg) -> std::optional<UiCatalogMetadata> {
        if (error_out) *error_out = std::move(msg);
        return std::nullopt;
    };
    auto dec = cbor::decode(cbor_bytes);
    if (!dec) return fail(std::string("invalid ui catalog CBOR: ") + dec.error().what);
    if (dec->kind() != cbor::Kind::Map) return fail("ui catalog metadata root must be a map");

    UiCatalogMetadata out;
    out.format = textOr(*dec, "format");
    if (out.format != "lcn.ui_catalog_metadata.v1") {
        return fail("unsupported ui catalog format: " + out.format);
    }
    out.sequence = uintOr(*dec, "sequence", 0);

    if (const auto* repos = mapField(*dec, "repositories"); repos && repos->kind() == cbor::Kind::Array) {
        for (const auto& rv : repos->items()) {
            if (rv.kind() != cbor::Kind::Map) continue;
            RepositoryInfo r;
            r.url = textOr(rv, "url");
            r.name = textOr(rv, "name");
            r.display_name = textOr(rv, "display_name");
            r.source_owner = textOr(rv, "source_owner");
            r.source_repo = textOr(rv, "source_repo");
            r.source_host = textOr(rv, "source_host");
            r.is_default = boolOr(rv, "is_default", false);
            r.enabled = boolOr(rv, "enabled", true);
            r.reachable = boolOr(rv, "reachable", true);
            out.repositories.push_back(std::move(r));
        }
    }

    if (const auto* entries = mapField(*dec, "entries"); entries && entries->kind() == cbor::Kind::Array) {
        for (const auto& ev : entries->items()) {
            if (ev.kind() != cbor::Kind::Map) continue;
            UiCatalogMetadataEntry e;
            e.package = textOr(ev, "package");
            e.version = textOr(ev, "version");
            e.display_name = textOr(ev, "display_name");
            e.description = textOr(ev, "description");
            e.category = textOr(ev, "category", "General");
            e.package_type = textOr(ev, "package_type", "module");
            e.icon_url = textOr(ev, "icon_url");
            e.main_qml = textOr(ev, "main_qml");
            e.repository_url = textOr(ev, "repository_url");
            e.repository_name = textOr(ev, "repository_name");
            e.size_bytes = uintOr(ev, "size_bytes", 0);
            e.release_date = textOr(ev, "release_date");
            e.claimed_signer_name = textOr(ev, "claimed_signer_name");
            e.claimed_signer_url = textOr(ev, "claimed_signer_url");
            if (const auto* vars = mapField(ev, "offered_variants"); vars && vars->kind() == cbor::Kind::Array) {
                for (const auto& v : vars->items()) {
                    if (v.kind() == cbor::Kind::Text) e.offered_variants.emplace_back(v.text_view());
                }
            }
            if (const auto* src = mapField(ev, "standalone_source"); src && src->kind() == cbor::Kind::Map) {
                e.standalone_source = decodeSource(*src);
            }
            out.entries.push_back(std::move(e));
        }
    }
    return out;
}

std::vector<std::uint8_t> encodeUiCatalogMetadataCbor(const UiCatalogMetadata& meta) {
    std::vector<cbor::Value> repos_arr;
    for (const auto& r : meta.repositories) {
        repos_arr.push_back(cbor::Value::map({
            {cbor::Value::text("url"), cbor::Value::text(r.url)},
            {cbor::Value::text("name"), cbor::Value::text(r.name)},
            {cbor::Value::text("display_name"), cbor::Value::text(r.display_name)},
            {cbor::Value::text("source_owner"), cbor::Value::text(r.source_owner)},
            {cbor::Value::text("source_repo"), cbor::Value::text(r.source_repo)},
            {cbor::Value::text("source_host"), cbor::Value::text(r.source_host)},
            {cbor::Value::text("is_default"), cbor::Value::boolean(r.is_default)},
            {cbor::Value::text("enabled"), cbor::Value::boolean(r.enabled)},
            {cbor::Value::text("reachable"), cbor::Value::boolean(r.reachable)},
        }));
    }
    std::vector<cbor::Value> entries_arr;
    for (const auto& e : meta.entries) {
        std::vector<cbor::Value> vars;
        for (const auto& v : e.offered_variants) vars.push_back(cbor::Value::text(v));
        std::vector<cbor::Entry> m = {
            {cbor::Value::text("package"), cbor::Value::text(e.package)},
            {cbor::Value::text("version"), cbor::Value::text(e.version)},
            {cbor::Value::text("display_name"), cbor::Value::text(e.display_name)},
            {cbor::Value::text("description"), cbor::Value::text(e.description)},
            {cbor::Value::text("category"), cbor::Value::text(e.category)},
            {cbor::Value::text("package_type"), cbor::Value::text(e.package_type)},
            {cbor::Value::text("icon_url"), cbor::Value::text(e.icon_url)},
            {cbor::Value::text("main_qml"), cbor::Value::text(e.main_qml)},
            {cbor::Value::text("repository_url"), cbor::Value::text(e.repository_url)},
            {cbor::Value::text("repository_name"), cbor::Value::text(e.repository_name)},
            {cbor::Value::text("size_bytes"), cbor::Value::uint(e.size_bytes)},
            {cbor::Value::text("release_date"), cbor::Value::text(e.release_date)},
            {cbor::Value::text("claimed_signer_name"), cbor::Value::text(e.claimed_signer_name)},
            {cbor::Value::text("claimed_signer_url"), cbor::Value::text(e.claimed_signer_url)},
            {cbor::Value::text("offered_variants"), cbor::Value::array(std::move(vars))},
        };
        if (e.standalone_source) {
            m.push_back({cbor::Value::text("standalone_source"), encodeSource(*e.standalone_source)});
        }
        entries_arr.push_back(cbor::Value::map(std::move(m)));
    }
    return cbor::encode(cbor::Value::map({
        {cbor::Value::text("format"), cbor::Value::text(meta.format)},
        {cbor::Value::text("sequence"), cbor::Value::uint(meta.sequence)},
        {cbor::Value::text("repositories"), cbor::Value::array(std::move(repos_arr))},
        {cbor::Value::text("entries"), cbor::Value::array(std::move(entries_arr))},
    }));
}

// ── RoutePackageManagerClient ───────────────────────────────────────────────

Result<std::vector<CatalogEntryRecord>> RoutePackageManagerClient::listPackages(
    std::string_view package_filter) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req;
    if (!package_filter.empty()) {
        req.push_back({cbor::Value::text("package"), cbor::Value::text(package_filter)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.list_packages", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);

    std::vector<CatalogEntryRecord> out;
    if (const auto* pkgs = mapField(*dec, "packages"); pkgs && pkgs->kind() == cbor::Kind::Array) {
        for (const auto& item : pkgs->items()) {
            if (item.kind() != cbor::Kind::Map) continue;
            CatalogEntryRecord rec;
            if (const auto* id = mapField(item, "identity"); id && id->kind() == cbor::Kind::Map) {
                rec.package = textOr(*id, "package");
                rec.version = textOr(*id, "version");
            }
            if (const auto* src = mapField(item, "source"); src && src->kind() == cbor::Kind::Map) {
                rec.source = decodeSource(*src);
            }
            out.push_back(std::move(rec));
        }
    }
    return out;
}

Result<std::vector<InstalledPackageInput>> RoutePackageManagerClient::listInstalledPackages(
    std::string_view package_filter) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req;
    if (!package_filter.empty()) {
        req.push_back({cbor::Value::text("package"), cbor::Value::text(package_filter)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.list_installed_packages", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);

    std::vector<InstalledPackageInput> out;
    if (const auto* pkgs = mapField(*dec, "packages"); pkgs && pkgs->kind() == cbor::Kind::Array) {
        for (const auto& item : pkgs->items()) {
            if (item.kind() != cbor::Kind::Map) continue;
            out.push_back(decodeInstalledRecord(item));
        }
    }
    return out;
}

Result<InspectResultRecord> RoutePackageManagerClient::inspectPackage(
    std::string_view package,
    std::string_view version,
    const std::optional<PackageSourceSpec>& source) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req;
    if (!package.empty()) req.push_back({cbor::Value::text("package"), cbor::Value::text(package)});
    if (!version.empty()) req.push_back({cbor::Value::text("version"), cbor::Value::text(version)});
    if (source) req.push_back({cbor::Value::text("source"), encodeSource(*source)});

    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.inspect_package", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);

    const auto* insp = mapField(*dec, "inspection");
    if (!insp || insp->kind() != cbor::Kind::Map) {
        return unexpected(modErr("inspect_package response missing 'inspection'"));
    }

    InspectResultRecord out;
    if (const auto* sig = mapField(*insp, "signer"); sig && sig->kind() == cbor::Kind::Map) {
        out.signing_profile = textOr(*sig, "profile");
        out.signer_public_key = bytesOr(*sig, "public_key");
    }
    if (const auto* mc = mapField(*insp, "manifest_commitment"); mc && mc->kind() == cbor::Kind::Map) {
        out.manifest_digest = hash::to_hex_lower(bytesOr(*mc, "value_root"));
    }
    if (const auto* mf = mapField(*insp, "manifest"); mf && mf->kind() == cbor::Kind::Map) {
        out.package = textOr(*mf, "package");
        out.version = textOr(*mf, "version");
        out.modules = decodeModules(mapField(*mf, "modules"));
        if (const auto* vars = mapField(*mf, "variants"); vars && vars->kind() == cbor::Kind::Array) {
            for (const auto& v : vars->items()) {
                if (v.kind() != cbor::Kind::Map) continue;
                const std::string vid = textOr(v, "id");
                if (!vid.empty()) out.offered_variants.push_back(vid);
                if (const auto* arts = mapField(v, "artifacts"); arts && arts->kind() == cbor::Kind::Array) {
                    for (const auto& a : arts->items()) {
                        if (a.kind() != cbor::Kind::Map) continue;
                        PackageArtifactInfo info;
                        info.id = textOr(a, "id");
                        info.kind = textOr(a, "kind");
                        info.path = textOr(a, "path");
                        info.blake3_hex = hash::to_hex_lower(bytesOr(a, "hash"));
                        out.artifacts.push_back(std::move(info));
                    }
                }
            }
        }
        if (const auto* deps = mapField(*mf, "dependencies"); deps && deps->kind() == cbor::Kind::Array) {
            for (const auto& d : deps->items()) {
                if (d.kind() != cbor::Kind::Map) continue;
                DependencyEntry de;
                de.name = textOr(d, "package");
                if (const auto* reqv = mapField(d, "requirement"); reqv && reqv->kind() == cbor::Kind::Map) {
                    const std::string kind = textOr(*reqv, "kind");
                    const std::string ver = textOr(*reqv, "version");
                    de.version_requirement = (kind == "exact" ? "=" : "^") + ver;
                }
                out.dependencies.push_back(std::move(de));
            }
        }
    }
    return out;
}

Result<InstalledPackageInput> RoutePackageManagerClient::installPackage(
    std::string_view package,
    std::string_view version,
    const std::optional<PackageSourceSpec>& source,
    std::string_view progress_key) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("package"), cbor::Value::text(package)},
    };
    if (!version.empty()) req.push_back({cbor::Value::text("version"), cbor::Value::text(version)});
    if (source) req.push_back({cbor::Value::text("source"), encodeSource(*source)});
    if (!progress_key.empty()) {
        req.push_back({cbor::Value::text("progress_key"), cbor::Value::text(progress_key)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.install_package", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);

    const auto* inst = mapField(*dec, "installed");
    if (!inst || inst->kind() != cbor::Kind::Map) {
        return unexpected(modErr("install_package response missing 'installed'"));
    }
    return decodeInstalledRecord(*inst);
}

Result<InstalledPackageInput> RoutePackageManagerClient::updatePackage(
    std::string_view package,
    std::string_view current_version,
    std::string_view target_version,
    const std::optional<PackageSourceSpec>& source,
    std::string_view progress_key) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("current"), cbor::Value::map({
            {cbor::Value::text("package"), cbor::Value::text(package)},
            {cbor::Value::text("version"), cbor::Value::text(current_version)},
        })},
    };
    if (!target_version.empty()) {
        req.push_back({cbor::Value::text("target_version"), cbor::Value::text(target_version)});
    }
    if (source) req.push_back({cbor::Value::text("source"), encodeSource(*source)});
    if (!progress_key.empty()) {
        req.push_back({cbor::Value::text("progress_key"), cbor::Value::text(progress_key)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.update_package", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);

    const auto* inst = mapField(*dec, "installed");
    if (!inst || inst->kind() != cbor::Kind::Map) {
        return unexpected(modErr("update_package response missing 'installed'"));
    }
    return decodeInstalledRecord(*inst);
}

Result<void> RoutePackageManagerClient::removePackage(
    std::string_view package,
    std::string_view version,
    std::string_view progress_key) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("logos_package_manager route not connected"));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("identity"), cbor::Value::map({
            {cbor::Value::text("package"), cbor::Value::text(package)},
            {cbor::Value::text("version"), cbor::Value::text(version)},
        })},
    };
    if (!progress_key.empty()) {
        req.push_back({cbor::Value::text("progress_key"), cbor::Value::text(progress_key)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp_bytes = route_->call_raw("logos.package_manager.remove_package", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (auto err = checkPmError(*dec)) return unexpected(*err);
    return {};
}

// ── RouteStorageFetchClient ─────────────────────────────────────────────────

Result<std::string> RouteStorageFetchClient::fetchReadiness() {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("storage_fetch route not connected"));
    auto bytes = cbor::encode(cbor::Value::map({}));
    auto resp_bytes = route_->call_raw("lcn.storage_fetch.fetch_readiness", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    return textOr(*dec, "readiness", "offline");
}

Result<std::uint64_t> RouteStorageFetchClient::statObject(std::span<const std::uint8_t> locator) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("storage_fetch route not connected"));
    auto bytes = cbor::encode(cbor::Value::map({
        {cbor::Value::text("object"), cbor::Value::bytes(locator)},
    }));
    auto resp_bytes = route_->call_raw("lcn.storage_fetch.stat_object", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (const auto* f = mapField(*dec, "failure"); f && f->kind() == cbor::Kind::Map) {
        return unexpected(modErr(textOr(*f, "code", "unavailable")));
    }
    return uintOr(*dec, "size", 0);
}

Result<std::vector<std::uint8_t>> RouteStorageFetchClient::readObject(
    std::span<const std::uint8_t> locator, std::uint64_t offset, std::uint32_t length) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("storage_fetch route not connected"));
    auto bytes = cbor::encode(cbor::Value::map({
        {cbor::Value::text("object"), cbor::Value::bytes(locator)},
        {cbor::Value::text("offset"), cbor::Value::uint(offset)},
        {cbor::Value::text("length"), cbor::Value::uint(length)},
    }));
    auto resp_bytes = route_->call_raw("lcn.storage_fetch.read_object", bytes);
    if (!resp_bytes) return unexpected(resp_bytes.error());
    auto dec = cbor::decode(*resp_bytes);
    if (!dec) return unexpected(modErr(dec.error().what));
    if (const auto* f = mapField(*dec, "failure"); f && f->kind() == cbor::Kind::Map) {
        return unexpected(modErr(textOr(*f, "code", "unavailable")));
    }
    return bytesOr(*dec, "data");
}

// ── RouteIntentsClient ──────────────────────────────────────────────────────

namespace {

Result<IntentConsentResult> parseIntentSubmit(const cbor::Value& dec) {
    if (const auto* f = mapField(dec, "failure"); f && f->kind() == cbor::Kind::Map) {
        return unexpected(modErr(textOr(*f, "code", "failed") + ": " + textOr(*f, "detail")));
    }
    IntentConsentResult out;
    out.handle = textOr(dec, "handle");
    out.receipt = textOr(dec, "receipt");
    const std::string state = textOr(dec, "state", "pending");
    out.approved = (state == "resolved");
    out.resolution = out.approved ? "approved" : state;
    return out;
}

}  // namespace

Result<IntentConsentResult> RouteIntentsClient::confirmInstall(
    std::string_view package_name,
    std::string_view version,
    std::string_view signer_kid,
    const std::vector<std::string>& requested_permissions,
    std::string_view summary) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("intents_module route not connected"));
    std::vector<cbor::Value> perms;
    for (const auto& p : requested_permissions) perms.push_back(cbor::Value::text(p));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("package_name"), cbor::Value::text(package_name)},
        {cbor::Value::text("version"), cbor::Value::text(version)},
        {cbor::Value::text("signer_kid"), cbor::Value::text(signer_kid.empty() ? std::string_view("unknown") : signer_kid)},
    };
    if (!perms.empty()) req.push_back({cbor::Value::text("requested_permissions"), cbor::Value::array(std::move(perms))});
    if (!summary.empty()) req.push_back({cbor::Value::text("summary"), cbor::Value::text(summary)});

    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp = route_->call_raw("intents.confirm_install", bytes);
    if (!resp) return unexpected(resp.error());
    auto dec = cbor::decode(*resp);
    if (!dec) return unexpected(modErr(dec.error().what));
    return parseIntentSubmit(*dec);
}

Result<IntentConsentResult> RouteIntentsClient::confirmUpgrade(
    std::string_view package_name,
    std::string_view from_version,
    std::string_view to_version,
    std::string_view signer_kid,
    const std::vector<std::string>& added_permissions,
    std::string_view summary) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("intents_module route not connected"));
    std::vector<cbor::Value> perms;
    for (const auto& p : added_permissions) perms.push_back(cbor::Value::text(p));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("package_name"), cbor::Value::text(package_name)},
        {cbor::Value::text("from_version"), cbor::Value::text(from_version)},
        {cbor::Value::text("to_version"), cbor::Value::text(to_version)},
        {cbor::Value::text("signer_kid"), cbor::Value::text(signer_kid.empty() ? std::string_view("unknown") : signer_kid)},
    };
    if (!perms.empty()) req.push_back({cbor::Value::text("added_permissions"), cbor::Value::array(std::move(perms))});
    if (!summary.empty()) req.push_back({cbor::Value::text("summary"), cbor::Value::text(summary)});

    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp = route_->call_raw("intents.confirm_upgrade", bytes);
    if (!resp) return unexpected(resp.error());
    auto dec = cbor::decode(*resp);
    if (!dec) return unexpected(modErr(dec.error().what));
    return parseIntentSubmit(*dec);
}

Result<IntentConsentResult> RouteIntentsClient::confirmUninstall(
    std::string_view package_name,
    std::string_view version,
    std::string_view summary) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("intents_module route not connected"));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("package_name"), cbor::Value::text(package_name)},
        {cbor::Value::text("version"), cbor::Value::text(version)},
    };
    if (!summary.empty()) req.push_back({cbor::Value::text("summary"), cbor::Value::text(summary)});

    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp = route_->call_raw("intents.confirm_uninstall", bytes);
    if (!resp) return unexpected(resp.error());
    auto dec = cbor::decode(*resp);
    if (!dec) return unexpected(modErr(dec.error().what));
    return parseIntentSubmit(*dec);
}

Result<IntentConsentResult> RouteIntentsClient::invokeIntent(
    std::string_view intent,
    std::span<const std::uint8_t> params_cbor,
    std::string_view target_provider) {
    (void)timeout_ms_;
    if (!route_) return unexpected(notReadyErr("intents_module route not connected"));
    std::vector<cbor::Entry> req = {
        {cbor::Value::text("intent"), cbor::Value::text(intent)},
    };
    if (!params_cbor.empty()) {
        req.push_back({cbor::Value::text("params_cbor"), cbor::Value::bytes(params_cbor)});
    }
    if (!target_provider.empty()) {
        req.push_back({cbor::Value::text("target_provider"), cbor::Value::text(target_provider)});
    }
    auto bytes = cbor::encode(cbor::Value::map(std::move(req)));
    auto resp = route_->call_raw("intents.invoke_intent", bytes);
    if (!resp) return unexpected(resp.error());
    auto dec = cbor::decode(*resp);
    if (!dec) return unexpected(modErr(dec.error().what));
    return parseIntentSubmit(*dec);
}

// ── CatalogClient ───────────────────────────────────────────────────────────

Result<void> CatalogClient::refresh(IPackageManagerClient& pm,
                                    IStorageFetchClient* storage_fetch,
                                    std::span<const std::uint8_t> ui_catalog_locator) {
    auto installed = pm.listInstalledPackages();
    if (!installed) return unexpected(installed.error());

    auto available = pm.listPackages();
    if (!available) return unexpected(available.error());

    std::optional<UiCatalogMetadata> ui_meta;
    if (storage_fetch && !ui_catalog_locator.empty()) {
        if (auto sz = storage_fetch->statObject(ui_catalog_locator); sz && *sz > 0 && *sz <= 16u * 1024u * 1024u) {
            std::vector<std::uint8_t> buf;
            buf.reserve(static_cast<std::size_t>(*sz));
            std::uint64_t offset = 0;
            bool ok = true;
            while (offset < *sz) {
                const auto chunk_len = static_cast<std::uint32_t>(std::min<std::uint64_t>(262144u, *sz - offset));
                auto chunk = storage_fetch->readObject(ui_catalog_locator, offset, chunk_len);
                if (!chunk || chunk->empty()) {
                    ok = false;
                    break;
                }
                buf.insert(buf.end(), chunk->begin(), chunk->end());
                offset += chunk->size();
            }
            if (ok) {
                ui_meta = parseUiCatalogMetadataCbor(buf);
            }
        }
    }

    rebuildRows(*available, *installed, ui_meta);
    return {};
}

void CatalogClient::rebuildRows(const std::vector<CatalogEntryRecord>& catalog_entries,
                                const std::vector<InstalledPackageInput>& installed_packages,
                                const std::optional<UiCatalogMetadata>& ui_meta) {
    installed_by_name_.clear();
    for (const auto& inst : installed_packages) {
        installed_by_name_[inst.name] = inst;
    }

    repositories_.clear();
    std::map<std::string, UiCatalogMetadataEntry> meta_by_key;
    if (ui_meta) {
        repositories_ = ui_meta->repositories;
        for (const auto& e : ui_meta->entries) {
            meta_by_key[e.package + "@" + e.version] = e;
            if (!meta_by_key.contains(e.package)) {
                meta_by_key[e.package] = e;
            }
        }
    }

    std::map<std::string, CatalogPackageInput> grouped;
    for (const auto& entry : catalog_entries) {
        std::string repo_url;
        std::string repo_name;
        const UiCatalogMetadataEntry* m = nullptr;
        if (auto it = meta_by_key.find(entry.package + "@" + entry.version); it != meta_by_key.end()) {
            m = &it->second;
        } else if (auto it2 = meta_by_key.find(entry.package); it2 != meta_by_key.end()) {
            m = &it2->second;
        }
        if (m) {
            repo_url = m->repository_url;
            repo_name = m->repository_name;
        } else {
            repo_name = entry.source.storage.empty() ? "catalog" : entry.source.storage;
        }

        const std::string key = entry.package + "\x01" + repo_url;
        auto& cat = grouped[key];
        if (cat.name.empty()) {
            cat.name = entry.package;
            cat.module_name = entry.package;
            cat.display_name = (m && !m->display_name.empty()) ? m->display_name : entry.package;
            cat.description = m ? m->description : std::string{};
            cat.category = (m && !m->category.empty()) ? m->category : "General";
            cat.package_type = (m && !m->package_type.empty()) ? m->package_type : "module";
            cat.icon_url = m ? m->icon_url : std::string{};
            cat.main_qml = m ? m->main_qml : std::string{};
            cat.repository_url = repo_url;
            cat.repository_name = repo_name;
        }

        PackageVersionInfo vi;
        vi.version = entry.version;
        vi.source_kind = entry.source.kind;
        vi.source_storage = entry.source.storage;
        vi.source_object = entry.source.object;
        if (m) {
            vi.size_bytes = m->size_bytes;
            vi.release_date = m->release_date;
            vi.claimed_signer_name = m->claimed_signer_name;
            vi.claimed_signer_url = m->claimed_signer_url;
            vi.offered_variants = m->offered_variants;
        }
        cat.versions.push_back(std::move(vi));
    }

    if (ui_meta) {
        for (const auto& e : ui_meta->entries) {
            if (!e.standalone_source) continue;
            const std::string key = e.package + "\x01" + e.repository_url;
            auto& cat = grouped[key];
            if (cat.name.empty()) {
                cat.name = e.package;
                cat.module_name = e.package;
                cat.display_name = e.display_name.empty() ? e.package : e.display_name;
                cat.description = e.description;
                cat.category = e.category.empty() ? "General" : e.category;
                cat.package_type = e.package_type.empty() ? "module" : e.package_type;
                cat.icon_url = e.icon_url;
                cat.main_qml = e.main_qml;
                cat.repository_url = e.repository_url;
                cat.repository_name = e.repository_name;
            }
            const bool already = std::any_of(cat.versions.begin(), cat.versions.end(),
                                             [&](const PackageVersionInfo& v) { return v.version == e.version; });
            if (!already) {
                PackageVersionInfo vi;
                vi.version = e.version;
                vi.source_kind = e.standalone_source->kind;
                vi.source_storage = e.standalone_source->storage;
                vi.source_object = e.standalone_source->object;
                vi.size_bytes = e.size_bytes;
                vi.release_date = e.release_date;
                vi.claimed_signer_name = e.claimed_signer_name;
                vi.claimed_signer_url = e.claimed_signer_url;
                vi.offered_variants = e.offered_variants;
                cat.versions.push_back(std::move(vi));
            }
        }
    }

    rows_.clear();
    std::set<std::string> seen_catalog_names;
    for (auto& [_, cat] : grouped) {
        std::sort(cat.versions.begin(), cat.versions.end(),
                  [](const PackageVersionInfo& a, const PackageVersionInfo& b) {
                      return versionCompare(a.version, b.version) > 0;
                  });
        seen_catalog_names.insert(cat.name);
        auto row = buildPackageRow(cat, installed_by_name_, valid_variants_);
        if (trust_loaded_ && row.is_installed) {
            if (auto it = installed_by_name_.find(row.name); it != installed_by_name_.end()) {
                const auto tp = trust::fromInstalledPackage(
                    it->second.name, it->second.version, it->second.install_type,
                    it->second.signer_profile, it->second.signer_kid,
                    it->second.signer_public_key, it->second.manifest_digest, trust_doc_);
                row.trust_status = trust::statusName(tp.status);
            }
        }
        rows_.push_back(std::move(row));
    }

    for (const auto& [name, inst] : installed_by_name_) {
        if (seen_catalog_names.contains(name)) continue;
        auto row = buildLocalPackageRow(inst);
        if (trust_loaded_) {
            const auto tp = trust::fromInstalledPackage(
                inst.name, inst.version, inst.install_type, inst.signer_profile,
                inst.signer_kid, inst.signer_public_key, inst.manifest_digest, trust_doc_);
            row.trust_status = trust::statusName(tp.status);
        }
        rows_.push_back(std::move(row));
    }
}

const PackageRowData* CatalogClient::findRow(std::string_view name, std::string_view repository_url) const {
    for (const auto& r : rows_) {
        if (r.name == name && (repository_url.empty() || r.repository_url == repository_url)) {
            return &r;
        }
    }
    return nullptr;
}

PackageRowData* CatalogClient::findMutableRow(std::string_view name, std::string_view repository_url) {
    for (auto& r : rows_) {
        if (r.name == name && (repository_url.empty() || r.repository_url == repository_url)) {
            return &r;
        }
    }
    return nullptr;
}

void CatalogClient::applyProgress(const InstallProgress& progress) {
    for (auto& row : rows_) {
        if (!progress.has(row.name) || !progress.belongsTo(row.name, row.repository_url)) {
            row.install_stage = InstallStage::None;
            row.download_received = 0;
            row.download_total = 0;
            row.error_message.clear();
            continue;
        }
        row.install_stage = progress.stage(row.name);
        row.download_received = progress.downloadReceived(row.name);
        row.download_total = progress.downloadTotal(row.name);
        row.download_transport = progress.downloadTransport(row.name);
        row.download_fell_back = progress.downloadFellBack(row.name);
        row.error_message = progress.error(row.name);
        if (progress.isInFlight(row.name)) {
            row.install_status = InstallStatus::Installing;
            row.row_action = RowAction::NoOp;
        } else if (row.install_stage == InstallStage::Failed) {
            row.install_status = InstallStatus::Failed;
            row.row_action = RowAction::Retry;
        }
    }
}

// ── Installer ───────────────────────────────────────────────────────────────

std::string Installer::nextProgressKey(std::string_view package_name) {
    ++seq_;
    std::string key = "op-" + std::to_string(seq_) + "-" + std::string(package_name);
    if (key.size() > 128) key.resize(128);
    key_to_package_[key] = std::string(package_name);
    return key;
}

Result<ConsentPresentation> Installer::verifyPackage(
    std::string_view package_name,
    std::string_view version,
    const std::optional<PackageSourceSpec>& source,
    std::string_view from_version) {
    auto insp = pm_.inspectPackage(package_name, version, source);
    if (!insp) return unexpected(insp.error());

    const trust::TrustDocument empty_doc;
    const trust::TrustDocument& doc = trust_doc_ ? *trust_doc_ : empty_doc;
    const auto pkg = trust::fromVerifiedPackage(
        insp->package.empty() ? package_name : std::string_view(insp->package),
        insp->version.empty() ? version : std::string_view(insp->version),
        insp->signing_profile.empty() ? trust::kSigningProfileSlhDsa192s : std::string_view(insp->signing_profile),
        insp->signer_kid,
        insp->signer_public_key,
        insp->manifest_digest,
        true,
        doc);

    std::string disp = insp->app_meta ? insp->app_meta->display_name : std::string{};
    std::string desc = insp->app_meta ? insp->app_meta->description : std::string{};
    return buildConsentPresentation(pkg, insp->modules, doc, from_version, disp, desc);
}

OperationOutcome Installer::installPackage(
    std::string_view package_name,
    std::string_view version,
    std::string_view repository_url,
    const std::optional<PackageSourceSpec>& explicit_source,
    bool skip_consent) {
    OperationOutcome out;
    out.package_name = std::string(package_name);

    auto verified = verifyPackage(package_name, version, explicit_source);
    if (!verified) {
        const std::string msg = failMsg(verified.error());
        progress_.markFailed(package_name, msg, repository_url);
        out.outcome = InstallOutcome::Failed;
        out.error = msg;
        return out;
    }
    out.consent = *verified;
    if (verified->authenticated.blocked) {
        out.outcome = InstallOutcome::Failed;
        out.error = "Package blocked by trust policy";
        progress_.markFailed(package_name, out.error, repository_url);
        return out;
    }

    if (!skip_consent && intents_) {
        std::vector<std::string> perms;
        for (const auto& p : verified->authenticated.permissions) {
            perms.push_back(p.permission_id);
        }
        auto consent_res = intents_->confirmInstall(
            verified->authenticated.package_name,
            verified->authenticated.version,
            verified->authenticated.signer_kid.empty()
                ? verified->authenticated.signer_fingerprint
                : verified->authenticated.signer_kid,
            perms,
            verified->untrusted_claims.claimed_description);
        if (!consent_res) {
            const std::string msg = failMsg(consent_res.error());
            out.outcome = InstallOutcome::Failed;
            out.error = msg;
            progress_.markFailed(package_name, msg, repository_url);
            return out;
        }
        if (!consent_res->approved) {
            out.outcome = (consent_res->resolution == "cancelled" || consent_res->resolution == "denied")
                ? InstallOutcome::Cancelled
                : InstallOutcome::Failed;
            out.error = consent_res->error_message;
            return out;
        }
    }

    const std::string key = nextProgressKey(package_name);
    progress_.begin(package_name, verified->authenticated.version,
                    verified->authenticated.manifest_digest, package_name, repository_url);
    progress_.setStage(package_name, InstallStage::Installing);

    auto inst = pm_.installPackage(package_name, version, explicit_source, key);
    if (!inst) {
        const std::string msg = failMsg(inst.error());
        progress_.fail(package_name, msg);
        out.outcome = InstallOutcome::Failed;
        out.error = msg;
        return out;
    }

    progress_.finish(package_name);
    out.outcome = InstallOutcome::Done;
    out.installed = std::move(*inst);
    return out;
}

OperationOutcome Installer::updatePackage(
    std::string_view package_name,
    std::string_view current_version,
    std::string_view target_version,
    std::string_view repository_url,
    const std::optional<PackageSourceSpec>& explicit_source,
    bool skip_consent) {
    OperationOutcome out;
    out.package_name = std::string(package_name);

    auto verified = verifyPackage(package_name, target_version, explicit_source, current_version);
    if (!verified) {
        const std::string msg = failMsg(verified.error());
        progress_.markFailed(package_name, msg, repository_url);
        out.outcome = InstallOutcome::Failed;
        out.error = msg;
        return out;
    }
    out.consent = *verified;
    if (verified->authenticated.blocked) {
        out.outcome = InstallOutcome::Failed;
        out.error = "Package update blocked by trust policy";
        progress_.markFailed(package_name, out.error, repository_url);
        return out;
    }

    if (!skip_consent && intents_) {
        std::vector<std::string> perms;
        for (const auto& p : verified->authenticated.permissions) {
            perms.push_back(p.permission_id);
        }
        auto consent_res = intents_->confirmUpgrade(
            verified->authenticated.package_name,
            current_version,
            verified->authenticated.version,
            verified->authenticated.signer_kid.empty()
                ? verified->authenticated.signer_fingerprint
                : verified->authenticated.signer_kid,
            perms,
            verified->untrusted_claims.claimed_description);
        if (!consent_res) {
            const std::string msg = failMsg(consent_res.error());
            out.outcome = InstallOutcome::Failed;
            out.error = msg;
            progress_.markFailed(package_name, msg, repository_url);
            return out;
        }
        if (!consent_res->approved) {
            out.outcome = (consent_res->resolution == "cancelled" || consent_res->resolution == "denied")
                ? InstallOutcome::Cancelled
                : InstallOutcome::Failed;
            out.error = consent_res->error_message;
            return out;
        }
    }

    const std::string key = nextProgressKey(package_name);
    progress_.begin(package_name, verified->authenticated.version,
                    verified->authenticated.manifest_digest, package_name, repository_url);
    progress_.setStage(package_name, InstallStage::Installing);

    auto inst = pm_.updatePackage(package_name, current_version, target_version, explicit_source, key);
    if (!inst) {
        const std::string msg = failMsg(inst.error());
        progress_.fail(package_name, msg);
        out.outcome = InstallOutcome::Failed;
        out.error = msg;
        return out;
    }

    progress_.finish(package_name);
    out.outcome = InstallOutcome::Done;
    out.installed = std::move(*inst);
    return out;
}

OperationOutcome Installer::uninstallPackage(
    std::string_view package_name,
    std::string_view installed_version,
    bool skip_consent) {
    OperationOutcome out;
    out.package_name = std::string(package_name);

    if (!skip_consent && intents_) {
        auto consent_res = intents_->confirmUninstall(package_name, installed_version, {});
        if (!consent_res) {
            out.outcome = InstallOutcome::Failed;
            out.error = failMsg(consent_res.error());
            return out;
        }
        if (!consent_res->approved) {
            out.outcome = (consent_res->resolution == "cancelled" || consent_res->resolution == "denied")
                ? InstallOutcome::Cancelled
                : InstallOutcome::Failed;
            out.error = consent_res->error_message;
            return out;
        }
    }

    const std::uint64_t owner = ++seq_;
    const std::string key = nextProgressKey(package_name);
    progress_.markRemoval(package_name, InstallStage::Uninstalling, owner);

    auto rem = pm_.removePackage(package_name, installed_version, key);
    if (!rem) {
        const std::string msg = failMsg(rem.error());
        progress_.clearRemoval(package_name, owner);
        progress_.markFailed(package_name, msg);
        out.outcome = InstallOutcome::Failed;
        out.error = msg;
        return out;
    }

    progress_.clearRemoval(package_name, owner);
    out.outcome = InstallOutcome::Done;
    return out;
}

void Installer::handleOperationProgress(std::string_view progress_key,
                                        std::string_view phase,
                                        std::uint64_t bytes_completed,
                                        std::uint64_t bytes_total) {
    auto it = key_to_package_.find(std::string(progress_key));
    if (it == key_to_package_.end()) return;
    const std::string& pkg = it->second;
    const InstallStage st = stageFromPmPhase(phase);
    if (st == InstallStage::Downloading) {
        progress_.setDownloadProgress(pkg, bytes_completed, bytes_total);
    } else if (st != InstallStage::None) {
        progress_.setStage(pkg, st);
    }
}

}  // namespace logos::installer
