#include <logos/installer/core/Installer.hpp>
#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/RowState.hpp>

#include <algorithm>
#include <fstream>
#include <set>
#include <string_view>
#include <utility>

namespace logos::installer {

namespace {

namespace cbor = ::logos::sdk::cbor;
using ::logos::sdk::ErrorCode;
using ::logos::sdk::Failure;
using ::logos::sdk::Result;
using ::logos::sdk::unexpected;

Failure modErr(std::string msg) { return Failure(ErrorCode::Module, std::move(msg)); }
Failure notReadyErr(std::string msg) { return Failure(ErrorCode::NotReady, std::move(msg)); }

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

std::vector<std::string> inspectionKey(std::string_view name, const PackageVersionInfo& v) {
    return {std::string(name), v.version, v.source_storage, std::string(v.source_object.begin(), v.source_object.end())};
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

namespace {

constexpr std::uint64_t kMaxUiCatalogBytes = 16u * 1024u * 1024u;

std::string errorCodeName(ErrorCode c) {
    switch (c) {
        case ErrorCode::Ok: return "ok";
        case ErrorCode::MethodNotFound: return "method-not-found";
        case ErrorCode::InvalidParams: return "invalid-params";
        case ErrorCode::Module: return "module";
        case ErrorCode::NotAuthorised: return "not-authorised";
        case ErrorCode::Transport: return "transport";
        case ErrorCode::Timeout: return "timeout";
        case ErrorCode::VersionMismatch: return "version-mismatch";
        case ErrorCode::NotReady: return "not-ready";
        case ErrorCode::Cancelled: return "cancelled";
    }
    return "module";
}

void noteFetchFailure(CatalogClient::CatalogRead& status, const FetchFailure& f) {
    status.state = f.code == "not-ready" ? CatalogClient::CatalogRead::State::NotReady
                                         : CatalogClient::CatalogRead::State::Failed;
    status.code = f.code;
    status.detail = f.detail;
}

void noteRouteFailure(CatalogClient::CatalogRead& status, const Failure& f) {
    status.state = CatalogClient::CatalogRead::State::Failed;
    status.code = errorCodeName(f.code);
    status.detail = f.message.value_or("");
}

// Reads the UI catalog metadata at `locator`, once: a failure is reported as the provider gave it and
// never retried here (a `not-ready` answer means "catalog not available yet", try later).
std::optional<UiCatalogMetadata> readUiCatalog(IStorageFetchClient& fetch,
                                               std::span<const std::uint8_t> locator,
                                               CatalogClient::CatalogRead& status) {
    auto stat = fetch.statObject(locator);
    if (!stat) {
        noteRouteFailure(status, stat.error());
        return std::nullopt;
    }
    if (stat->failure) {
        noteFetchFailure(status, *stat->failure);
        return std::nullopt;
    }
    if (stat->size == 0 || stat->size > kMaxUiCatalogBytes) {
        status.state = CatalogClient::CatalogRead::State::Failed;
        status.code = "invalid-catalog";
        status.detail = "the catalog is empty or larger than 16 MiB";
        return std::nullopt;
    }
    std::vector<std::uint8_t> buf;
    buf.reserve(static_cast<std::size_t>(stat->size));
    std::uint64_t offset = 0;
    while (offset < stat->size) {
        const auto chunk_len = static_cast<std::uint32_t>(std::min<std::uint64_t>(262144u, stat->size - offset));
        auto chunk = fetch.readObject(locator, offset, chunk_len);
        if (!chunk) {
            noteRouteFailure(status, chunk.error());
            return std::nullopt;
        }
        if (chunk->failure) {
            noteFetchFailure(status, *chunk->failure);
            return std::nullopt;
        }
        if (chunk->data.empty()) {
            status.state = CatalogClient::CatalogRead::State::Failed;
            status.code = "invalid-catalog";
            status.detail = "the catalog ended before its stated size";
            return std::nullopt;
        }
        buf.insert(buf.end(), chunk->data.begin(), chunk->data.end());
        offset += chunk->data.size();
    }
    std::string error;
    auto meta = parseUiCatalogMetadataCbor(buf, &error);
    if (!meta) {
        status.state = CatalogClient::CatalogRead::State::Failed;
        status.code = "invalid-catalog";
        status.detail = error;
        return std::nullopt;
    }
    status.state = CatalogClient::CatalogRead::State::Ok;
    return meta;
}

}  // namespace

// ── CatalogClient ───────────────────────────────────────────────────────────

Result<void> CatalogClient::refresh(IPackageManagerClient& pm,
                                    IStorageFetchClient* storage_fetch,
                                    std::span<const std::uint8_t> ui_catalog_locator) {
    auto installed = pm.listInstalledPackages();
    if (!installed) return unexpected(installed.error());

    auto available = pm.listPackages();
    if (!available) return unexpected(available.error());

    catalog_read_ = CatalogRead{};
    std::optional<UiCatalogMetadata> ui_meta;
    if (storage_fetch && !ui_catalog_locator.empty()) {
        ui_meta = readUiCatalog(*storage_fetch, ui_catalog_locator, catalog_read_);
    }

    rebuildRows(*available, *installed, ui_meta);
    return {};
}

void CatalogClient::noteInspection(std::string_view name, std::string_view version,
                                   const std::optional<Failure>& refused) {
    const bool nothing = refused && refused->code == ErrorCode::Module &&
                         refused->message.value_or("").starts_with("incompatible-platform");
    if (refused && !nothing) return;
    for (auto& row : rows_) {
        for (std::uint32_t i = 0; row.name == name && i < row.available_versions.size(); ++i) {
            auto& v = row.available_versions[i];
            if (v.version != version || v.nothing_here == nothing) continue;
            v.nothing_here = nothing;
            if (nothing) nothing_here_.insert(inspectionKey(name, v));
            else nothing_here_.erase(inspectionKey(name, v));
            if (row.selected_version_index == i) selectVersion(row, i);
        }
    }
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
    std::set<std::vector<std::string>> nothing_here;
    for (auto& [_, cat] : grouped) {
        for (auto& v : cat.versions) {
            const auto key = inspectionKey(cat.name, v);
            v.nothing_here = nothing_here_.contains(key);
            if (v.nothing_here) nothing_here.insert(key);
        }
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
    nothing_here_ = std::move(nothing_here);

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

// ── PackageRequester ────────────────────────────────────────────────────────

// [Fable condition 4; G1045] A backend's own check, before anything is asked or read. The binding named
// `local` is managed mode's name for the store on this machine; a deployment names its bindings, so the guard
// that counts is the shell's. This one refuses what is plainly a file: that binding, a `file:` URL, a Nix store
// path.
std::string addressRefusal(const PackageSourceSpec& source) {
    if (source.kind != "lgx") return "only an lgx source can be requested";
    if (source.storage.empty() || source.object.empty()) return "an lgx source names its storage and object";
    if (source.storage == "local") return "a source is an address, never a file on this machine";
    const std::string_view object(reinterpret_cast<const char*>(source.object.data()), source.object.size());
    if (object.starts_with("file:")) return "a source is an address, never a file on this machine";
    if (object.starts_with("/nix/store/")) return "a source is an address, never a file on this machine";
    return {};
}

namespace {

std::optional<LgxAddress> addressOf(const std::optional<PackageSourceSpec>& source) {
    if (!source) return std::nullopt;
    return LgxAddress{source->storage, source->object};
}

// The intents error code when intents_module answered with a failure (`records::intentsFailure`: a Module
// failure, "<code>" or "<code>: <detail>"); none for a call that got no answer.
std::optional<std::string> intentsAnswerCode(const Failure& f) {
    if (f.code != ErrorCode::Module) return std::nullopt;
    const std::string msg = f.message.value_or("");
    const std::string code = msg.substr(0, msg.find(':'));
    static const char* const kCodes[] = {"already-claimed", "bad-request", "cancelled",     "failed",
                                         "not-declared",    "rate-limited", "timeout",      "unauthorised",
                                         "unavailable",     "unknown-handle"};
    for (const char* c : kCodes) {
        if (code == c) return code;
    }
    return std::nullopt;
}

Failure noIntents() {
    return Failure(ErrorCode::NotReady, "intents_module is not connected: a request needs the person's consent");
}

}  // namespace

Result<ConsentPresentation> PackageRequester::verifyPackage(std::string_view package_name,
                                                            std::string_view version,
                                                            const std::optional<PackageSourceSpec>& source,
                                                            std::string_view from_version) {
    // [Fable F4] A view's source is checked here too, before the inspection reads it.
    if (source) {
        if (auto why = addressRefusal(*source); !why.empty()) return unexpected(Failure(ErrorCode::InvalidParams, why));
    }
    if (!pm_) return unexpected(notReadyErr("logos_package_manager is not connected"));
    auto insp = pm_->inspectPackage(package_name, version, source);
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

Result<PendingRequest> PackageRequester::remember(PendingRequest req, Result<IntentTicket> ticket) {
    if (!ticket) return unexpected(std::move(ticket).error());
    req.handle = ticket->handle;
    std::lock_guard<std::mutex> lock(mu_);
    held_[ticket->handle] = Held{req, ticket->receipt};
    return req;
}

Result<PendingRequest> PackageRequester::requestInstall(std::string_view package_name,
                                                        std::string_view version,
                                                        const std::optional<PackageSourceSpec>& source) {
    if (!intents_) return unexpected(noIntents());
    if (source) {
        if (auto why = addressRefusal(*source); !why.empty()) return unexpected(Failure(ErrorCode::InvalidParams, why));
    }
    auto verified = verifyPackage(package_name, version, source);
    if (!verified) return unexpected(verified.error());
    if (verified->authenticated.blocked) return unexpected(modErr("trust-blocked: the trust policy blocks this package"));

    InstallRequestFields f;
    f.package_name = verified->authenticated.package_name;
    f.version = verified->authenticated.version;
    f.signer_kid = verified->authenticated.signer_kid.empty() ? verified->authenticated.signer_fingerprint
                                                              : verified->authenticated.signer_kid;
    for (const auto& p : verified->authenticated.permissions) f.requested_permissions.push_back(p.permission_id);
    f.summary = verified->untrusted_claims.claimed_description;
    f.source = addressOf(source);
    PendingRequest req{PendingRequest::Kind::Install, {}, f.package_name, f.version};
    return remember(std::move(req), intents_->confirmInstall(f));
}

Result<PendingRequest> PackageRequester::requestUpgrade(std::string_view package_name,
                                                        std::string_view from_version,
                                                        std::string_view to_version,
                                                        const std::optional<PackageSourceSpec>& source) {
    if (!intents_) return unexpected(noIntents());
    if (source) {
        if (auto why = addressRefusal(*source); !why.empty()) return unexpected(Failure(ErrorCode::InvalidParams, why));
    }
    auto verified = verifyPackage(package_name, to_version, source, from_version);
    if (!verified) return unexpected(verified.error());
    if (verified->authenticated.blocked) return unexpected(modErr("trust-blocked: the trust policy blocks this package"));

    UpgradeRequestFields f;
    f.package_name = verified->authenticated.package_name;
    f.from_version = std::string(from_version);
    f.to_version = verified->authenticated.version;
    f.signer_kid = verified->authenticated.signer_kid.empty() ? verified->authenticated.signer_fingerprint
                                                              : verified->authenticated.signer_kid;
    // The permissions the target asks that the installed version did not.
    std::set<std::pair<std::string, std::string>> had;
    if (auto installed = pm_->listInstalledPackages(package_name)) {
        for (const auto& inst : *installed) {
            if (inst.name != package_name || inst.version != from_version) continue;
            for (const auto& p : extractPackagePermissions(inst.modules)) had.insert({p.permission_id, p.normalized_scope});
        }
    }
    for (const auto& p : verified->authenticated.permissions) {
        if (!had.contains({p.permission_id, p.normalized_scope})) f.added_permissions.push_back(p.permission_id);
    }
    f.summary = verified->untrusted_claims.claimed_description;
    f.source = addressOf(source);
    PendingRequest req{PendingRequest::Kind::Upgrade, {}, f.package_name, f.to_version};
    return remember(std::move(req), intents_->confirmUpgrade(f));
}

Result<PendingRequest> PackageRequester::requestUninstall(std::string_view package_name, std::string_view version) {
    if (!intents_) return unexpected(noIntents());
    UninstallRequestFields f{std::string(package_name), std::string(version), {}};
    PendingRequest req{PendingRequest::Kind::Uninstall, {}, f.package_name, f.version};
    return remember(std::move(req), intents_->confirmUninstall(f));
}

Result<PendingRequest> PackageRequester::requestIntent(std::string_view intent,
                                                       std::span<const std::uint8_t> params_cbor,
                                                       std::string_view target_provider) {
    if (!intents_) return unexpected(noIntents());
    PendingRequest req{PendingRequest::Kind::Intent, {}, {}, {}};
    return remember(std::move(req), intents_->invokeIntent(intent, params_cbor, target_provider));
}

std::optional<SettledRequest> PackageRequester::settle(std::string_view handle) {
    if (!intents_) return std::nullopt;
    Held held;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = held_.find(std::string(handle));
        if (it == held_.end()) return std::nullopt;
        held = it->second;
    }
    auto outcome = intents_->getIntentResult(held.request.handle, held.receipt);
    if (!outcome) {
        // Only a handle intents_module no longer knows ends the request; the intents client stops asking on the
        // same answer and no other (intent_poll.hpp). Anything else, no answer or another failure, tells
        // nothing of the request's outcome: still held, asked about again. [Fable F2] An unknown handle (a
        // restart cancels every waiting intent; a settled result is kept 10 minutes) is an outcome not known,
        // never "failed": the person may have approved, and the shell may have carried it out.
        const auto code = intentsAnswerCode(outcome.error());
        if (code != "unknown-handle") return std::nullopt;
        std::lock_guard<std::mutex> lock(mu_);
        held_.erase(held.request.handle);
        IntentOutcomeRecord rec;
        rec.resolved = true;
        rec.resolution = "unknown";
        rec.error_code = *code;
        rec.error_message = "intents_module no longer knows this request; what was done is not known";
        return SettledRequest{held.request, rec};
    }
    if (!outcome->resolved) return std::nullopt;
    {
        std::lock_guard<std::mutex> lock(mu_);
        held_.erase(held.request.handle);
    }
    return SettledRequest{held.request, std::move(*outcome)};
}

std::vector<SettledRequest> PackageRequester::settleAll() {
    std::vector<SettledRequest> out;
    for (const auto& p : pending()) {
        if (auto s = settle(p.handle)) out.push_back(std::move(*s));
    }
    return out;
}

Result<bool> PackageRequester::cancel(std::string_view handle) {
    if (!intents_) return unexpected(noIntents());
    Held held;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = held_.find(std::string(handle));
        if (it == held_.end()) return unexpected(Failure(ErrorCode::InvalidParams, "no such request"));
        held = it->second;
    }
    return intents_->cancelIntent(held.request.handle, held.receipt);
}

std::vector<PendingRequest> PackageRequester::pending() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<PendingRequest> out;
    out.reserve(held_.size());
    for (const auto& [_, h] : held_) out.push_back(h.request);
    return out;
}

std::optional<PendingRequest> PackageRequester::pendingFor(std::string_view package_name) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& [_, h] : held_) {
        if (!h.request.package_name.empty() && h.request.package_name == package_name) return h.request;
    }
    return std::nullopt;
}

}  // namespace logos::installer
