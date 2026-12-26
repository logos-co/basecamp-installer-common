// src/core/RouteClients.cpp — typed route clients for `logos_package_manager` reads, `lcn.storage_fetch`
// reads and `intents_module` requests (see RouteClients.hpp).
#include <logos/installer/core/RouteClients.hpp>

#include "PmRecords.hpp"
#include "intent_poll.hpp"
#include "intents_module_client.hpp"
#include "lcn_NS_storage_fetch_client.hpp"
#include "logos_package_manager_client.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace logos::installer {

namespace {

using ::logos::client::IntentsModuleClient;
using ::logos::client::LcnNSStorageFetchClient;
using ::logos::client::LogosPackageManagerClient;
using ::logos::sdk::ErrorCode;
using ::logos::sdk::Failure;
using ::logos::sdk::LeaseOptions;
using ::logos::sdk::Result;
using ::logos::sdk::Route;
using ::logos::sdk::RouteLease;
using ::logos::sdk::RouteRequest;
using ::logos::sdk::RouteSet;
using ::logos::sdk::Services;
using ::logos::sdk::unexpected;

// How much longer than the call's own timeout a caller waits for its answer.
constexpr std::uint64_t kWaitSlackMs = 2000;

namespace pm = ::logos::package_manager;
namespace sf = ::lcn::storage_fetch;

RouteRequest withProvider(RouteRequest req, const RouteClientOptions& options) {
    req.provider = options.provider;
    return req;
}

// Runs callbacks in order on its own thread, so that what a callback does (another call on a route)
// never runs on one of the SDK's threads.
class Worker {
public:
    Worker() : thread_([this] { run(); }) {}
    ~Worker() { stop(); }
    Worker(const Worker&) = delete;
    Worker& operator=(const Worker&) = delete;

    void post(std::function<void()> fn) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (stopping_) return;
            queue_.push_back(std::move(fn));
        }
        cv_.notify_one();
    }

    void stop() noexcept {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (stopping_ && !thread_.joinable()) return;
            stopping_ = true;
            queue_.clear();
        }
        cv_.notify_all();
        if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
    }

private:
    void run() {
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock<std::mutex> lock(mu_);
                cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_) return;
                fn = std::move(queue_.front());
                queue_.pop_front();
            }
            if (fn) fn();
        }
    }

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    std::thread thread_;
};

// One route to one provider, held by the SDK's lease [ROUTE-LEASE R1-R7]: renewed ahead of its expiry or after its
// handle's end, re-opened after the route's end. The route set and the lease close with the holder.
class RouteHolder {
public:
    RouteHolder(const Services& services, const RouteRequest& request, const RouteClientOptions& options)
        : set_(options.route_set ? options.route_set() : RouteSet::create(services)) {
        LeaseOptions lease_options;
        lease_options.clock = options.clock;
        if (auto l = set_.lease(request, std::move(lease_options))) lease_ = std::move(*l);
    }
    ~RouteHolder() { close(); }
    RouteHolder(const RouteHolder&) = delete;
    RouteHolder& operator=(const RouteHolder&) = delete;

    // Empty when the route set was (no Runtime Control): every use then answers NOT_READY.
    const RouteLease& lease() const noexcept { return lease_; }
    bool closed() const noexcept { return closed_.load(std::memory_order_acquire); }
    const std::atomic<bool>& closedFlag() const noexcept { return closed_; }

    void close() noexcept {
        if (closed_.exchange(true, std::memory_order_acq_rel)) return;
        lease_.close();
        set_.close();
    }

private:
    RouteSet set_;
    RouteLease lease_;
    std::atomic<bool> closed_{false};
};

// One try of a call on `route`: prepared, submitted, and waited for until its timeout and a little more, or until
// the client closes (then cancelled).
template <class Resp, class ClientT, class PrepareFn>
Result<Resp> runPrepared(const Route& route, const std::atomic<bool>& closed, PrepareFn& prepare,
                         std::uint64_t timeout_ms, const char* timeout_msg) {
    struct WaitState {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        Result<Resp> result;
        explicit WaitState(const char* msg) : result(unexpected(Failure(ErrorCode::Timeout, msg))) {}
    };
    auto wait = std::make_shared<WaitState>(timeout_msg);
    ClientT client(route);
    auto prepared = prepare(client, timeout_ms, [wait](Result<Resp> r) {
        {
            std::lock_guard<std::mutex> lock(wait->mu);
            wait->result = std::move(r);
            wait->done = true;
        }
        wait->cv.notify_one();
    });
    if (!prepared) return unexpected(std::move(prepared).error());
    if (auto sub = prepared->submit(); !sub) {
        prepared->release();
        return unexpected(std::move(sub).error());
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms + kWaitSlackMs);
    std::unique_lock<std::mutex> lock(wait->mu);
    while (!wait->done) {
        const auto now = std::chrono::steady_clock::now();
        if (closed.load(std::memory_order_acquire) || now >= deadline) {
            lock.unlock();
            prepared->cancel();
            prepared->release();
            return closed.load(std::memory_order_acquire)
                       ? unexpected(Failure(ErrorCode::Cancelled, "module shutting down"))
                       : unexpected(Failure(ErrorCode::Timeout, timeout_msg));
        }
        wait->cv.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(50)));
    }
    Result<Resp> out = std::move(wait->result);
    lock.unlock();
    prepared->release();
    return out;
}

// A call on the holder's lease [ROUTE-LEASE R7]: made once more, on another handle, only when the first try never
// reached the provider (`retry_is_safe`: NOT_AUTHORISED, NOT_READY). A TRANSPORT_ERROR, TIMEOUT or CANCELLED may come
// after the provider ran it (RUNTIME l.1271-1272), and a `confirm_*` made twice asks the person twice: never again.
// The call's wait is its deadline, so the lease hands out no handle with less left (R2, R8).
template <class Resp, class ClientT, class PrepareFn>
Result<Resp> callOn(RouteHolder& holder, PrepareFn&& prepare, std::uint64_t timeout_ms, const char* timeout_msg) {
    if (holder.closed()) return unexpected(Failure(ErrorCode::NotReady, "route client is closed"));
    return holder.lease().call(
        [&](const Route& route) {
            return runPrepared<Resp, ClientT>(route, holder.closedFlag(), prepare, timeout_ms, timeout_msg);
        },
        timeout_ms + kWaitSlackMs);
}

}  // namespace

// ── Route requests ──────────────────────────────────────────────────────────

RouteRequest packageManagerReadRoute(const RouteClientOptions& options) {
    using C = LogosPackageManagerClient;
    RouteRequest req = withProvider(C::route_request(), options);
    req.access.methods = C::access({C::method_root_inspect_package, C::method_root_list_installed_packages,
                                    C::method_root_list_packages, C::method_root_watch_installed_packages});
    req.access.subscribe_events = C::access({C::event_root_installed_packages_changed_event});
    // [SPEC RUNTIME l.3133-3135, l.3147] `publish_events` is left out (Fable F1). Both lists govern what the
    // provider delivers to this consumer, and an empty one would refuse the watch's hint, which the Package
    // Manager publishes in the watch call's own scope (PKG l.1760-1761). logosd's client leaves it out too,
    // and S22's grant names methods only, so an absent list is covered (CA `accessCovers`).
    return req;
}

RouteRequest storageFetchReadRoute(const RouteClientOptions& options) {
    using C = LcnNSStorageFetchClient;
    RouteRequest req = withProvider(C::route_request(), options);
    req.access.methods = C::access({C::method_root_stat_object, C::method_root_read_object});
    req.access.subscribe_events = std::vector<std::array<std::uint8_t, 32>>{};
    req.access.publish_events = std::vector<std::array<std::uint8_t, 32>>{};
    return req;
}

RouteRequest intentsRequestRoute(const RouteClientOptions& options, bool with_invoke) {
    using C = IntentsModuleClient;
    RouteRequest req = withProvider(C::route_request(), options);
    req.access.methods = with_invoke
                             ? C::access({C::method_root_confirm_install, C::method_root_confirm_upgrade,
                                          C::method_root_confirm_uninstall, C::method_root_get_intent_result,
                                          C::method_root_cancel_intent, C::method_root_invoke_intent})
                             : C::access({C::method_root_confirm_install, C::method_root_confirm_upgrade,
                                          C::method_root_confirm_uninstall, C::method_root_get_intent_result,
                                          C::method_root_cancel_intent});
    // No `intent_resolved_event`: a broadcast no rule lets a backend receive. The client asks
    // (`get_intent_result`, intent_poll.hpp). With no event to receive, both lists stay empty, as on the
    // storage-fetch route (Fable F1): intents_module's events are broadcasts, checked on each subscriber's
    // own route, so this route's empty `publish_events` refuses nothing it needs, and an empty list is
    // covered by any grant managed mode writes, where an absent one is covered only by a grant that leaves
    // it absent.
    req.access.subscribe_events = std::vector<std::array<std::uint8_t, 32>>{};
    req.access.publish_events = std::vector<std::array<std::uint8_t, 32>>{};
    return req;
}

// ── RoutePackageManagerClient ───────────────────────────────────────────────

struct RoutePackageManagerClient::Impl {
    Impl(const Services& services, RouteClientOptions opts)
        : options(std::move(opts)),
          reads(services, packageManagerReadRoute(options), options),
          watch_route(services, packageManagerReadRoute(options), options) {}

    RouteClientOptions options;
    RouteHolder reads;
    RouteHolder watch_route;  // the watch's own route: its long call never shares a route's fate with reads
    Worker worker;

    std::mutex watch_mu;
    std::condition_variable watch_cv;
    bool watch_stop = false;
    std::thread watch_thread;
    std::function<void()> on_changed;

    void notifyChanged() {
        worker.post([this] {
            std::function<void()> cb;
            {
                std::lock_guard<std::mutex> lock(watch_mu);
                cb = on_changed;
            }
            if (cb) cb();
        });
    }

    bool waitFor(std::chrono::milliseconds d) {
        std::unique_lock<std::mutex> lock(watch_mu);
        return watch_cv.wait_for(lock, d, [this] { return watch_stop; });
    }

    // [ROUTE-LEASE R6] The watch only waits, so nothing else uses its lease: it asks for a renewal itself. Whether
    // the lease's handle is now another than `rid`: the watch then moves to it before the old one's session ends.
    bool movedFrom(std::uint64_t rid) {
        (void)watch_route.lease().renew_if_due();
        auto current = watch_route.lease().route();
        return current && current->route_id() != rid;
    }

    // [SPEC PKG l.1760-1761] Keeps one `watch_installed_packages` call pending, with the
    // `installed_packages_changed_event` subscription on its route's handle (the hint is published in the
    // watch call's own scope), and starts another when it ends, or on another handle once the lease has one.
    // The Runtime can end the subscription alone, and leave the handle and the call: when the consumer may no longer
    // receive the event [SPEC RUNTIME l.961; SPEC INTERFACE l.1482-1483], or at a delivery bound. No hint comes then,
    // so that end counts as the watch's: both start again, after the same pauses.
    void watchLoop() {
        auto backoff = std::chrono::milliseconds(1000);
        const auto max_backoff = std::chrono::milliseconds(30000);
        const auto tick = std::chrono::milliseconds(std::max<std::uint64_t>(options.lease_tick_ms, 1));
        // [ROUTE-LEASE R7] A handle that refused with NOT_AUTHORISED or NOT_READY: the next try asks the lease for
        // another one (a renewal, or a new route when the route ended).
        std::optional<Route> refused;
        auto retrySafe = [](ErrorCode code) { return ::logos::sdk::retry_is_safe(code); };
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(watch_mu);
                if (watch_stop) return;
            }
            auto route = refused ? watch_route.lease().route_instead_of(*refused) : watch_route.lease().route();
            refused.reset();
            if (!route) {
                if (waitFor(backoff)) return;
                backoff = std::min(backoff * 2, max_backoff);
                continue;
            }
            const std::uint64_t rid = route->route_id();
            // This watch's own, so that a late callback of an earlier one ends nothing here. Under `watch_mu`.
            struct Watch {
                bool done = false;        // the call has its answer
                bool hint_ended = false;  // the subscription's own end, not an `unsubscribe` nor a handle's end
                Result<pm::Watch_installed_packages_response> result =
                    unexpected(Failure(ErrorCode::Cancelled, "watch not finished"));
                bool over() const { return done || hint_ended; }
            };
            auto watch = std::make_shared<Watch>();
            LogosPackageManagerClient client(*route);
            auto sub = client.subscribe_installed_packages_changed_event(
                [this](const pm::Installed_packages_changed_event&) { notifyChanged(); },
                [this, watch](ErrorCode) {
                    {
                        std::lock_guard<std::mutex> lock(watch_mu);
                        watch->hint_ended = true;
                    }
                    watch_cv.notify_all();
                });
            if (!sub) {
                if (retrySafe(sub.error().code)) refused = *route;
                if (waitFor(backoff)) return;
                backoff = std::min(backoff * 2, max_backoff);
                continue;
            }

            auto prepared = client.prepare_watch_installed_packages(
                pm::Watch_installed_packages_request{}, std::nullopt,
                [this, watch](Result<pm::Watch_installed_packages_response> r) {
                    {
                        std::lock_guard<std::mutex> lock(watch_mu);
                        watch->result = std::move(r);
                        watch->done = true;
                    }
                    watch_cv.notify_all();
                });
            std::optional<ErrorCode> start_failure;
            if (!prepared) {
                start_failure = prepared.error().code;
            } else if (auto s = prepared->submit(); !s) {
                prepared->release();
                start_failure = s.error().code;
            }
            if (start_failure) {
                (void)sub->unsubscribe();
                if (retrySafe(*start_failure)) refused = *route;
                if (waitFor(backoff)) return;
                backoff = std::min(backoff * 2, max_backoff);
                continue;
            }

            // A change may have come while no watch was pending: the caller queries again.
            notifyChanged();
            const auto started = std::chrono::steady_clock::now();
            bool answered = false;
            bool stopping = false;
            bool moved = false;
            {
                std::unique_lock<std::mutex> lock(watch_mu);
                while (!watch_stop && !watch->over() && !moved) {
                    if (watch_cv.wait_for(lock, tick, [&] { return watch_stop || watch->over(); })) break;
                    lock.unlock();
                    moved = movedFrom(rid);
                    lock.lock();
                }
                answered = watch->done;
                stopping = watch_stop && !answered;
                moved = moved && !answered;
            }
            if (!answered) prepared->cancel();
            prepared->release();
            (void)sub->unsubscribe();
            if (stopping) return;
            if (moved) {
                backoff = std::chrono::milliseconds(1000);
                continue;  // at once, on the new handle
            }
            if (answered && !watch->result && retrySafe(watch->result.error().code)) refused = *route;
            // A watch that ended at once (a refusal, the per-caller cap, a hint that the Runtime ends again and again)
            // waits longer before the next. One that lived 5 s or more is followed at once: so at most one new watch
            // every 5 s, also when each of them ends that way.
            if (std::chrono::steady_clock::now() - started < std::chrono::seconds(5)) {
                if (waitFor(backoff)) return;
                backoff = std::min(backoff * 2, max_backoff);
            } else {
                backoff = std::chrono::milliseconds(1000);
            }
        }
    }

    void stopWatch() noexcept {
        {
            std::lock_guard<std::mutex> lock(watch_mu);
            watch_stop = true;
        }
        watch_cv.notify_all();
        if (watch_thread.joinable()) watch_thread.join();
        std::lock_guard<std::mutex> lock(watch_mu);
        watch_stop = false;
    }
};

RoutePackageManagerClient::RoutePackageManagerClient(const Services& services, RouteClientOptions options)
    : impl_(std::make_unique<Impl>(services, std::move(options))) {}

RoutePackageManagerClient::~RoutePackageManagerClient() { close(); }

void RoutePackageManagerClient::close() noexcept {
    if (!impl_) return;
    impl_->stopWatch();
    impl_->watch_route.close();
    impl_->reads.close();
    impl_->worker.stop();
}

Result<std::vector<CatalogEntryRecord>> RoutePackageManagerClient::listPackages(std::string_view package_filter) {
    pm::List_packages_request req;
    if (!package_filter.empty()) req.package = std::string(package_filter);
    std::vector<CatalogEntryRecord> out;
    for (;;) {
        auto r = callOn<pm::List_packages_response, LogosPackageManagerClient>(
            impl_->reads,
            [&](LogosPackageManagerClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_list_packages(req, t, std::forward<decltype(cb)>(cb));
            },
            impl_->options.timeout_ms, "list_packages timed out");
        if (!r) return unexpected(std::move(r).error());
        if (const auto* e = std::get_if<pm::List_packages_response_AR_Map_error>(&r->arm)) {
            return unexpected(records::packageFailure(e->error));
        }
        const auto& page = std::get<pm::List_packages_response_AR_Map_packages>(r->arm);
        for (const auto& entry : page.packages) out.push_back(records::fromCatalogEntry(entry));
        if (!page.next_cursor) return out;
        req.cursor = *page.next_cursor;
    }
}

Result<std::vector<InstalledPackageInput>> RoutePackageManagerClient::listInstalledPackages(
    std::string_view package_filter) {
    pm::List_installed_packages_request req;
    if (!package_filter.empty()) req.package = std::string(package_filter);
    std::vector<InstalledPackageInput> out;
    for (;;) {
        auto r = callOn<pm::List_installed_packages_response, LogosPackageManagerClient>(
            impl_->reads,
            [&](LogosPackageManagerClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_list_installed_packages(req, t, std::forward<decltype(cb)>(cb));
            },
            impl_->options.timeout_ms, "list_installed_packages timed out");
        if (!r) return unexpected(std::move(r).error());
        if (const auto* e = std::get_if<pm::List_installed_packages_response_AR_Map_error>(&r->arm)) {
            return unexpected(records::packageFailure(e->error));
        }
        const auto& page = std::get<pm::List_installed_packages_response_AR_Map_packages>(r->arm);
        for (const auto& rec : page.packages) out.push_back(records::fromInstalledRecord(rec));
        if (!page.next_cursor) return out;
        req.cursor = *page.next_cursor;
    }
}

Result<InspectResultRecord> RoutePackageManagerClient::inspectPackage(std::string_view package,
                                                                      std::string_view version,
                                                                      const std::optional<PackageSourceSpec>& source) {
    pm::Inspect_package_request req;
    if (!package.empty()) req.package = std::string(package);
    if (!version.empty()) req.version = std::string(version);
    if (source) req.source = records::toSource(*source);
    auto r = callOn<pm::Inspect_package_response, LogosPackageManagerClient>(
        impl_->reads,
        [&](LogosPackageManagerClient& c, std::uint64_t t, auto&& cb) {
            return c.prepare_inspect_package(req, t, std::forward<decltype(cb)>(cb));
        },
        impl_->options.timeout_ms, "inspect_package timed out");
    if (!r) return unexpected(std::move(r).error());
    if (const auto* e = std::get_if<pm::Inspect_package_response_AR_Map_error>(&r->arm)) {
        return unexpected(records::packageFailure(e->error));
    }
    return records::fromInspectRecord(std::get<pm::Inspect_package_response_AR_Map_inspection>(r->arm).inspection);
}

Result<void> RoutePackageManagerClient::watchInstalledPackages(std::function<void()> on_changed) {
    if (impl_->reads.closed()) return unexpected(Failure(ErrorCode::NotReady, "route client is closed"));
    impl_->stopWatch();
    {
        std::lock_guard<std::mutex> lock(impl_->watch_mu);
        impl_->on_changed = std::move(on_changed);
    }
    impl_->watch_thread = std::thread([this] { impl_->watchLoop(); });
    return {};
}

void RoutePackageManagerClient::stopWatching() noexcept {
    if (impl_) impl_->stopWatch();
}

// ── RouteStorageFetchClient ─────────────────────────────────────────────────

namespace {

std::string fetchFailureCode(sf::Failure_Code c) {
    switch (c) {
        case sf::Failure_Code::Invalid_length: return "invalid-length";
        case sf::Failure_Code::Invalid_locator: return "invalid-locator";
        case sf::Failure_Code::Not_ready: return "not-ready";
        case sf::Failure_Code::Out_of_range: return "out-of-range";
        case sf::Failure_Code::Unavailable: return "unavailable";
    }
    return "unavailable";
}

FetchFailure fromFetchFailure(const sf::Failure& f) { return FetchFailure{fetchFailureCode(f.code), f.detail.value_or("")}; }

}  // namespace

struct RouteStorageFetchClient::Impl {
    Impl(const Services& services, RouteClientOptions opts)
        : options(std::move(opts)), route(services, storageFetchReadRoute(options), options) {}
    RouteClientOptions options;
    RouteHolder route;
};

RouteStorageFetchClient::RouteStorageFetchClient(const Services& services, RouteClientOptions options)
    : impl_(std::make_unique<Impl>(services, std::move(options))) {}

RouteStorageFetchClient::~RouteStorageFetchClient() { close(); }

void RouteStorageFetchClient::close() noexcept {
    if (impl_) impl_->route.close();
}

Result<StatAnswer> RouteStorageFetchClient::statObject(std::span<const std::uint8_t> locator) {
    sf::Stat_object_request req;
    req.object.assign(locator.begin(), locator.end());
    auto r = callOn<sf::Stat_object_response, LcnNSStorageFetchClient>(
        impl_->route,
        [&](LcnNSStorageFetchClient& c, std::uint64_t t, auto&& cb) {
            return c.prepare_stat_object(req, t, std::forward<decltype(cb)>(cb));
        },
        impl_->options.timeout_ms, "stat_object timed out");
    if (!r) return unexpected(std::move(r).error());
    StatAnswer out;
    if (const auto* f = std::get_if<sf::Stat_object_response_AR_Map_failure>(&r->arm)) {
        out.failure = fromFetchFailure(f->failure);
    } else {
        out.size = std::get<sf::Stat_object_response_AR_Map_size>(r->arm).size;
    }
    return out;
}

Result<ReadAnswer> RouteStorageFetchClient::readObject(std::span<const std::uint8_t> locator,
                                                       std::uint64_t offset,
                                                       std::uint32_t length) {
    sf::Read_object_request req;
    req.object.assign(locator.begin(), locator.end());
    req.offset = offset;
    req.length = length;
    auto r = callOn<sf::Read_object_response, LcnNSStorageFetchClient>(
        impl_->route,
        [&](LcnNSStorageFetchClient& c, std::uint64_t t, auto&& cb) {
            return c.prepare_read_object(req, t, std::forward<decltype(cb)>(cb));
        },
        impl_->options.timeout_ms, "read_object timed out");
    if (!r) return unexpected(std::move(r).error());
    ReadAnswer out;
    if (const auto* f = std::get_if<sf::Read_object_response_AR_Map_failure>(&r->arm)) {
        out.failure = fromFetchFailure(f->failure);
    } else {
        out.data = std::move(std::get<sf::Read_object_response_AR_Map_data>(r->arm).data);
    }
    return out;
}

// ── RouteIntentsClient ──────────────────────────────────────────────────────

struct RouteIntentsClient::Impl {
    Impl(const Services& services, RouteClientOptions opts, bool with_invoke)
        : options(std::move(opts)), route(services, intentsRequestRoute(options, with_invoke), options) {
        poller = std::thread([this] { pollLoop(); });
    }
    ~Impl() { stopPolling(); }

    // [intents design.md] A request's outcome is pulled with its receipt. Each request this client raised
    // and that is not settled is asked about on the schedule (intent_poll.hpp): `on_check(handle)` runs
    // on the worker, and the backend calls `getIntentResult`.
    void watch(const std::string& handle) {
        {
            std::lock_guard<std::mutex> lock(poll_mu);
            schedule.watch(handle, detail::IntentPollSchedule::Clock::now());
        }
        poll_cv.notify_all();
    }

    void forget(std::string_view handle) {
        std::lock_guard<std::mutex> lock(poll_mu);
        schedule.forget(std::string(handle));
    }

    // A cancel was accepted: ask about it soon, to read the outcome.
    void soon(std::string_view handle) { watch(std::string(handle)); }

    // [Fable F2] An ask with no answer backs the asking off; an answer brings it back.
    void unanswered() {
        {
            std::lock_guard<std::mutex> lock(poll_mu);
            schedule.unanswered(detail::IntentPollSchedule::Clock::now());
        }
        poll_cv.notify_all();
    }
    void answered() {
        std::lock_guard<std::mutex> lock(poll_mu);
        schedule.answered();
    }

    void stopPolling() noexcept {
        {
            std::lock_guard<std::mutex> lock(poll_mu);
            poll_stopping = true;
        }
        poll_cv.notify_all();
        if (poller.joinable() && poller.get_id() != std::this_thread::get_id()) poller.join();
    }

    void pollLoop() {
        std::unique_lock<std::mutex> lock(poll_mu);
        for (;;) {
            if (poll_stopping) return;
            const auto next = schedule.next();
            if (!next) {
                poll_cv.wait(lock);
                continue;
            }
            poll_cv.wait_until(lock, *next);
            if (poll_stopping) return;
            const auto due = schedule.due(detail::IntentPollSchedule::Clock::now());
            if (due.empty()) continue;
            lock.unlock();
            for (const auto& handle : due) {
                worker.post([this, handle] {
                    std::function<void(const std::string&)> cb;
                    {
                        std::lock_guard<std::mutex> l(events_mu);
                        cb = events.on_check;
                    }
                    if (cb) cb(handle);
                    std::lock_guard<std::mutex> l(poll_mu);
                    schedule.back(handle);  // asked about again from the next time on
                });
            }
            lock.lock();
        }
    }

    RouteClientOptions options;
    Worker worker;
    std::mutex events_mu;
    Events events;
    std::mutex poll_mu;
    std::condition_variable poll_cv;
    detail::IntentPollSchedule schedule;  // guarded by poll_mu
    bool poll_stopping = false;           // guarded by poll_mu
    std::thread poller;
    RouteHolder route;  // last: closed first, while the members its callbacks use still exist

    template <class Resp, class PrepareFn>
    Result<Resp> call(PrepareFn&& prepare, const char* what) {
        return callOn<Resp, IntentsModuleClient>(route, std::forward<PrepareFn>(prepare), options.timeout_ms, what);
    }
};

namespace {

template <class Resp, class FailureArm, class TicketArm>
Result<IntentTicket> ticketOf(Result<Resp> r) {
    if (!r) return unexpected(std::move(r).error());
    if (const auto* f = std::get_if<FailureArm>(&r->arm)) return unexpected(records::intentsFailure(f->failure));
    const auto& t = std::get<TicketArm>(r->arm);
    return IntentTicket{t.handle, t.receipt, t.state == ::intents::Request_state::Resolved};
}

}  // namespace

// A request that is not settled yet is asked about on the schedule.
Result<IntentTicket> RouteIntentsClient::watched(Result<IntentTicket> ticket) {
    if (ticket && !ticket->resolved) impl_->watch(ticket->handle);
    return ticket;
}

RouteIntentsClient::RouteIntentsClient(const Services& services, RouteClientOptions options, bool with_invoke)
    : impl_(std::make_unique<Impl>(services, std::move(options), with_invoke)) {}

RouteIntentsClient::~RouteIntentsClient() { close(); }

void RouteIntentsClient::close() noexcept {
    if (!impl_) return;
    impl_->route.close();
    impl_->stopPolling();
    impl_->worker.stop();
}

void RouteIntentsClient::setEvents(Events events) {
    std::lock_guard<std::mutex> lock(impl_->events_mu);
    impl_->events = std::move(events);
}

Result<IntentTicket> RouteIntentsClient::confirmInstall(const InstallRequestFields& fields) {
    const auto req = records::toConfirmInstall(fields);
    return watched(ticketOf<::intents::Confirm_install_response, ::intents::Confirm_install_response_AR_Map_failure,
                    ::intents::Confirm_install_response_AR_Map_handle_receipt_state>(
        impl_->call<::intents::Confirm_install_response>(
            [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_confirm_install(req, t, std::forward<decltype(cb)>(cb));
            },
            "confirm_install timed out")));
}

Result<IntentTicket> RouteIntentsClient::confirmUpgrade(const UpgradeRequestFields& fields) {
    const auto req = records::toConfirmUpgrade(fields);
    return watched(ticketOf<::intents::Confirm_upgrade_response, ::intents::Confirm_upgrade_response_AR_Map_failure,
                    ::intents::Confirm_upgrade_response_AR_Map_handle_receipt_state>(
        impl_->call<::intents::Confirm_upgrade_response>(
            [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_confirm_upgrade(req, t, std::forward<decltype(cb)>(cb));
            },
            "confirm_upgrade timed out")));
}

Result<IntentTicket> RouteIntentsClient::confirmUninstall(const UninstallRequestFields& fields) {
    const auto req = records::toConfirmUninstall(fields);
    return watched(ticketOf<::intents::Confirm_uninstall_response, ::intents::Confirm_uninstall_response_AR_Map_failure,
                    ::intents::Confirm_uninstall_response_AR_Map_handle_receipt_state>(
        impl_->call<::intents::Confirm_uninstall_response>(
            [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_confirm_uninstall(req, t, std::forward<decltype(cb)>(cb));
            },
            "confirm_uninstall timed out")));
}

Result<IntentTicket> RouteIntentsClient::invokeIntent(std::string_view intent,
                                                      std::span<const std::uint8_t> params_cbor,
                                                      std::string_view target_provider) {
    ::intents::Invoke_intent_request req;
    req.intent = std::string(intent);
    if (!params_cbor.empty()) req.params_cbor = std::vector<std::uint8_t>(params_cbor.begin(), params_cbor.end());
    if (!target_provider.empty()) req.target_provider = std::string(target_provider);
    return watched(ticketOf<::intents::Invoke_intent_response, ::intents::Invoke_intent_response_AR_Map_failure,
                    ::intents::Invoke_intent_response_AR_Map_handle_receipt_state>(
        impl_->call<::intents::Invoke_intent_response>(
            [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
                return c.prepare_invoke_intent(req, t, std::forward<decltype(cb)>(cb));
            },
            "invoke_intent timed out")));
}

Result<IntentOutcomeRecord> RouteIntentsClient::getIntentResult(std::string_view handle, std::string_view receipt) {
    ::intents::Get_intent_result_request req{std::string(handle), std::string(receipt)};
    auto r = impl_->call<::intents::Get_intent_result_response>(
        [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
            return c.prepare_get_intent_result(req, t, std::forward<decltype(cb)>(cb));
        },
        "get_intent_result timed out");
    if (!r) {  // no answer: asked again on the schedule, which backs off; the next ask opens a route again
        impl_->unanswered();
        return unexpected(std::move(r).error());
    }
    if (const auto* f = std::get_if<::intents::Get_intent_result_response_AR_Map_failure>(&r->arm)) {
        // Only a handle intents_module no longer knows ends the request (`PackageRequester::settle` ends it on
        // the same answer); any other failure is asked about again, as a call with no answer is.
        if (f->failure.code == ::intents::Error_code::Unknown_handle) impl_->forget(handle);
        else impl_->unanswered();
        return unexpected(records::intentsFailure(f->failure));
    }
    const auto& s = std::get<::intents::Get_intent_result_response_AR_Map_state>(r->arm);
    IntentOutcomeRecord outcome = records::fromOutcome(s.state, s.outcome);
    if (outcome.resolved) impl_->forget(handle);
    else impl_->answered();
    return outcome;
}

Result<bool> RouteIntentsClient::cancelIntent(std::string_view handle, std::string_view receipt) {
    ::intents::Cancel_intent_request req{std::string(handle), std::string(receipt)};
    auto r = impl_->call<::intents::Cancel_intent_response>(
        [&](IntentsModuleClient& c, std::uint64_t t, auto&& cb) {
            return c.prepare_cancel_intent(req, t, std::forward<decltype(cb)>(cb));
        },
        "cancel_intent timed out");
    // A cancel ends nothing here: the request leaves the schedule when `get_intent_result` reads its outcome
    // (intent_poll.hpp), and an accepted cancel brings that ask forward.
    if (!r) return unexpected(std::move(r).error());
    if (const auto* f = std::get_if<::intents::Cancel_intent_response_AR_Map_failure>(&r->arm)) {
        return unexpected(records::intentsFailure(f->failure));
    }
    const bool cancelled = std::get<::intents::Cancel_intent_response_AR_Map_cancelled>(r->arm).cancelled;
    if (cancelled) impl_->soon(handle);
    return cancelled;
}

}  // namespace logos::installer
