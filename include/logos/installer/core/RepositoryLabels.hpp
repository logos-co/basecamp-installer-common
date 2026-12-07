// logos/installer/core/RepositoryLabels.hpp — Deterministic repository disambiguation & ordering.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace logos::installer {

struct RepositoryInfo {
    std::string url;
    std::string name;
    std::string display_name;
    std::string source_owner;
    std::string source_repo;
    std::string source_host;
    bool is_default = false;
    bool enabled = true;
    bool reachable = true;
};

// Maps each repository URL to its disambiguated display label.
std::map<std::string, std::string> repositoryLabels(const std::vector<RepositoryInfo>& repositories);

std::string localRepositoryLabel();

// Section keys in display order: defaults first, then others sorted by label, then "local".
std::vector<std::string> sourceOrder(const std::vector<RepositoryInfo>& repositories);

}  // namespace logos::installer
