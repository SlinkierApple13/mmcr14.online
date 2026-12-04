#include "game/bot/bot_driver.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <utility>

namespace mmcr::bot {

namespace {

bool OffersActions(const Json::Value& message) {
    if (!message.isObject()) {
        return false;
    }
    const Json::Value& type = message["type"];
    if (!type.isString()) {
        return false;
    }
    const std::string type_name = type.asString();
    if (type_name != "session.snapshot" && type_name != "game.event") {
        return false;
    }
    const Json::Value* payload = message.isMember("payload") ? &message["payload"] : nullptr;
    if (payload == nullptr || !payload->isObject()) {
        return false;
    }
    const Json::Value& actions = (*payload)["viewer"]["available_actions"];
    return actions.isArray() && !actions.empty();
}

}  // namespace

BotDriver::BotDriver() : worker_(&BotDriver::run, this) {}

BotDriver::~BotDriver() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_one();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void BotDriver::attach(std::int64_t player_id, BotPolicyFn policy, int think_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    bots_[player_id] = Entry{policy, std::max(0, think_ms)};
}

void BotDriver::detach(std::int64_t player_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    bots_.erase(player_id);
}

bool BotDriver::is_bot(std::int64_t player_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return bots_.contains(player_id);
}

void BotDriver::deliver(std::int64_t player_id,
                        const Json::Value& message,
                        Submit submit,
                        Snapshot snapshot) {
    if (!OffersActions(message)) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = bots_.find(player_id);
    if (it == bots_.end() || it->second.policy == nullptr || !submit || !snapshot) {
        return;
    }
    queue_.push_back(Task{player_id, it->second.policy, it->second.think_ms,
                          std::move(submit), std::move(snapshot)});
    cv_.notify_one();
}

void BotDriver::run() {
    while (true) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_ && queue_.empty()) {
                return;
            }
            task = std::move(queue_.front());
            queue_.pop_front();
        }

        const auto snapshot = task.snapshot(task.player_id);
        if (!snapshot.ok()) {
            continue;  // session gone or player not seated yet
        }
        const std::optional<Json::Value> action = task.policy(snapshot.value());
        if (!action.has_value()) {
            continue;
        }
        if (task.think_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(task.think_ms));
        }
        task.submit(task.player_id, *action);
    }
}

}  // namespace mmcr::bot
