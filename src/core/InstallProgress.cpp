#include <logos/installer/core/InstallProgress.hpp>

#include <algorithm>

namespace logos::installer {

namespace {

bool isInFlightStage(InstallStage s) noexcept {
    return s == InstallStage::Downloading || s == InstallStage::Downloaded
        || s == InstallStage::Queued || s == InstallStage::Installing;
}

bool isRemovalStage(InstallStage s) noexcept {
    return s == InstallStage::UninstallQueued || s == InstallStage::Uninstalling;
}

}  // namespace

const InstallProgress::Entry* InstallProgress::find(std::string_view name) const {
    auto it = ops_.find(name);
    return it != ops_.end() ? &it->second : nullptr;
}

InstallProgress::Entry* InstallProgress::find(std::string_view name) {
    auto it = ops_.find(name);
    return it != ops_.end() ? &it->second : nullptr;
}

bool InstallProgress::has(std::string_view name) const {
    return find(name) != nullptr;
}

bool InstallProgress::belongsTo(std::string_view name, std::string_view repository_url) const {
    const Entry* e = find(name);
    if (!e || e->repository_url.empty()) return true;
    return e->repository_url == repository_url;
}

bool InstallProgress::hasPlan(std::string_view top_level) const {
    if (plan_repositories_.find(top_level) != plan_repositories_.end()) return true;
    for (const auto& [k, e] : ops_) {
        if (e.top_levels.contains(std::string(top_level))) return true;
    }
    return false;
}

bool InstallProgress::planBelongsTo(std::string_view top_level, std::string_view repository_url) const {
    auto it = plan_repositories_.find(top_level);
    if (it != plan_repositories_.end()) {
        return it->second.empty() || it->second == repository_url;
    }
    return belongsTo(top_level, repository_url);
}

InstallStage InstallProgress::stage(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->stage : InstallStage::None;
}

bool InstallProgress::isInFlight(std::string_view name) const {
    const Entry* e = find(name);
    return e && isInFlightStage(e->stage);
}

bool InstallProgress::isRemoving(std::string_view name) const {
    const Entry* e = find(name);
    return e && !e->settled && isRemovalStage(e->stage);
}

bool InstallProgress::isWaiting(std::string_view name) const {
    const Entry* e = find(name);
    return e && e->waiting;
}

std::uint64_t InstallProgress::removalOwner(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->removal_owner : 0;
}

std::string InstallProgress::error(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->error : std::string{};
}

std::string InstallProgress::targetVersion(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->target_version : std::string{};
}

std::string InstallProgress::targetHash(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->target_hash : std::string{};
}

std::uint64_t InstallProgress::downloadReceived(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->download_received : 0;
}

std::uint64_t InstallProgress::downloadTotal(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->download_total : 0;
}

std::string InstallProgress::downloadTransport(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->transport : std::string{};
}

bool InstallProgress::downloadFellBack(std::string_view name) const {
    const Entry* e = find(name);
    return e ? e->fell_back_from_storage : false;
}

std::uint64_t InstallProgress::planDownloadReceived(std::string_view name) const {
    std::uint64_t sum = 0;
    bool found_member = false;
    const std::string tl(name);
    for (const auto& [k, e] : ops_) {
        if (e.top_levels.contains(tl)) {
            found_member = true;
            sum += e.download_received;
        }
    }
    return found_member ? sum : downloadReceived(name);
}

std::uint64_t InstallProgress::planDownloadTotal(std::string_view name) const {
    std::uint64_t sum = 0;
    bool found_member = false;
    const std::string tl(name);
    for (const auto& [k, e] : ops_) {
        if (e.top_levels.contains(tl)) {
            found_member = true;
            sum += e.download_total;
        }
    }
    return found_member ? sum : downloadTotal(name);
}

InstallStage InstallProgress::planStage(std::string_view name) const {
    if (const Entry* own = find(name); own && isRemovalStage(own->stage)) {
        return own->stage;
    }
    const std::string tl(name);
    bool any = false;
    bool any_failed = false;
    bool any_installing = false;
    bool any_downloading = false;
    bool any_queued = false;
    bool all_installed = true;
    bool all_waiting = true;
    for (const auto& [k, e] : ops_) {
        if (!e.top_levels.contains(tl)) continue;
        any = true;
        if (!e.waiting) all_waiting = false;
        if (e.stage == InstallStage::Failed) any_failed = true;
        if (e.stage == InstallStage::Installing) any_installing = true;
        if (e.stage == InstallStage::Downloading || e.stage == InstallStage::Downloaded) {
            any_downloading = true;
        }
        if (e.stage == InstallStage::Queued) any_queued = true;
        if (e.stage != InstallStage::Installed) all_installed = false;
    }
    if (!any) return stage(name);
    if (any_failed) return InstallStage::Failed;
    if (all_waiting) return InstallStage::Queued;
    if (any_installing) return InstallStage::Installing;
    if (any_downloading) return InstallStage::Downloading;
    if (any_queued) return InstallStage::Queued;
    if (all_installed) return InstallStage::Installed;
    return stage(name);
}

std::string InstallProgress::planDownloadTransport(std::string_view name) const {
    const std::string tl(name);
    for (const auto& [k, e] : ops_) {
        if (e.top_levels.contains(tl) && e.stage == InstallStage::Downloading && !e.transport.empty()) {
            return e.transport;
        }
    }
    return downloadTransport(name);
}

bool InstallProgress::planDownloadFellBack(std::string_view name) const {
    const std::string tl(name);
    for (const auto& [k, e] : ops_) {
        if (e.top_levels.contains(tl) && e.fell_back_from_storage) return true;
    }
    return downloadFellBack(name);
}

std::vector<std::string> InstallProgress::activeNames() const {
    std::vector<std::string> out;
    out.reserve(ops_.size());
    for (const auto& [k, _] : ops_) out.push_back(k);
    return out;
}

void InstallProgress::dropSettled(std::string_view name) {
    auto it = ops_.find(name);
    if (it != ops_.end() && it->second.settled) {
        ops_.erase(it);
    }
}

void InstallProgress::announceStage(const Entry& e) {
    if (callbacks_.on_stage_changed) callbacks_.on_stage_changed(e.name);
    if (callbacks_.on_plan_stage_changed) {
        for (const auto& tl : e.top_levels) {
            callbacks_.on_plan_stage_changed(tl);
        }
    }
}

void InstallProgress::begin(std::string_view name, std::string_view target_version,
                            std::string_view target_hash, std::string_view started_by_top_level,
                            std::string_view repository_url) {
    dropSettled(name);
    const bool inserted = !has(name);
    Entry e;
    e.name = std::string(name);
    e.repository_url = std::string(repository_url);
    e.target_version = std::string(target_version);
    e.target_hash = std::string(target_hash);
    e.stage = InstallStage::Queued;
    e.started_by_top_level = std::string(started_by_top_level);
    if (!started_by_top_level.empty()) {
        e.top_levels.insert(std::string(started_by_top_level));
    }
    ops_[e.name] = e;
    if (inserted && callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    announceStage(e);
}

void InstallProgress::beginOrTrack(std::string_view name, std::string_view target_version,
                                   std::string_view target_hash, std::string_view started_by_top_level,
                                   std::string_view repository_url) {
    dropSettled(name);
    if (Entry* existing = find(name); existing && isInFlightStage(existing->stage) && !existing->waiting) {
        if (!started_by_top_level.empty()) {
            existing->top_levels.insert(std::string(started_by_top_level));
        }
        announceStage(*existing);
        return;
    }
    begin(name, target_version, target_hash, started_by_top_level, repository_url);
}

void InstallProgress::beginPlan(std::string_view top_level, const std::vector<PlannedPackage>& plan,
                                std::string_view repository_url) {
    plan_repositories_[std::string(top_level)] = std::string(repository_url);
    if (Entry* own = find(top_level); own && (own->waiting || own->stage == InstallStage::Failed || own->stage == InstallStage::Installed)) {
        ops_.erase(std::string(top_level));
    }
    for (const auto& p : plan) {
        const std::string repo = p.repository_url.empty() ? std::string(repository_url) : p.repository_url;
        beginOrTrack(p.name, p.version, p.manifest_digest, top_level, repo);
        if (Entry* e = find(p.name); e && e->download_total == 0 && p.size > 0) {
            e->download_total = p.size;
        }
    }
    if (callbacks_.on_plan_stage_changed) callbacks_.on_plan_stage_changed(std::string(top_level));
}

void InstallProgress::beginWaiting(std::string_view name, std::string_view version,
                                   std::string_view repository_url) {
    dropSettled(name);
    if (Entry* existing = find(name)) {
        if (isInFlightStage(existing->stage)) return;
        if (isRemovalStage(existing->stage)) {
            existing->waiting_install = true;
            existing->waiting_version = std::string(version);
            existing->waiting_repository = std::string(repository_url);
            return;
        }
    }
    plan_repositories_[std::string(name)] = std::string(repository_url);
    Entry e;
    e.name = std::string(name);
    e.repository_url = std::string(repository_url);
    e.target_version = std::string(version);
    e.stage = InstallStage::Queued;
    e.waiting = true;
    e.started_by_top_level = std::string(name);
    e.top_levels.insert(std::string(name));
    ops_[e.name] = e;
    if (callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    announceStage(e);
}

void InstallProgress::setStage(std::string_view name, InstallStage new_stage) {
    Entry* e = find(name);
    if (!e || e->stage == new_stage) return;
    e->stage = new_stage;
    e->waiting = false;
    if (new_stage == InstallStage::Downloaded) e->download_complete = true;
    announceStage(*e);
}

void InstallProgress::markRemoval(std::string_view name, InstallStage new_stage, std::uint64_t owner) {
    if (owner == 0 || !isRemovalStage(new_stage)) return;
    dropSettled(name);
    Entry* existing = find(name);
    if (existing) {
        if (isInFlightStage(existing->stage) && !existing->waiting) return;
        if (isRemovalStage(existing->stage) && existing->removal_owner != owner) {
            if (new_stage == InstallStage::Uninstalling && existing->stage == InstallStage::UninstallQueued) {
                existing->queued_owner = existing->removal_owner;
                existing->removal_owner = owner;
                existing->stage = new_stage;
                announceStage(*existing);
            }
            return;
        }
        if (existing->waiting) {
            existing->waiting_install = true;
            existing->waiting_version = existing->target_version;
            existing->waiting_repository = existing->repository_url;
            existing->waiting = false;
        }
        existing->stage = new_stage;
        existing->removal_owner = owner;
        announceStage(*existing);
        return;
    }
    Entry e;
    e.name = std::string(name);
    e.stage = new_stage;
    e.removal_owner = owner;
    ops_[e.name] = e;
    if (callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    announceStage(e);
}

void InstallProgress::clearRemoval(std::string_view name, std::uint64_t owner) {
    auto it = ops_.find(name);
    if (it == ops_.end() || it->second.removal_owner != owner) return;
    Entry& e = it->second;
    if (e.queued_owner != 0) {
        e.removal_owner = e.queued_owner;
        e.queued_owner = 0;
        e.stage = InstallStage::UninstallQueued;
        announceStage(e);
        return;
    }
    if (e.waiting_install) {
        e.removal_owner = 0;
        e.waiting = true;
        e.waiting_install = false;
        e.stage = InstallStage::Queued;
        e.target_version = e.waiting_version;
        e.repository_url = e.waiting_repository;
        announceStage(e);
        return;
    }
    const std::string key = e.name;
    ops_.erase(it);
    if (callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    if (callbacks_.on_stage_changed) callbacks_.on_stage_changed(key);
}

bool InstallProgress::settleRemoval(std::string_view name, std::uint64_t owner) {
    Entry* e = find(name);
    if (!e || e->removal_owner != owner || e->stage != InstallStage::Uninstalling) return false;
    if (e->queued_owner != 0 || e->waiting_install) return false;
    e->settled = true;
    return true;
}

void InstallProgress::clearSettled(std::string_view name, std::uint64_t owner) {
    auto it = ops_.find(name);
    if (it == ops_.end() || !it->second.settled || it->second.removal_owner != owner) return;
    const std::string key = it->second.name;
    ops_.erase(it);
    if (callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    if (callbacks_.on_stage_changed) callbacks_.on_stage_changed(key);
}

void InstallProgress::forgetWaiting(std::string_view name, std::string_view version,
                                    std::string_view repository_url) {
    Entry* e = find(name);
    if (!e) return;
    if (e->waiting_install && e->waiting_version == version && e->waiting_repository == repository_url) {
        e->waiting_install = false;
        e->waiting_version.clear();
        e->waiting_repository.clear();
    }
}

void InstallProgress::setDownloadProgress(std::string_view name, std::uint64_t received,
                                          std::uint64_t total, std::string_view transport) {
    Entry* e = find(name);
    if (!e) return;
    if (e->stage != InstallStage::Queued && e->stage != InstallStage::Downloading) return;
    const bool stage_changed = (e->stage != InstallStage::Downloading);
    e->stage = InstallStage::Downloading;
    e->waiting = false;
    e->download_received = received;
    if (total > 0) e->download_total = total;
    if (!transport.empty()) {
        if (e->transport == "logos" && transport == "http") {
            e->fell_back_from_storage = true;
        }
        e->transport = std::string(transport);
    }
    if (stage_changed) announceStage(*e);
    if (callbacks_.on_download_progress_changed) callbacks_.on_download_progress_changed(e->name);
}

void InstallProgress::fail(std::string_view name, std::string_view error_msg) {
    Entry* e = find(name);
    if (!e) return;
    e->stage = InstallStage::Failed;
    e->waiting = false;
    e->error = std::string(error_msg);
    announceStage(*e);
    if (callbacks_.on_error_changed) callbacks_.on_error_changed(e->name);
}

void InstallProgress::markFailed(std::string_view name, std::string_view error_msg,
                                 std::string_view repository_url) {
    dropSettled(name);
    const bool inserted = !has(name);
    Entry& e = ops_[std::string(name)];
    e.name = std::string(name);
    if (!repository_url.empty()) e.repository_url = std::string(repository_url);
    e.stage = InstallStage::Failed;
    e.waiting = false;
    e.error = std::string(error_msg);
    if (inserted && callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    announceStage(e);
    if (callbacks_.on_error_changed) callbacks_.on_error_changed(e.name);
}

void InstallProgress::finish(std::string_view name) {
    Entry* e = find(name);
    if (!e) return;
    e->stage = InstallStage::Installed;
    e->waiting = false;
    e->download_complete = true;
    if (e->download_total > 0) e->download_received = e->download_total;
    e->error.clear();
    announceStage(*e);
}

void InstallProgress::clear(std::string_view name) {
    auto it = ops_.find(name);
    if (it == ops_.end()) return;
    const std::string key = it->second.name;
    ops_.erase(it);
    plan_repositories_.erase(key);
    if (callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    if (callbacks_.on_stage_changed) callbacks_.on_stage_changed(key);
}

void InstallProgress::clearByTopLevel(std::string_view top_level) {
    const std::string tl(top_level);
    plan_repositories_.erase(tl);
    std::vector<std::string> removed;
    for (auto it = ops_.begin(); it != ops_.end(); ) {
        it->second.top_levels.erase(tl);
        if (it->second.top_levels.empty() && !isRemovalStage(it->second.stage)) {
            removed.push_back(it->first);
            it = ops_.erase(it);
        } else {
            ++it;
        }
    }
    if (!removed.empty() && callbacks_.on_active_names_changed) callbacks_.on_active_names_changed();
    if (callbacks_.on_stage_changed) {
        for (const auto& name : removed) callbacks_.on_stage_changed(name);
    }
    if (callbacks_.on_plan_stage_changed) callbacks_.on_plan_stage_changed(tl);
}

}  // namespace logos::installer
