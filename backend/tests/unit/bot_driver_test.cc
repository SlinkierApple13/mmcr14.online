#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>
#include <jsoncpp/json/json.h>

#include "game/bot/bot_driver.h"
#include "game/bot/qingque_bot.h"

namespace mmcr::bot {
namespace {

Json::Value EnvelopeWithActions(const char* type, int action_count) {
    Json::Value message(Json::objectValue);
    message["version"] = 1;
    message["type"] = std::string(type);
    Json::Value payload(Json::objectValue);
    Json::Value actions(Json::arrayValue);
    for (int i = 0; i < action_count; ++i) {
        Json::Value action(Json::objectValue);
        action["kind"] = "discard_tile";
        actions.append(std::move(action));
    }
    payload["viewer"]["available_actions"] = std::move(actions);
    message["payload"] = std::move(payload);
    return message;
}

// A minimal snapshot the tsumogiri policy can parse: seat 0 holds one tile
// and is offered a discard.
Json::Value OneTileSnapshot() {
    Json::Value snapshot(Json::objectValue);
    snapshot["state"]["stage_counter"] = Json::UInt64(3);
    Json::Value seats(Json::arrayValue);
    Json::Value seat(Json::objectValue);
    seat["seat_index"] = 0;
    Json::Value hand(Json::arrayValue);
    hand.append(Json::UInt(0x41));  // 1m
    seat["hand_tiles"] = hand;
    seat["drawn_tile"] = Json::UInt(0x42);  // 2m drawn
    seat["discard_pile"] = Json::Value(Json::arrayValue);
    seat["melds"] = Json::Value(Json::arrayValue);
    seats.append(std::move(seat));
    snapshot["seats"] = std::move(seats);
    Json::Value actions(Json::arrayValue);
    Json::Value action(Json::objectValue);
    action["kind"] = "discard_tile";
    actions.append(std::move(action));
    snapshot["viewer"]["seat_index"] = 0;
    snapshot["viewer"]["available_actions"] = std::move(actions);
    return snapshot;
}

struct SubmitRecorder {
    std::mutex mutex;
    std::condition_variable cv;
    std::vector<std::pair<std::int64_t, std::string>> messages;

    void record(std::int64_t player_id, const Json::Value& message) {
        std::lock_guard<std::mutex> lock(mutex);
        messages.emplace_back(player_id, message["payload"]["kind"].asString());
        cv.notify_all();
    }

    bool wait_for(std::size_t count, int timeout_ms) {
        std::unique_lock<std::mutex> lock(mutex);
        return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, count] {
            return messages.size() >= count;
        });
    }
};

TEST(BotDriverTest, DeliversDecisionsForActionMessagesOnly) {
    BotDriver driver;

    SubmitRecorder recorder;
    const auto snapshot_of = [](std::int64_t) {
        return util::StatusOr<Json::Value>(OneTileSnapshot());
    };

    // Not attached: nothing happens.
    driver.deliver(7, EnvelopeWithActions("game.event", 1),
                   [&](std::int64_t id, const Json::Value& m) { recorder.record(id, m); },
                   snapshot_of);
    EXPECT_FALSE(recorder.wait_for(1, 150));
    EXPECT_TRUE(recorder.messages.empty());

    // Attached, but the message offers no actions.
    driver.attach(7, &TsumogiriBotAct, 0);
    driver.deliver(7, EnvelopeWithActions("game.event", 0),
                   [&](std::int64_t id, const Json::Value& m) { recorder.record(id, m); },
                   snapshot_of);
    EXPECT_FALSE(recorder.wait_for(1, 150));
    EXPECT_TRUE(recorder.messages.empty());

    // Attached with actions: the tsumogiri discards the drawn tile.
    driver.deliver(7, EnvelopeWithActions("session.snapshot", 1),
                   [&](std::int64_t id, const Json::Value& m) { recorder.record(id, m); },
                   snapshot_of);
    EXPECT_TRUE(recorder.wait_for(1, 1000));
    ASSERT_EQ(1U, recorder.messages.size());
    EXPECT_EQ(7, recorder.messages[0].first);
    EXPECT_EQ("discard_tile", recorder.messages[0].second);

    // Detached again: silent.
    driver.detach(7);
    driver.deliver(7, EnvelopeWithActions("game.event", 1),
                   [&](std::int64_t id, const Json::Value& m) { recorder.record(id, m); },
                   snapshot_of);
    EXPECT_FALSE(recorder.wait_for(2, 150));  // no second decision may arrive
    EXPECT_EQ(1U, recorder.messages.size());
}

TEST(BotDriverTest, SkipsWhenSnapshotUnavailable) {
    BotDriver driver;
    SubmitRecorder recorder;
    const auto failing_snapshot = [](std::int64_t) {
        return util::StatusOr<Json::Value>(
            util::Status::NotFound("机器人不在对局中"));
    };
    driver.attach(9, &TsumogiriBotAct, 0);
    driver.deliver(9, EnvelopeWithActions("game.event", 1),
                   [&](std::int64_t id, const Json::Value& m) { recorder.record(id, m); },
                   failing_snapshot);
    EXPECT_FALSE(recorder.wait_for(1, 200));
    EXPECT_TRUE(recorder.messages.empty());
}

}  // namespace
}  // namespace mmcr::bot
