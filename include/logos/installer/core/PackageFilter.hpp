// logos/installer/core/PackageFilter.hpp — Qt-free C++20 package filtering, sorting,
// facet computation, pagination, and `logos::view::CborListSource` publishing.
#pragma once

#include <logos/installer/core/PackageRows.hpp>
#include <logos/view/cbor_list_source.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace logos::installer {

enum class InstallStateFilter : std::uint32_t {
    Any          = 0,
    Installed    = 1,
    NotInstalled = 2,
};

enum class SortDirection : std::uint32_t {
    Ascending  = 0,
    Descending = 1,
};

struct FilterCriteria {
    std::vector<std::string> type_scope;      // empty = all types; e.g. {"app"} for App Manager
    std::vector<std::string> excluded_names;
    std::string search_text;
    std::string type_filter;                  // "" or "All" = any
    std::string category_filter;              // "" or "All" = any
    InstallStateFilter install_state = InstallStateFilter::Any;
    bool show_unavailable = false;
    std::string repository_url_filter;
    bool local_only = false;

    std::vector<std::string> source_order;
    std::string sort_role;                    // "name", "display_name", "version", "size", "category", "status"
    SortDirection sort_direction = SortDirection::Ascending;

    std::uint32_t page_size = 0;              // 0 = unpaged (return all matched rows)
    std::uint32_t current_page = 1;           // 1-based when page_size > 0
};

struct FilterResult {
    std::vector<PackageRowData> rows;         // matched + sorted (and paged if page_size > 0)
    std::uint32_t total_matched = 0;          // total matching rows before pagination
    std::uint32_t total_in_scope = 0;         // total rows in type_scope (ignoring search/category)
    std::uint32_t available_here_count = 0;   // rows in scope that are installed or installable here
    std::vector<std::string> categories;      // sorted unique capitalized categories in scope
    std::vector<std::string> types;           // sorted unique types in scope
};

FilterResult filterAndSortPackages(const std::vector<PackageRowData>& all_rows,
                                   const FilterCriteria& criteria);

// Publishes a filtered result into a `logos::view::CborListSource<Row>` using a caller-supplied
// projection `Row project(const PackageRowData&)`.
template <class Row, class Projector>
inline std::uint64_t publishFilteredRows(logos::view::CborListSource<Row>& source,
                                         const std::vector<PackageRowData>& rows,
                                         Projector&& project) {
    std::vector<Row> projected;
    projected.reserve(rows.size());
    for (const auto& r : rows) {
        projected.push_back(project(r));
    }
    return source.reset(std::move(projected));
}

}  // namespace logos::installer
