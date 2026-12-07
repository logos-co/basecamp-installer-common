#include <logos/installer/core/RowState.hpp>
#include <logos/installer/core/Semver.hpp>

namespace logos::installer {

int versionCompare(std::string_view a, std::string_view b) {
    return semver::compare(a, b);
}

InstallStatus installStatusOf(bool is_installed,
                              std::string_view installed_version,
                              std::string_view installed_hash,
                              std::string_view release_version,
                              std::string_view release_hash) {
    if (!is_installed) return InstallStatus::NotInstalled;
    if (installed_version.empty() || release_version.empty()) {
        return InstallStatus::Installed;
    }
    const int cmp = versionCompare(installed_version, release_version);
    if (cmp < 0) return InstallStatus::UpgradeAvailable;
    if (cmp > 0) return InstallStatus::DowngradeAvailable;
    if (!release_hash.empty() && !installed_hash.empty() && release_hash != installed_hash) {
        return InstallStatus::DifferentHash;
    }
    return InstallStatus::Installed;
}

RowAction resolveRowAction(bool is_installed,
                           bool variant_available,
                           InstallStatus current_status,
                           std::string_view installed_version,
                           std::string_view installed_hash,
                           std::string_view selected_version,
                           std::string_view selected_hash) {
    if (current_status == InstallStatus::Failed) return RowAction::Retry;
    if (current_status == InstallStatus::Installing) return RowAction::NoOp;

    if (is_installed) {
        if (!variant_available) return RowAction::NoOp;
        if (installed_version.empty() || selected_version.empty()) return RowAction::NoOp;
        const int cmp = versionCompare(installed_version, selected_version);
        if (cmp < 0) return RowAction::Upgrade;
        if (cmp > 0) return RowAction::Downgrade;
        if (!selected_hash.empty() && !installed_hash.empty() && selected_hash != installed_hash) {
            return RowAction::Reinstall;
        }
        return RowAction::NoOp;
    }
    return variant_available ? RowAction::Install : RowAction::NotAvailable;
}

bool hasUpdateAvailable(bool is_installed,
                        std::string_view installed_version,
                        std::string_view newest_version) {
    if (!is_installed || installed_version.empty() || newest_version.empty()) return false;
    return versionCompare(installed_version, newest_version) < 0;
}

InstallStatus worseOf(InstallStatus a, InstallStatus b) noexcept {
    const auto rank = [](InstallStatus v) -> int {
        switch (v) {
            case InstallStatus::DifferentHash:      return 3;
            case InstallStatus::DowngradeAvailable: return 2;
            case InstallStatus::UpgradeAvailable:   return 1;
            default:                                return 0;
        }
    };
    return rank(b) > rank(a) ? b : a;
}

bool canUninstall(std::string_view install_type, InstallStatus status) noexcept {
    if (install_type != "user") return false;
    switch (status) {
        case InstallStatus::Installed:
        case InstallStatus::UpgradeAvailable:
        case InstallStatus::DowngradeAvailable:
        case InstallStatus::DifferentHash:
            return true;
        default:
            return false;
    }
}

}  // namespace logos::installer
