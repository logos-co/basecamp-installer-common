// logos/installer/core/RowState.hpp — Pure install status and primary row action computation.
#pragma once

#include <logos/installer/core/Types.hpp>

#include <string_view>

namespace logos::installer {

int versionCompare(std::string_view a, std::string_view b);

InstallStatus installStatusOf(bool is_installed,
                              std::string_view installed_version,
                              std::string_view installed_hash,
                              std::string_view release_version,
                              std::string_view release_hash);

RowAction resolveRowAction(bool is_installed,
                           bool variant_available,
                           InstallStatus current_status,
                           std::string_view installed_version,
                           std::string_view installed_hash,
                           std::string_view selected_version,
                           std::string_view selected_hash);

bool hasUpdateAvailable(bool is_installed,
                        std::string_view installed_version,
                        std::string_view newest_version);

InstallStatus worseOf(InstallStatus a, InstallStatus b) noexcept;

// Built-in / embedded packages cannot be uninstalled; user-installed packages can.
bool canUninstall(std::string_view install_type, InstallStatus status) noexcept;

}  // namespace logos::installer
