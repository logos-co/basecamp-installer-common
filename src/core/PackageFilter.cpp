#include <logos/installer/core/PackageFilter.hpp>
#include <logos/installer/core/RowState.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace logos::installer {

namespace {

std::string asciiLower(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

std::string capitalizeFirst(std::string_view sv) {
    std::string out(sv);
    if (!out.empty()) {
        out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    }
    return out;
}

bool containsCI(std::string_view haystack, std::string_view needle_lower) {
    if (needle_lower.empty()) return true;
    return asciiLower(haystack).find(needle_lower) != std::string::npos;
}

bool inListCI(const std::vector<std::string>& list, std::string_view val) {
    const std::string low = asciiLower(val);
    for (const auto& item : list) {
        if (asciiLower(item) == low) return true;
    }
    return false;
}

std::size_t sourceOrderIndex(const std::vector<std::string>& order, std::string_view key) {
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] == key) return i;
    }
    return order.size();
}

}  // namespace

FilterResult filterAndSortPackages(const std::vector<PackageRowData>& all_rows,
                                   const FilterCriteria& criteria) {
    FilterResult res;
    std::map<std::string, std::string> cat_by_lower;
    std::set<std::string> types_set;

    const std::string search_low = asciiLower(criteria.search_text);
    const std::string type_filter_low = asciiLower(criteria.type_filter);
    const std::string cat_filter_low = asciiLower(criteria.category_filter);

    std::vector<PackageRowData> matched;
    matched.reserve(all_rows.size());

    for (const auto& row : all_rows) {
        if (!criteria.type_scope.empty() && !inListCI(criteria.type_scope, row.package_type)) {
            continue;
        }
        if (!criteria.excluded_names.empty() && inListCI(criteria.excluded_names, row.name)) {
            continue;
        }
        res.total_in_scope++;

        const bool unavailable = isUnavailableOnThisPlatform(row);
        if (!unavailable) res.available_here_count++;

        if (unavailable && !criteria.show_unavailable) {
            continue;
        }

        if (!row.category.empty()) {
            const std::string low = asciiLower(row.category);
            if (!cat_by_lower.contains(low)) {
                cat_by_lower[low] = capitalizeFirst(row.category);
            }
        }
        if (!row.package_type.empty()) {
            types_set.insert(row.package_type);
        }

        if (!type_filter_low.empty() && type_filter_low != "all"
            && asciiLower(row.package_type) != type_filter_low) {
            continue;
        }
        if (!cat_filter_low.empty() && cat_filter_low != "all"
            && asciiLower(row.category) != cat_filter_low) {
            continue;
        }
        if (criteria.install_state == InstallStateFilter::Installed && !row.is_installed) {
            continue;
        }
        if (criteria.install_state == InstallStateFilter::NotInstalled && row.is_installed) {
            continue;
        }
        if (criteria.local_only) {
            if (!row.is_local_only) continue;
        } else if (!criteria.repository_url_filter.empty()
                   && row.repository_url != criteria.repository_url_filter) {
            continue;
        }
        if (!search_low.empty()) {
            const bool hit = containsCI(row.name, search_low)
                || containsCI(row.display_name, search_low)
                || containsCI(row.description, search_low)
                || containsCI(row.module_name, search_low);
            if (!hit) continue;
        }

        matched.push_back(row);
    }

    for (const auto& [_, label] : cat_by_lower) {
        res.categories.push_back(label);
    }
    for (const auto& t : types_set) {
        res.types.push_back(t);
    }

    if (!criteria.source_order.empty() || !criteria.sort_role.empty()) {
        std::stable_sort(matched.begin(), matched.end(),
                         [&](const PackageRowData& a, const PackageRowData& b) {
            if (!criteria.source_order.empty()) {
                const std::size_t sa = sourceOrderIndex(criteria.source_order, a.source_key);
                const std::size_t sb = sourceOrderIndex(criteria.source_order, b.source_key);
                if (sa != sb) return sa < sb;
            }
            if (criteria.sort_role.empty()) return false;

            int cmp = 0;
            if (criteria.sort_role == "version") {
                cmp = versionCompare(a.version, b.version);
            } else if (criteria.sort_role == "size") {
                cmp = (a.size_bytes < b.size_bytes) ? -1 : (a.size_bytes > b.size_bytes ? 1 : 0);
            } else if (criteria.sort_role == "category") {
                const std::string ca = asciiLower(a.category);
                const std::string cb = asciiLower(b.category);
                cmp = ca.compare(cb);
            } else if (criteria.sort_role == "status") {
                cmp = (toInt(a.install_status) < toInt(b.install_status))
                    ? -1
                    : (toInt(a.install_status) > toInt(b.install_status) ? 1 : 0);
            } else if (criteria.sort_role == "display_name" || criteria.sort_role == "displayName") {
                const std::string da = asciiLower(a.display_name);
                const std::string db = asciiLower(b.display_name);
                cmp = da.compare(db);
            } else {
                const std::string na = asciiLower(a.name);
                const std::string nb = asciiLower(b.name);
                cmp = na.compare(nb);
            }

            if (cmp == 0) {
                cmp = asciiLower(a.name).compare(asciiLower(b.name));
            }
            return criteria.sort_direction == SortDirection::Descending ? (cmp > 0) : (cmp < 0);
        });
    }

    res.total_matched = static_cast<std::uint32_t>(matched.size());

    if (criteria.page_size > 0) {
        const std::uint32_t page = std::max<std::uint32_t>(1, criteria.current_page);
        const std::size_t offset = static_cast<std::size_t>(page - 1) * criteria.page_size;
        if (offset < matched.size()) {
            const std::size_t end = std::min<std::size_t>(matched.size(), offset + criteria.page_size);
            res.rows.assign(matched.begin() + static_cast<std::ptrdiff_t>(offset),
                            matched.begin() + static_cast<std::ptrdiff_t>(end));
        }
    } else {
        res.rows = std::move(matched);
    }

    return res;
}

}  // namespace logos::installer
