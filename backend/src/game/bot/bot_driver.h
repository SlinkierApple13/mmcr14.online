#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include <jsoncpp/json/json.h>

#include "util/status_or.h"

namespace mmcr::bot {

// A bot policy: consumes the `session.snapshot` payload (exactly what a human
// client receives) and returns a `game.input` message, or nullopt when there
// is nothing to decide.
using BotPolicyFn = std::optional<Json::Value> (*)(const Json::Value& snapshot);

// Feeds server-to-player messages to attached bot players and submits their
// decisions back through GameHub::handle_message on a worker thread, so bots
// never re-enter the session synchronously while it holds its state lock.
//
// The driver asks for a fresh snapshot at decision time (see SnapshotFn):
// live game.event messages only carry the viewer's action list, not the full
// table state, and bots must see the same table a reconnecting human would.
class BotDriver {
public:
    using Submit = std::function<void(std::int64_t player_id, const Json::Value& message)>;
    using Snapshot = std::function<util::StatusOr<Json::Value>(std::int64_t player_id)>;

    BotDriver();
    ~BotDriver();

    BotDriver(const BotDriver&) = delete;
    BotDriver& operator=(const BotDriver&) = delete;

    void attach(std::int64_t player_id, BotPolicyFn policy, int think_ms);
    void detach(std::int64_t player_id);
    [[nodiscard]] bool is_bot(std::int64_t player_id) const;

    // Called instead of the websocket transport for registered bot players.
    // Enqueues a decision task when the message offers the bot actions.
    void deliver(std::int64_t player_id,
                 const Json::Value& message,
                 Submit submit,
                 Snapshot snapshot);

private:
    struct Entry {
        BotPolicyFn policy{nullptr};
        int think_ms{0};
    };

    struct Task {
        std::int64_t player_id{0};
        BotPolicyFn policy{nullptr};
        int think_ms{0};
        Submit submit{};
        Snapshot snapshot{};
    };

    void run();

    mutable std::mutex mutex_;
    std::unordered_map<std::int64_t, Entry> bots_;
    std::deque<Task> queue_;
    std::condition_variable cv_;
    std::thread worker_;
    bool stopping_{false};
};

}  // namespace mmcr::bot
