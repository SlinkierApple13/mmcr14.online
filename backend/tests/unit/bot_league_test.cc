#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <numeric>
#include <vector>

#include <gtest/gtest.h>
#include <jsoncpp/json/json.h>

#include "auth/service.h"
#include "game/bot/qingque_bot.h"
#include "game/hub/hub.h"
#include "random/seed.h"

#define private public
#include "game/engine/session.h"
#undef private

namespace mmcr::game {
void GameHub::send_to_player(std::int64_t, const Json::Value&, int) {}
void GameHub::send_to_spectators(std::int64_t, const Json::Value&, int) {}
void GameHub::notify_session_lists_changed() {}
}  // namespace mmcr::game

namespace mmcr::bot {
namespace {

using mmcr::game::ActiveSession;
using mmcr::game::GameConfig;
using mmcr::game::PendingStatus;

using BotPolicyFn = std::optional<Json::Value> (*)(const Json::Value&);

struct LeagueHarness {
    explicit LeagueHarness(GameConfig config, std::uint64_t game_index) {
        seed.RecordTraffic(game_index + 1);
        players = {std::make_shared<auth::PlayerProfile>(auth::PlayerProfile{901, "BotA"}),
                   std::make_shared<auth::PlayerProfile>(auth::PlayerProfile{902, "BotB"}),
                   std::make_shared<auth::PlayerProfile>(auth::PlayerProfile{903, "BotC"}),
                   std::make_shared<auth::PlayerProfile>(auth::PlayerProfile{904, "BotD"})};
        for (std::size_t i = 0; i < players.size(); ++i) {
            player_ptrs[i] = auth::PlayerProfilePtr(players[i]);
        }
        config.recorded = false;
        config.unranked = true;
        session = std::make_unique<ActiveSession>(&seed, nullptr, 1, player_ptrs,
                                                  std::move(config), nullptr);
        stop_timers();
    }

    // Policy per player index (0-3). The engine rotates (and periodically
    // shuffles) seats between rounds, so policies must follow players, not
    // seat indices.
    using PlayerPolicies = std::array<BotPolicyFn, 4>;

    int seat_of_player(std::int64_t player_id) const {
        for (int seat = 0; seat < 4; ++seat) {
            if (session->seats_[seat].player.matches(player_id)) {
                return seat;
            }
        }
        return -1;
    }

    int player_index_of(std::int64_t player_id) const {
        for (int index = 0; index < 4; ++index) {
            if (players[static_cast<std::size_t>(index)]->player_id == player_id) {
                return index;
            }
        }
        return -1;
    }

    void stop_timers() {
        session->transition_timer_.stop();
        for (auto& timer : session->pending_start_timers_) {
            timer.stop();
        }
    }

    void step_once() {
        EXPECT_TRUE(session->state_.next_transition.has_value());
        session->execute_transition();
        stop_timers();
    }

    bool seat_pending(int seat) const {
        const auto status =
            session->scheduled_pending_[seat].value_or(session->seats_[seat].pending);
        return status == PendingStatus::kPendingPrimary ||
               status == PendingStatus::kPendingSecondary;
    }

    // Plays the whole game with the given per-player policies; returns final
    // scores indexed by player. Returns false (with a test failure) if the
    // game wedges instead of finishing.
    bool play(const PlayerPolicies& policies, std::array<int, 4>& out_scores_by_player) {
        const bool verbose = std::getenv("LEAGUE_VERBOSE") != nullptr;
        std::array<int, 4> last_scores{};
        int last_round = 0;
        int steps = 0;
        while (!session->lifecycle_.ended) {
            bool any_pending = false;
            for (int seat = 0; seat < 4; ++seat) {
                if (!seat_pending(seat)) {
                    continue;
                }
                any_pending = true;
                const std::int64_t player_id =
                    session->seats_[seat].player.player_id();
                const int player_index = player_index_of(player_id);
                if (player_index < 0) {
                    continue;
                }
                const Json::Value snapshot = session->build_snapshot_for_player(seat);
                const Json::Value& actions = snapshot["viewer"]["available_actions"];
                if (!actions.isArray() || actions.empty()) {
                    continue;
                }
                const std::optional<Json::Value> action = policies[player_index](snapshot);
                if (!action.has_value()) {
                    continue;
                }
                const auto status = session->handle_message(player_id, *action);
                EXPECT_TRUE(status.ok()) << "player " << player_id << " (seat " << seat
                                          << ") input rejected ("
                                          << (*action)["payload"]["kind"].asString()
                                          << "): " << status.DebugString();
                if (!status.ok() && verbose) {
                    std::cout << "  reject player " << player_id << " kind "
                              << (*action)["payload"]["kind"].asString() << " stage "
                              << snapshot["state"]["stage_counter"].asUInt64() << ": "
                              << status.DebugString() << "\n";
                }
                if (!status.ok()) {
                    return false;
                }
            }
            if (session->state_.next_transition.has_value()) {
                step_once();
                ++steps;
                if (steps >= 200000) {
                    ADD_FAILURE() << "league game did not converge";
                    return false;
                }
                last_round = static_cast<int>(session->state_.round_counter);
                // tally wins: any seat whose score strictly increased since
                // the previous transition won something
                for (int seat = 0; seat < 4; ++seat) {
                    if (session->seats_[seat].score > last_scores[seat]) {
                        const int player_index =
                            player_index_of(session->seats_[seat].player.player_id());
                        if (player_index >= 0) {
                            ++wins_by_player[player_index];
                            if (verbose) {
                                std::cout << "  WIN player " << player_index << " ("
                                          << (policies[player_index] == QingqueHeuristicBotAct
                                                  ? "heuristic"
                                                  : "tsumogiri")
                                          << ") +" << (session->seats_[seat].score -
                                                       last_scores[seat])
                                          << "\n";
                            }
                        }
                    }
                }
                last_scores = {session->seats_[0].score, session->seats_[1].score,
                               session->seats_[2].score, session->seats_[3].score};
                continue;
            }
            if (session->lifecycle_.ended) {
                break;
            }
            ADD_FAILURE() << "league game wedged (pending seats: " << any_pending << ")";
            return false;
        }
        for (int player_index = 0; player_index < 4; ++player_index) {
            const int seat = seat_of_player(players[static_cast<std::size_t>(player_index)]->player_id);
            out_scores_by_player[player_index] = seat >= 0
                ? session->seats_[seat].score
                : session->lifecycle_.final_scores[seat];
        }
        return true;
    }

    random::SeedContainer seed;
    std::array<std::shared_ptr<auth::PlayerProfile>, 4> players;
    std::array<auth::PlayerProfilePtr, 4> player_ptrs{};
    std::unique_ptr<ActiveSession> session;
    std::array<int, 4> wins_by_player{};
};

struct LeagueSummary {
    int games = 0;
    double mean = 0.0;
    double sd = 0.0;
    double t = 0.0;
    double p_one_sided = 1.0;
    int wins = 0;
    int losses = 0;
};

LeagueSummary Summarise(const std::vector<int>& samples) {
    LeagueSummary out;
    out.games = static_cast<int>(samples.size());
    const double n = static_cast<double>(samples.size());
    const double sum = std::accumulate(samples.begin(), samples.end(), 0.0);
    out.mean = sum / n;
    double sq = 0.0;
    for (const int value : samples) {
        sq += (value - out.mean) * (value - out.mean);
    }
    out.sd = std::sqrt(sq / std::max(1.0, n - 1.0));
    if (out.sd > 0.0) {
        out.t = out.mean / (out.sd / std::sqrt(n));
    }
    // one-sided normal approximation (n is in the hundreds)
    out.p_one_sided = 0.5 * std::erfc(out.t / std::sqrt(2.0));
    for (const int value : samples) {
        if (value > 0) {
            ++out.wins;
        } else if (value < 0) {
            ++out.losses;
        }
    }
    return out;
}

GameConfig LeagueConfig() {
    GameConfig config;
    config.round_count = 4;  // one full dealer rotation per game
    return config;
}

LeagueHarness::PlayerPolicies HeuristicAt(int player_index) {
    LeagueHarness::PlayerPolicies policies{};
    for (int i = 0; i < 4; ++i) {
        policies[i] = i == player_index ? QingqueHeuristicBotAct : TsumogiriBotAct;
    }
    return policies;
}

}  // namespace

// One heuristic player against three tsumogiri baselines. Policies follow
// players across the engine's seat rotation, so the attribution below cannot
// be confounded by dealer / seat shuffling.
TEST(QingqueBotLeagueTest, HeuristicBeatsTsumogiriBaseline) {
    const char* env_games = std::getenv("LEAGUE_GAMES");
    const int kGamesPerPlayer = env_games != nullptr ? std::max(1, std::atoi(env_games)) : 30;
    std::vector<int> samples;
    samples.reserve(kGamesPerPlayer * 4);
    std::array<int, 4> heuristic_wins{};
    for (int player = 0; player < 4; ++player) {
        for (int game = 0; game < kGamesPerPlayer; ++game) {
            LeagueHarness harness(LeagueConfig(),
                                  static_cast<std::uint64_t>(kGamesPerPlayer * 4 + game));
            std::array<int, 4> scores{};
            ASSERT_TRUE(harness.play(HeuristicAt(player), scores));
            ASSERT_EQ(0, std::accumulate(scores.begin(), scores.end(), 0))
                << "game scores must stay zero-sum";
            samples.push_back(scores[player]);
            heuristic_wins[player] += harness.wins_by_player[player];
            if (std::getenv("LEAGUE_VERBOSE") != nullptr) {
                std::cout << "  GAME heuristic=player" << player << " scores"
                          << " p0=" << scores[0] << " p1=" << scores[1]
                          << " p2=" << scores[2] << " p3=" << scores[3] << "\n";
            }
        }
    }
    const int heuristic_win_total =
        std::accumulate(heuristic_wins.begin(), heuristic_wins.end(), 0);
    const LeagueSummary summary = Summarise(samples);
    std::cout << "[league] heuristic vs 3x tsumogiri: games=" << summary.games
              << " mean=" << summary.mean << " sd=" << summary.sd << " t=" << summary.t
              << " p=" << summary.p_one_sided << " W/L=" << summary.wins << "/" << summary.losses
              << " heuristic round wins=" << heuristic_win_total << "\n";
    EXPECT_GT(summary.mean, 0.0);
    EXPECT_LT(summary.p_one_sided, 0.01);
}

// Control: four identical baselines must not show a systematic player edge.
TEST(QingqueBotLeagueTest, TsumogiriControlIsBalanced) {
    constexpr int kGames = 30;
    std::vector<int> samples;
    samples.reserve(kGames);
    for (int game = 0; game < kGames; ++game) {
        LeagueHarness harness(LeagueConfig(), static_cast<std::uint64_t>(1000 + game));
        std::array<int, 4> scores{};
        ASSERT_TRUE(harness.play(LeagueHarness::PlayerPolicies{
                        TsumogiriBotAct, TsumogiriBotAct, TsumogiriBotAct, TsumogiriBotAct},
                        scores));
        ASSERT_EQ(0, std::accumulate(scores.begin(), scores.end(), 0));
        samples.push_back(scores[0]);
    }
    const LeagueSummary summary = Summarise(samples);
    std::cout << "[league] tsumogiri control (seat 0): games=" << summary.games
              << " mean=" << summary.mean << " sd=" << summary.sd << " t=" << summary.t << "\n";
    // With identical policies any residual mean comes from dealer rotation
    // asymmetries and seed noise; keep a loose bound so this documents the
    // harness balance instead of flaking on the tail.
    EXPECT_LT(std::abs(summary.mean), 3.0 * summary.sd / std::sqrt(static_cast<double>(kGames)) + 5.0);
}

}  // namespace mmcr::bot
