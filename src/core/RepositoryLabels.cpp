#include <logos/installer/core/RepositoryLabels.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace logos::installer {

namespace {

std::string trim(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return std::string(sv.substr(start, end - start));
}

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string nameKey(const RepositoryInfo& r) {
    return asciiLower(trim(r.display_name));
}

std::string nameAndOwnerKey(const RepositoryInfo& r) {
    return nameKey(r) + '\x01' + asciiLower(trim(r.source_owner));
}

std::string labelFor(const RepositoryInfo& r, int sharing_name, int sharing_owner) {
    std::string label = trim(r.display_name);
    if (label.empty()) label = trim(r.name);

    std::string short_source = r.source_owner.empty() ? r.source_host : r.source_owner;
    std::string long_source = (r.source_owner.empty() || r.source_repo.empty())
        ? short_source
        : (r.source_owner + "/" + r.source_repo);
    if (short_source.empty()) short_source = r.url;
    if (long_source.empty()) long_source = short_source;

    if (label.empty()) return long_source;
    if (sharing_name <= 1 || short_source.empty()) return label;
    return label + " (" + (sharing_owner > 1 ? long_source : short_source) + ")";
}

}  // namespace

std::map<std::string, std::string> repositoryLabels(const std::vector<RepositoryInfo>& repositories) {
    std::map<std::string, int> by_name;
    std::map<std::string, int> by_name_and_owner;
    for (const auto& r : repositories) {
        by_name[nameKey(r)]++;
        by_name_and_owner[nameAndOwnerKey(r)]++;
    }
    std::map<std::string, std::string> labels;
    for (const auto& r : repositories) {
        if (r.url.empty()) continue;
        labels[r.url] = labelFor(r, by_name[nameKey(r)], by_name_and_owner[nameAndOwnerKey(r)]);
    }
    return labels;
}

std::string localRepositoryLabel() {
    return "local";
}

std::vector<std::string> sourceOrder(const std::vector<RepositoryInfo>& repositories) {
    const auto labels = repositoryLabels(repositories);
    std::vector<std::string> defaults;
    std::vector<std::string> others;
    std::set<std::string> seen;

    for (const auto& r : repositories) {
        if (r.url.empty() || !seen.insert(r.url).second) continue;
        if (r.is_default) {
            defaults.push_back(r.url);
        } else {
            others.push_back(r.url);
        }
    }

    std::stable_sort(others.begin(), others.end(), [&](const std::string& a, const std::string& b) {
        const auto ita = labels.find(a);
        const auto itb = labels.find(b);
        const std::string la = asciiLower(ita != labels.end() ? ita->second : a);
        const std::string lb = asciiLower(itb != labels.end() ? itb->second : b);
        if (la != lb) return la < lb;
        return asciiLower(a) < asciiLower(b);
    });

    std::vector<std::string> out;
    out.reserve(defaults.size() + others.size() + 1);
    out.insert(out.end(), defaults.begin(), defaults.end());
    out.insert(out.end(), others.begin(), others.end());
    out.push_back("local");
    return out;
}

}  // namespace logos::installer
