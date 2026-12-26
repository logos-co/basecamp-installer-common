// tests/cpp/tst_route_lease.cpp: the route clients on the SDK's lease (logos-sdk-cpp `RouteLease`; logos-sdk-common
// docs/ROUTE-LEASE.md), against a Runtime Control whose routes end (route_lease_mock.hpp). Proves:
// - R2: a renewal keeps the handle. A read ahead of the route's expiry renews first and runs on the same handle, which
//   lives on past its first end; a call whose wait is longer than the handle has left renews first too (R8: no handle
//   with less than the deadline left).
// - R4: after the route's end the next read opens a new route.
// - R7: a call refused with NOT_AUTHORISED or NOT_READY, at its preparation or in its answer, runs once more on
//   another handle; one answered TRANSPORT_ERROR never does, so a `confirm_install` never asks the person twice.
// - R6: the Package Manager's watch, which only waits, renews through its lease and stays on its handle. It moves,
//   with the hint's subscription, when the lease has another one: after a session that was not continued, after the
//   handle's own end on the same route (R4), and on the new route after the first one's end.
// - The hint's subscription ended by the Runtime, on a handle that lives, starts a new watch: after a pause, and after
//   a longer one each time it is refused, so never in a busy loop. The client's own stop starts none.
// - A closed client closes its routes and calls nothing.
#include <logos/installer/core/RouteClients.hpp>

#include "intents_module_client.hpp"
#include "logos_package_manager_client.hpp"
#include "route_lease_mock.hpp"

#include <atomic>
#include <chrono>
#include <iostream>

namespace {

using namespace logos::installer;
using namespace route_lease_mock;
using ::logos::sdk::ErrorCode;
namespace pm = ::logos::package_manager;

int g_failures = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n"; \
            ++g_failures;                                                                \
        }                                                                                \
    } while (0)

constexpr std::string_view kList = "list_installed_packages";
constexpr std::string_view kWatch = "watch_installed_packages";
constexpr std::string_view kConfirm = "confirm_install";

RouteClientOptions optionsOn(Stage& st, std::uint64_t timeout_ms = 1000) {
    RouteClientOptions o;
    o.timeout_ms = timeout_ms;
    o.lease_tick_ms = 5;
    o.route_set = [&st] { return st.route_set(); };
    o.clock = st.clock();
    return o;
}

Answer emptyPage() {
    pm::List_installed_packages_response r;
    r.arm = pm::List_installed_packages_response_AR_Map_packages{};
    return ok(r);
}

// The handles `method` ran on, in order, as indexes.
std::vector<std::size_t> ranOn(Stage& st, std::string_view method) { return st.rc.handles_with(method); }

void testReadsFollowTheLease() {
    std::cout << "[lease] Reads renew ahead of the expiry on one handle, and open a new route after its end (R2, R4)...\n";
    Stage st(60'000);
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kList ? emptyPage() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));

    CHECK(client.listInstalledPackages().has_value());
    CHECK(st.rc.establishes.load() == 1);
    CHECK(ranOn(st, kList) == std::vector<std::size_t>{0});

    // 4 s left: less than max(60 s / 10, 5 s), so due. The read renews first and runs on the same handle.
    st.rc.advance(56'000);
    CHECK(client.listInstalledPackages().has_value());
    CHECK(st.rc.renews.load() == 1);
    CHECK(st.rc.establishes.load() == 1);

    // Past the handle's first end, and nothing is due: the renewal has moved that end.
    st.rc.advance(10'000);
    CHECK(client.listInstalledPackages().has_value());
    CHECK(st.rc.renews.load() == 1);
    CHECK(st.rc.handle_count() == 1);
    CHECK(st.rc.handle(0).count(kList) == 3);

    // Past the renewed route's end with no use: the renewal is refused, and the read opens a new route.
    st.rc.advance(120'000);
    CHECK(client.listInstalledPackages().has_value());
    CHECK(st.rc.establishes.load() == 2);
    CHECK(ranOn(st, kList) == (std::vector<std::size_t>{0, 1}));
    CHECK(st.rc.handle(1).count(kList) == 1);
}

void testDeadline() {
    std::cout << "[lease] A call whose wait is longer than the handle has left renews first (R8)...\n";
    Stage st(600'000);  // due at 60 s left
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kList ? emptyPage() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st, 100'000));

    CHECK(client.listInstalledPackages().has_value());
    // 100 s left: not due by the validity, but less than the call's 100 s and the wait's 2 s more.
    st.rc.advance(500'000);
    CHECK(client.listInstalledPackages().has_value());
    CHECK(st.rc.renews.load() == 1);
    CHECK(st.rc.handle_count() == 1);
    CHECK(st.rc.handle(0).count(kList) == 2);
}

void testRetryOnlyWhatNeverRan() {
    std::cout << "[lease] Once more on another handle only when the call never reached the provider (R7)...\n";
    {
        // Refused at its preparation with NOT_AUTHORISED: again, on a renewed handle.
        Stage st(60'000);
        st.rc.set_respond([](std::string_view m, std::size_t) { return m == kList ? emptyPage() : fail(LOGOS_ERR_MODULE); });
        RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
        CHECK(client.listInstalledPackages().has_value());
        st.rc.handle(0).code.store(LOGOS_ERR_NOT_AUTHORISED);
        CHECK(client.listInstalledPackages().has_value());
        CHECK(st.rc.renews.load() == 1);
        CHECK(ranOn(st, kList) == (std::vector<std::size_t>{0, 1}));
    }
    {
        // Answered NOT_READY, then NOT_AUTHORISED: each again on another handle of the same route.
        Stage st(60'000);
        std::atomic<int> asked{0};
        st.rc.set_respond([&asked](std::string_view m, std::size_t) {
            if (m != kList) return fail(LOGOS_ERR_MODULE);
            const int n = asked.fetch_add(1);
            if (n == 1) return fail(LOGOS_ERR_NOT_READY);
            if (n == 3) return fail(LOGOS_ERR_NOT_AUTHORISED);
            return emptyPage();
        });
        RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
        CHECK(client.listInstalledPackages().has_value());  // handle 0
        CHECK(client.listInstalledPackages().has_value());  // 0 answers NOT_READY, then 1
        CHECK(client.listInstalledPackages().has_value());  // 1 answers NOT_AUTHORISED, then 2
        CHECK(asked.load() == 5);
        CHECK(st.rc.renews.load() == 2);
        CHECK(st.rc.establishes.load() == 1);
        CHECK(ranOn(st, kList) == (std::vector<std::size_t>{0, 1, 2}));
    }
    {
        // A `confirm_install` answered TRANSPORT_ERROR may have reached the person: never asked again.
        Stage st(60'000);
        st.rc.set_respond([](std::string_view, std::size_t) { return fail(LOGOS_ERR_TRANSPORT); });
        RouteIntentsClient client(::logos::sdk::Services{}, optionsOn(st), false);
        InstallRequestFields fields;
        fields.package_name = "demo";
        fields.version = "1.0.0";
        fields.signer_kid = "acme";
        auto r = client.confirmInstall(fields);
        CHECK(!r.has_value() && r.error().code == ErrorCode::Transport);
        CHECK(ranOn(st, kConfirm) == std::vector<std::size_t>{0});
        CHECK(st.rc.handle(0).count(kConfirm) == 1);
    }
    {
        // One answered NOT_READY never reached the provider: once more, on another handle, and no more.
        Stage st(60'000);
        st.rc.set_respond([](std::string_view, std::size_t) { return fail(LOGOS_ERR_NOT_READY); });
        RouteIntentsClient client(::logos::sdk::Services{}, optionsOn(st), false);
        InstallRequestFields fields;
        fields.package_name = "demo";
        fields.version = "1.0.0";
        fields.signer_kid = "acme";
        auto r = client.confirmInstall(fields);
        CHECK(!r.has_value() && r.error().code == ErrorCode::NotReady);
        CHECK(ranOn(st, kConfirm) == (std::vector<std::size_t>{0, 1}));
    }
}

void testWatchFollowsTheLease() {
    std::cout << "[lease] The watch renews on its handle, and moves when the lease has another one (R6)...\n";
    Stage st(60'000);
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kWatch ? held() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
    std::atomic<int> changed{0};
    CHECK(client.watchInstalledPackages([&] { changed.fetch_add(1); }).has_value());

    // On the first handle: the hint's subscription and one pending watch.
    CHECK(eventually([&] { return st.rc.handle(0).holds(kWatch) && st.rc.handle(0).subscriptions() == 1; }));
    CHECK(eventually([&] { return changed.load() == 1; }));  // the query after a watch starts
    const auto hint = ok(pm::Installed_packages_changed_event{}).bytes;
    st.rc.handle(0).deliver({}, hint);
    CHECK(eventually([&] { return changed.load() == 2; }));

    // Nothing else uses the watch's lease: its own tick renews it once due. The handle lives on past its first end,
    // and the watch and the subscription with it.
    st.rc.advance(56'000);
    CHECK(eventually([&] { return st.rc.handle(0).ends_at.load() == kT0 + 116'000; }));
    st.rc.advance(10'000);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(st.rc.renews.load() == 1);
    CHECK(st.rc.handle_count() == 1);
    CHECK(st.rc.handle(0).holds(kWatch));
    CHECK(st.rc.handle(0).count(kWatch) == 1);
    CHECK(st.rc.handle(0).subscriptions() == 1);
    CHECK(changed.load() == 2);  // the same watch, so no new query
    st.rc.handle(0).deliver({}, hint);
    CHECK(eventually([&] { return changed.load() == 3; }));

    // The next renewal makes a new handle beside the live one: the watch and the subscription move to it.
    st.rc.replace_next(0);
    st.rc.advance(46'000);
    CHECK(eventually([&] { return st.rc.handle(1).holds(kWatch) && st.rc.handle(1).subscriptions() == 1; }));
    CHECK(st.rc.renews.load() == 2);
    CHECK(st.rc.establishes.load() == 1);
    CHECK(st.rc.handle(0).cancelled(kWatch));
    CHECK(st.rc.handle(0).subscriptions() == 0);
    CHECK(eventually([&] { return changed.load() == 4; }));
    st.rc.handle(1).deliver({}, hint);
    CHECK(eventually([&] { return changed.load() == 5; }));

    // The renewal after it is a plain one: it moves the end of the new handle, and not of the one left behind. 2 s are
    // enough: the last renewal moved nothing for the lease, so it is due at once, after a pause of a quarter of the 4 s
    // that are left.
    st.rc.advance(2'000);
    CHECK(eventually([&] { return st.rc.handle(1).ends_at.load() == kT0 + 174'000; }));
    CHECK(st.rc.handle(0).ends_at.load() == kT0 + 116'000);
    CHECK(st.rc.renews.load() == 3);

    // The old handle's end changes nothing: no new route, no other watch.
    st.rc.handle(0).end(LOGOS_ERR_NOT_AUTHORISED);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(st.rc.establishes.load() == 1);
    CHECK(st.rc.renews.load() == 3);
    CHECK(st.rc.handle(1).count(kWatch) == 1);
    CHECK(ranOn(st, kWatch) == (std::vector<std::size_t>{0, 1}));

    // The end of the handle that the watch is on, while its route lives: the lease renews and makes another one, and
    // the watch and the subscription move to it. No route is opened (R4).
    st.rc.handle(1).end(LOGOS_ERR_TRANSPORT);
    CHECK(eventually([&] { return st.rc.handle(2).holds(kWatch) && st.rc.handle(2).subscriptions() == 1; }));
    CHECK(st.rc.renews.load() == 4);
    CHECK(st.rc.establishes.load() == 1);
    CHECK(st.rc.handle(2).route_id == st.rc.handle(1).route_id);
    CHECK(st.rc.handle(1).cancelled(kWatch));
    CHECK(ranOn(st, kWatch) == (std::vector<std::size_t>{0, 1, 2}));
    CHECK(eventually([&] { return changed.load() == 6; }));
    st.rc.handle(2).deliver({}, hint);
    CHECK(eventually([&] { return changed.load() == 7; }));

    // Past the route's end the renewal is refused: the lease opens a new route, and the watch moves there (R4).
    st.rc.advance(200'000);
    CHECK(eventually([&] { return st.rc.handle(3).holds(kWatch) && st.rc.handle(3).subscriptions() == 1; }));
    CHECK(st.rc.establishes.load() == 2);
    CHECK(st.rc.handle(2).cancelled(kWatch));
    CHECK(st.rc.handle(2).subscriptions() == 0);
    CHECK(ranOn(st, kWatch) == (std::vector<std::size_t>{0, 1, 2, 3}));
    client.stopWatching();
    CHECK(st.rc.handle(3).cancelled(kWatch));
}

void testTheRuntimeEndsTheHint() {
    std::cout << "[lease] A hint's subscription that the Runtime ends is made again, after a pause...\n";
    using Clock = std::chrono::steady_clock;
    const auto hint = ok(pm::Installed_packages_changed_event{}).bytes;
    Stage st(0);  // a route without an end, so that no renewal moves the watch
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kWatch ? held() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
    std::atomic<int> changed{0};
    CHECK(client.watchInstalledPackages([&] { changed.fetch_add(1); }).has_value());
    CHECK(eventually([&] { return st.rc.handle(0).holds(kWatch) && changed.load() == 1; }));

    // Ended once: after the first pause (1 s) a new subscription and a new call on the same handle, and a new query.
    const auto first = Clock::now();
    st.rc.handle(0).end_subscriptions(LOGOS_ERR_NOT_AUTHORISED);
    CHECK(eventually([&] { return st.rc.handle(0).count(kWatch) == 2 && st.rc.handle(0).holds(kWatch); }));
    CHECK(Clock::now() - first >= std::chrono::milliseconds(900));
    CHECK(st.rc.handle(0).cancelled(kWatch));
    CHECK(st.rc.handle(0).subscriptions() == 1);
    CHECK(st.rc.subscribes.load() == 2);
    CHECK(st.rc.renews.load() == 0);
    CHECK(st.rc.handle_count() == 1);
    CHECK(eventually([&] { return changed.load() == 2; }));
    st.rc.handle(0).deliver({}, hint);
    CHECK(eventually([&] { return changed.load() == 3; }));

    // Ended and then refused, as when the authority to receive the event is gone: tried again after 2 s, with no call
    // that would wait for hints that cannot come.
    const auto second = Clock::now();
    st.rc.subscribe_code.store(LOGOS_ERR_NOT_AUTHORISED);
    st.rc.handle(0).end_subscriptions(LOGOS_ERR_NOT_AUTHORISED);
    CHECK(eventually([&] { return st.rc.subscribes.load() == 3; }));
    CHECK(Clock::now() - second >= std::chrono::milliseconds(1900));
    CHECK(st.rc.handles_with(kWatch) == std::vector<std::size_t>{0});
    CHECK(st.rc.handle(0).count(kWatch) == 2);
    CHECK(!st.rc.handle(0).holds(kWatch));

    // The next pause is 4 s. A stop ends it, and nothing starts again.
    const auto stop = Clock::now();
    client.stopWatching();
    CHECK(Clock::now() - stop < std::chrono::milliseconds(3000));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(st.rc.subscribes.load() == 3);
    CHECK(st.rc.establishes.load() == 1);
    CHECK(changed.load() == 3);
}

void testAStopStartsNoWatch() {
    std::cout << "[lease] The client's own stop ends the hint's subscription and starts no watch...\n";
    Stage st(60'000);
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kWatch ? held() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
    CHECK(client.watchInstalledPackages([] {}).has_value());
    CHECK(eventually([&] { return st.rc.handle(0).holds(kWatch); }));
    client.stopWatching();
    CHECK(st.rc.handle(0).cancelled(kWatch));
    CHECK(st.rc.handle(0).subscriptions() == 0);

    // A watch started anew is that one alone: the first one's end is not taken for its own.
    CHECK(client.watchInstalledPackages([] {}).has_value());
    CHECK(eventually([&] { return st.rc.handle(0).count(kWatch) == 2 && st.rc.handle(0).holds(kWatch); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(st.rc.subscribes.load() == 2);
    CHECK(st.rc.handle(0).count(kWatch) == 2);
    CHECK(st.rc.handle(0).subscriptions() == 1);
}

void testClosed() {
    std::cout << "[lease] A closed client closes its routes and calls nothing...\n";
    Stage st(60'000);
    st.rc.set_respond([](std::string_view m, std::size_t) { return m == kList ? emptyPage() : fail(LOGOS_ERR_MODULE); });
    RoutePackageManagerClient client(::logos::sdk::Services{}, optionsOn(st));
    CHECK(client.listInstalledPackages().has_value());
    client.close();
    CHECK(st.rc.closes.load() == 1);
    auto r = client.listInstalledPackages();
    CHECK(!r.has_value() && r.error().code == ErrorCode::NotReady);
    CHECK(st.rc.handle(0).count(kList) == 1);
    CHECK(st.rc.establishes.load() == 1);
}

}  // namespace

int main() {
    testReadsFollowTheLease();
    testDeadline();
    testRetryOnlyWhatNeverRan();
    testWatchFollowsTheLease();
    testTheRuntimeEndsTheHint();
    testAStopStartsNoWatch();
    testClosed();

    if (g_failures != 0) {
        std::cerr << "ROUTE_LEASE_TESTS_FAILED: " << g_failures << " assertion(s)\n";
        return 1;
    }
    std::cout << "ROUTE_LEASE_TESTS_OK\n";
    return 0;
}
