#include <logos/installer/core/Types.hpp>

namespace logos::installer {

std::string stageName(InstallStage stage) {
    switch (stage) {
        case InstallStage::Downloading:     return "downloading";
        case InstallStage::Downloaded:      return "downloaded";
        case InstallStage::Queued:          return "queued";
        case InstallStage::Installing:      return "installing";
        case InstallStage::Installed:       return "installed";
        case InstallStage::Failed:          return "failed";
        case InstallStage::UninstallQueued: return "uninstall_queued";
        case InstallStage::Uninstalling:    return "uninstalling";
        case InstallStage::None:            return {};
    }
    return {};
}

InstallStage stageFromName(std::string_view name) {
    if (name == "downloading")      return InstallStage::Downloading;
    if (name == "downloaded")       return InstallStage::Downloaded;
    if (name == "queued")           return InstallStage::Queued;
    if (name == "installing")       return InstallStage::Installing;
    if (name == "installed")        return InstallStage::Installed;
    if (name == "failed")           return InstallStage::Failed;
    if (name == "uninstall_queued") return InstallStage::UninstallQueued;
    if (name == "uninstalling")     return InstallStage::Uninstalling;
    return InstallStage::None;
}

InstallStage stageFromPmPhase(std::string_view pm_phase) {
    if (pm_phase == "resolving")  return InstallStage::Queued;
    if (pm_phase == "fetching")   return InstallStage::Downloading;
    if (pm_phase == "verifying")  return InstallStage::Downloaded;
    if (pm_phase == "installing") return InstallStage::Installing;
    if (pm_phase == "removing")   return InstallStage::Uninstalling;
    if (pm_phase == "complete")   return InstallStage::Installed;
    return InstallStage::None;
}

}  // namespace logos::installer
