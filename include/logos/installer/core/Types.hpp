// logos/installer/core/Types.hpp — Qt-free C++20 installer vocabularies shared across
// Logos Basecamp, package_manager_ui_backend, and app_manager_ui_backend.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace logos::installer {

// A catalog row against what is on disk. Installing and Failed are transient states.
// Enum numeric values match qml/Installer/Types.js: append, never renumber.
enum class InstallStatus : std::uint32_t {
    NotInstalled       = 0,
    Installing         = 1,
    Installed          = 2,
    Failed             = 3,
    UpgradeAvailable   = 4,
    DowngradeAvailable = 5,
    DifferentHash      = 6,
};

// Where an install or removal of one package is.
enum class InstallStage : std::uint32_t {
    None            = 0,
    Downloading     = 1,
    Queued          = 2,
    Installing      = 3,
    Installed       = 4,
    Failed          = 5,
    Downloaded      = 6,
    UninstallQueued = 7,
    Uninstalling    = 8,
};

// Primary action for the selected version of a package row.
// Uninstall is never the primary action.
enum class RowAction : std::uint32_t {
    Install      = 0,
    Upgrade      = 1,
    Downgrade    = 2,
    Reinstall    = 3,
    Retry        = 4,
    NotAvailable = 5,
    NoOp         = 6,
};

enum class NotAvailableReason : std::uint32_t {
    Available           = 0,
    NoVariantsPublished = 1,
    BuildFlavorMismatch = 2,
    PlatformMismatch    = 3,
    NotOnLogosStorage   = 4,
    NotOverHttp         = 5,
};

// Where an installed package's bytes came from.
enum class DownloadSource : std::uint32_t {
    NoSource  = 0,
    Builtin   = 1,
    GitHub    = 2,
    Storage   = 3,
    LocalFile = 4,
};

constexpr std::uint32_t toUInt(InstallStatus v) noexcept { return static_cast<std::uint32_t>(v); }
constexpr std::uint32_t toUInt(InstallStage v) noexcept { return static_cast<std::uint32_t>(v); }
constexpr std::uint32_t toUInt(RowAction v) noexcept { return static_cast<std::uint32_t>(v); }
constexpr std::uint32_t toUInt(NotAvailableReason v) noexcept { return static_cast<std::uint32_t>(v); }
constexpr std::uint32_t toUInt(DownloadSource v) noexcept { return static_cast<std::uint32_t>(v); }

constexpr int toInt(InstallStatus v) noexcept { return static_cast<int>(v); }
constexpr int toInt(InstallStage v) noexcept { return static_cast<int>(v); }
constexpr int toInt(RowAction v) noexcept { return static_cast<int>(v); }
constexpr int toInt(NotAvailableReason v) noexcept { return static_cast<int>(v); }
constexpr int toInt(DownloadSource v) noexcept { return static_cast<int>(v); }

// Wire name of an InstallStage ("downloading", ...); empty for None.
std::string stageName(InstallStage stage);
InstallStage stageFromName(std::string_view name);

// Maps `logos_package_manager.progress_phase` ("resolving", "fetching", "verifying",
// "installing", "removing") into `InstallStage`.
InstallStage stageFromPmPhase(std::string_view pm_phase);

}  // namespace logos::installer
