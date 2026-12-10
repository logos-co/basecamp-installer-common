// logos/installer/core/RouteClients.hpp — the route clients behind `IPackageManagerClient`,
// `IStorageFetchClient` and `IIntentsClient`.
//
// Each client opens its own route with the generated client's `route_request()` (the contract's root and
// `logos.schema_response`, nothing typed in), an `access` list naming only the methods and events it uses
// [SPEC RUNTIME l.2926-2933], and the provider it was given. Responses are decoded into the generated
// types (M11). A call is made once more on a new route only when it did not run (G348). Route lease
// renewal is left to the SDK's `RouteLease`.
#pragma once

#include <logos/installer/core/Installer.hpp>
#include <logos/sdk/consumer.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace logos::installer {

struct RouteClientOptions {
    // The provider the route goes to [SPEC RUNTIME `route_provider_address`]. Unset lets the Runtime pick
    // one; a backend sets it (G988: PM reads at `package_manager`, fetches at the catalog binding's
    // provider).
    std::optional<logos::sdk::RouteProviderAddress> provider;
    std::uint64_t timeout_ms = 30000;
};

// The route requests the clients open, for tests and for the operator's rules: root, schema, access,
// provider.
logos::sdk::RouteRequest packageManagerReadRoute(const RouteClientOptions& options);
logos::sdk::RouteRequest storageFetchReadRoute(const RouteClientOptions& options);
// `with_invoke` adds `invoke_intent` (App Manager's launch); the confirmations, the result and cancel are
// always there.
logos::sdk::RouteRequest intentsRequestRoute(const RouteClientOptions& options, bool with_invoke);

class RoutePackageManagerClient final : public IPackageManagerClient {
public:
    RoutePackageManagerClient(const logos::sdk::Services& services, RouteClientOptions options);
    ~RoutePackageManagerClient() override;
    RoutePackageManagerClient(const RoutePackageManagerClient&) = delete;
    RoutePackageManagerClient& operator=(const RoutePackageManagerClient&) = delete;

    logos::sdk::Result<std::vector<CatalogEntryRecord>> listPackages(std::string_view package_filter = {}) override;
    logos::sdk::Result<std::vector<InstalledPackageInput>> listInstalledPackages(
        std::string_view package_filter = {}) override;
    logos::sdk::Result<InspectResultRecord> inspectPackage(
        std::string_view package,
        std::string_view version,
        const std::optional<PackageSourceSpec>& source = std::nullopt) override;
    logos::sdk::Result<void> watchInstalledPackages(std::function<void()> on_changed) override;
    void stopWatching() noexcept override;

    void close() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class RouteStorageFetchClient final : public IStorageFetchClient {
public:
    RouteStorageFetchClient(const logos::sdk::Services& services, RouteClientOptions options);
    ~RouteStorageFetchClient() override;
    RouteStorageFetchClient(const RouteStorageFetchClient&) = delete;
    RouteStorageFetchClient& operator=(const RouteStorageFetchClient&) = delete;

    logos::sdk::Result<StatAnswer> statObject(std::span<const std::uint8_t> locator) override;
    logos::sdk::Result<ReadAnswer> readObject(
        std::span<const std::uint8_t> locator, std::uint64_t offset, std::uint32_t length) override;

    void close() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class RouteIntentsClient final : public IIntentsClient {
public:
    RouteIntentsClient(const logos::sdk::Services& services, RouteClientOptions options, bool with_invoke);
    ~RouteIntentsClient() override;
    RouteIntentsClient(const RouteIntentsClient&) = delete;
    RouteIntentsClient& operator=(const RouteIntentsClient&) = delete;

    logos::sdk::Result<IntentTicket> confirmInstall(const InstallRequestFields& fields) override;
    logos::sdk::Result<IntentTicket> confirmUpgrade(const UpgradeRequestFields& fields) override;
    logos::sdk::Result<IntentTicket> confirmUninstall(const UninstallRequestFields& fields) override;
    logos::sdk::Result<IntentTicket> invokeIntent(std::string_view intent,
                                                  std::span<const std::uint8_t> params_cbor = {},
                                                  std::string_view target_provider = {}) override;
    logos::sdk::Result<IntentOutcomeRecord> getIntentResult(std::string_view handle,
                                                           std::string_view receipt) override;
    logos::sdk::Result<bool> cancelIntent(std::string_view handle, std::string_view receipt) override;
    void setEvents(Events events) override;

    void close() noexcept;

private:
    logos::sdk::Result<IntentTicket> watched(logos::sdk::Result<IntentTicket> ticket);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace logos::installer
