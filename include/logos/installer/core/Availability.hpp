// logos/installer/core/Availability.hpp — Platform variant and download-source availability rules.
#pragma once

#include <logos/installer/core/Types.hpp>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logos::installer {

struct Availability {
    bool variant_available = false;
    NotAvailableReason variant_reason = NotAvailableReason::NoVariantsPublished;
    bool has_installable_version = false;
};

struct VersionAvailabilityInput {
    std::vector<std::string> offered_variants;
    bool is_passive_qml_only = false;  // modules: [] asset/QML pack installs on any platform
    bool source_available = true;
    std::string required_source;       // "http" or "logos" (when !source_available)
};

// Splits "<os>-<arch>[-<flavor>]" (or "<os>/<arch>[/<abi>]") into (base, flavor),
// recognizing "dev" and "portable" build flavors.
std::pair<std::string, std::string> splitVariant(std::string_view variant);

// Normalizes an LGX v1 platform constraint (os, arch, optional abi) into a canonical variant ID.
std::string canonicalVariantId(std::string_view os, std::string_view arch, std::string_view abi = {});

// Evaluates availability across `versions` (newest first) against this host's `valid_variants`.
// Empty `valid_variants` means the host's variants are unknown yet: every variant passes.
Availability availabilityOf(const std::vector<VersionAvailabilityInput>& versions,
                            const std::vector<std::string>& valid_variants);

NotAvailableReason sourceUnavailableReason(std::string_view required_source);

NotAvailableReason notAvailableReason(const Availability& availability,
                                      const VersionAvailabilityInput& version);

bool isUnavailableOnThisPlatform(bool has_installable_version, bool is_installed) noexcept;

}  // namespace logos::installer
