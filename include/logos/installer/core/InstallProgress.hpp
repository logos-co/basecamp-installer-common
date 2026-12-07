// logos/installer/core/InstallProgress.hpp — Qt-free C++20 install/removal progress state machine.
#pragma once

#include <logos/installer/core/Types.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace logos::installer {

class InstallProgress {
public:
    struct Entry {
        std::string name;
        std::string repository_url;
        std::string target_version;
        std::string target_hash;
        InstallStage stage = InstallStage::None;
        std::string error;
        std::string started_by_top_level;
        std::set<std::string> top_levels;
        std::uint64_t download_received = 0;
        std::uint64_t download_total = 0;
        bool download_complete = false;
        std::string transport;
        bool fell_back_from_storage = false;
        bool waiting = false;
        std::uint64_t removal_owner = 0;
        std::uint64_t queued_owner = 0;
        bool waiting_install = false;
        std::string waiting_version;
        std::string waiting_repository;
        bool settled = false;
    };

    struct PlannedPackage {
        std::string name;
        std::string version;
        std::string manifest_digest;
        std::uint64_t size = 0;
        std::string repository_url;
    };

    struct Callbacks {
        std::function<void()> on_active_names_changed;
        std::function<void(const std::string& name)> on_stage_changed;
        std::function<void(const std::string& name)> on_error_changed;
        std::function<void(const std::string& name)> on_download_progress_changed;
        std::function<void(const std::string& top_level)> on_plan_stage_changed;
    };

    InstallProgress() = default;
    explicit InstallProgress(Callbacks callbacks) : callbacks_(std::move(callbacks)) {}

    void setCallbacks(Callbacks callbacks) { callbacks_ = std::move(callbacks); }

    bool has(std::string_view name) const;
    bool belongsTo(std::string_view name, std::string_view repository_url) const;
    bool hasPlan(std::string_view top_level) const;
    bool planBelongsTo(std::string_view top_level, std::string_view repository_url) const;
    InstallStage stage(std::string_view name) const;
    bool isInFlight(std::string_view name) const;
    bool isRemoving(std::string_view name) const;
    bool isWaiting(std::string_view name) const;
    std::uint64_t removalOwner(std::string_view name) const;
    std::string error(std::string_view name) const;
    std::string targetVersion(std::string_view name) const;
    std::string targetHash(std::string_view name) const;
    std::uint64_t downloadReceived(std::string_view name) const;
    std::uint64_t downloadTotal(std::string_view name) const;
    std::string downloadTransport(std::string_view name) const;
    bool downloadFellBack(std::string_view name) const;

    std::uint64_t planDownloadReceived(std::string_view name) const;
    std::uint64_t planDownloadTotal(std::string_view name) const;
    InstallStage planStage(std::string_view name) const;
    std::string planDownloadTransport(std::string_view name) const;
    bool planDownloadFellBack(std::string_view name) const;
    std::vector<std::string> activeNames() const;

    void begin(std::string_view name, std::string_view target_version,
               std::string_view target_hash, std::string_view started_by_top_level,
               std::string_view repository_url = {});
    void beginOrTrack(std::string_view name, std::string_view target_version,
                      std::string_view target_hash, std::string_view started_by_top_level,
                      std::string_view repository_url = {});
    void beginPlan(std::string_view top_level, const std::vector<PlannedPackage>& plan,
                   std::string_view repository_url = {});
    void beginWaiting(std::string_view name, std::string_view version,
                      std::string_view repository_url);
    void setStage(std::string_view name, InstallStage stage);
    void markRemoval(std::string_view name, InstallStage stage, std::uint64_t owner);
    void clearRemoval(std::string_view name, std::uint64_t owner);
    bool settleRemoval(std::string_view name, std::uint64_t owner);
    void clearSettled(std::string_view name, std::uint64_t owner);
    void forgetWaiting(std::string_view name, std::string_view version,
                       std::string_view repository_url);
    void setDownloadProgress(std::string_view name, std::uint64_t received, std::uint64_t total,
                             std::string_view transport = {});
    void fail(std::string_view name, std::string_view error);
    void markFailed(std::string_view name, std::string_view error,
                    std::string_view repository_url = {});
    void finish(std::string_view name);
    void clear(std::string_view name);
    void clearByTopLevel(std::string_view top_level);

private:
    void announceStage(const Entry& e);
    void dropSettled(std::string_view name);
    const Entry* find(std::string_view name) const;
    Entry* find(std::string_view name);

    Callbacks callbacks_;
    std::map<std::string, Entry, std::less<>> ops_;
    std::map<std::string, std::string, std::less<>> plan_repositories_;
};

}  // namespace logos::installer
