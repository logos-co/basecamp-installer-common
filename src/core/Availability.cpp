#include <logos/installer/core/Availability.hpp>

#include <algorithm>
#include <set>

namespace logos::installer {

namespace {

NotAvailableReason classifyUnavailable(const std::vector<std::string>& offered,
                                       const std::vector<std::string>& valid) {
    if (offered.empty()) return NotAvailableReason::NoVariantsPublished;
    std::set<std::string> host_bases;
    for (const auto& v : valid) {
        host_bases.insert(splitVariant(v).first);
    }
    for (const auto& v : offered) {
        if (host_bases.contains(splitVariant(v).first)) {
            return NotAvailableReason::BuildFlavorMismatch;
        }
    }
    return NotAvailableReason::PlatformMismatch;
}

}  // namespace

std::pair<std::string, std::string> splitVariant(std::string_view variant) {
    const std::size_t last_dash = variant.rfind('-');
    if (last_dash == std::string_view::npos || last_dash == 0) {
        return {std::string(variant), {}};
    }
    const std::string_view trailing = variant.substr(last_dash + 1);
    if (trailing == "dev" || trailing == "portable") {
        return {std::string(variant.substr(0, last_dash)), std::string(trailing)};
    }
    return {std::string(variant), {}};
}

std::string canonicalVariantId(std::string_view os, std::string_view arch, std::string_view abi) {
    std::string out;
    if (!os.empty()) out.append(os);
    if (!arch.empty()) {
        if (!out.empty()) out.push_back('-');
        out.append(arch);
    }
    if (!abi.empty()) {
        if (!out.empty()) out.push_back('-');
        out.append(abi);
    }
    return out;
}

Availability availabilityOf(const std::vector<VersionAvailabilityInput>& versions,
                            const std::vector<std::string>& valid_variants) {
    Availability out;
    if (versions.empty()) return out;

    if (valid_variants.empty()) {
        out.variant_available = true;
        out.variant_reason = NotAvailableReason::Available;
        for (const auto& v : versions) {
            if (v.source_available) {
                out.has_installable_version = true;
                break;
            }
        }
        return out;
    }

    const auto& newest = versions.front();
    for (const auto& offered : newest.offered_variants) {
        if (std::find(valid_variants.begin(), valid_variants.end(), offered) != valid_variants.end()) {
            out.variant_available = true;
            break;
        }
    }
    if (!out.variant_available && newest.offered_variants.empty() && newest.is_passive_qml_only) {
        out.variant_available = true;
    }
    if (!out.variant_available) {
        out.variant_reason = classifyUnavailable(newest.offered_variants, valid_variants);
        return out;
    }
    out.variant_reason = NotAvailableReason::Available;
    for (const auto& v : versions) {
        if (v.source_available) {
            out.has_installable_version = true;
            break;
        }
    }
    return out;
}

NotAvailableReason sourceUnavailableReason(std::string_view required_source) {
    return required_source == "http"
        ? NotAvailableReason::NotOverHttp
        : NotAvailableReason::NotOnLogosStorage;
}

NotAvailableReason notAvailableReason(const Availability& availability,
                                      const VersionAvailabilityInput& version) {
    if (!availability.variant_available) return availability.variant_reason;
    if (!version.source_available) return sourceUnavailableReason(version.required_source);
    return NotAvailableReason::Available;
}

bool isUnavailableOnThisPlatform(bool has_installable_version, bool is_installed) noexcept {
    return !is_installed && !has_installable_version;
}

}  // namespace logos::installer
