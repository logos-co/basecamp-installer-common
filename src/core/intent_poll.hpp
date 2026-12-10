// intent_poll.hpp: when the intents client asks again about a request it raised.
//
// `intent_resolved_event` is a broadcast, and no rule lets a backend receive it (it is not in Fable's
// table, and managed mode writes no such rule until it is ruled on; basecamp-fixes, 2026-12-10). So nothing
// waits for it: the client asks `get_intent_result` about each request it raised that is not settled,
// 1 s after the request, then 2 s later, then every 4 s, and from 1 s again whenever another request is
// raised. A request leaves the schedule when intents_module answers about it: settled, a failure (an
// unknown or expired handle, a wrong receipt) or cancelled. A call that got no answer leaves it in.
//
// [Fable F2] A route that ended (an expiry, a provider restart) is opened again by the next ask, since every
// call goes through the route holder. While asks get no answer, the asking backs off: 8 s, 16 s, then every
// 30 s, until one is answered, when it is every 4 s again. A request that intents_module no longer knows
// after that is settled as "outcome not known", never as failed (`PackageRequester::settle`).
// [IMPL] the intervals.
#ifndef LOGOS_INSTALLER_CORE_INTENT_POLL_HPP
#define LOGOS_INSTALLER_CORE_INTENT_POLL_HPP

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace logos::installer::detail {

class IntentPollSchedule {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds kFirst{1000};
    static constexpr std::chrono::milliseconds kLongest{4000};
    static constexpr std::chrono::milliseconds kNoAnswerLongest{30000};

    // A request was raised and is not settled.
    void watch(const std::string& handle, Clock::time_point now) {
        handles_.insert(handle);
        interval_ = kFirst;
        next_ = now + interval_;
        last_unanswered_.reset();
    }

    // An ask got no answer (no route, a transport failure, a timeout): ask less often. The asks of one
    // round (within `kFirst` of each other) count once.
    void unanswered(Clock::time_point now) {
        if (handles_.empty()) return;
        if (last_unanswered_ && now - *last_unanswered_ < kFirst) return;
        last_unanswered_ = now;
        interval_ = std::min(std::max(interval_, kLongest) * 2, kNoAnswerLongest);
        next_ = now + interval_;
    }

    // An ask was answered (still pending): every 4 s again.
    void answered() {
        last_unanswered_.reset();
        if (interval_ > kLongest) interval_ = kLongest;
    }

    // intents_module answered about it.
    void forget(const std::string& handle) {
        handles_.erase(handle);
        if (handles_.empty()) next_.reset();
    }

    // When to ask next: never while nothing is outstanding.
    std::optional<Clock::time_point> next() const { return handles_.empty() ? std::nullopt : next_; }

    // The handles to ask about at `now`, once their time has come; the next time counts from `now`.
    std::vector<std::string> due(Clock::time_point now) {
        if (handles_.empty() || !next_ || now < *next_) return {};
        if (interval_ < kLongest) interval_ = std::min(interval_ * 2, kLongest);  // a backoff stays
        next_ = now + interval_;
        return {handles_.begin(), handles_.end()};
    }

    std::size_t size() const { return handles_.size(); }

private:
    std::set<std::string> handles_;
    std::chrono::milliseconds interval_{kFirst};
    std::optional<Clock::time_point> next_;
    std::optional<Clock::time_point> last_unanswered_;
};

}  // namespace logos::installer::detail

#endif
