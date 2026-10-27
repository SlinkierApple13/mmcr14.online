#include <array>
#include <cstdint>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

#include <gtest/gtest.h>
#include <jsoncpp/json/json.h>

#include "game/bot/qingque_bot.h"
#include "game/bot/shanten.h"

namespace mmcr::bot {
namespace {

// suit char 'm'/'p'/'s' or honour 'E','S','W','N','C','F','P', 1-based rank
mahjong::tile_t Tile(char suit, int rank = 1) {
    switch (suit) {
        case 'm': return static_cast<mahjong::tile_t>(0b01000000u | rank);
        case 'p': return static_cast<mahjong::tile_t>(0b01100000u | rank);
        case 's': return static_cast<mahjong::tile_t>(0b11000000u | rank);
        default: break;
    }
    switch (suit) {
        case 'E': return 0b10100001u;
        case 'S': return 0b10100010u;
        case 'W': return 0b10100011u;
        case 'N': return 0b10100100u;
        case 'C': return 0b10110101u;
        case 'F': return 0b10110110u;
        case 'P': return 0b10110111u;
        default: return mahjong::tile::invalid;
    }
}

std::vector<mahjong::tile_t> Tiles(std::initializer_list<std::pair<char, int>> tiles) {
    std::vector<mahjong::tile_t> out;
    out.reserve(tiles.size());
    for (const auto& [suit, rank] : tiles) {
        out.push_back(Tile(suit, rank));
    }
    return out;
}

BotView MakeView(int seat, const std::vector<mahjong::tile_t>& closed,
                 const std::vector<BotMeld>& melds = {}) {
    BotView view;
    view.seat = seat;
    view.closed = closed;
    view.melds = melds;
    for (const mahjong::tile_t tile : closed) {
        ++view.visible[QingqueShanten::IndexOf(tile)];
    }
    return view;
}

TEST(QingqueBotShantenTest, KnowsTheWinningForms) {
    QingqueShanten shanten;

    // Complete standard hand.
    EXPECT_EQ(-1, shanten.shanten(QingqueShanten::CountsFromTiles(Tiles({
                      {'m', 1}, {'m', 2}, {'m', 3},
                      {'p', 4}, {'p', 5}, {'p', 6},
                      {'s', 7}, {'s', 8}, {'s', 9},
                      {'C', 1}, {'C', 1},
                      {'m', 5}, {'m', 5}, {'m', 5}})),
                   0));

    // Tenpai: drop the east wind to wait on 4m/7m.
    EXPECT_EQ(0, shanten.shanten(QingqueShanten::CountsFromTiles(Tiles({
                     {'m', 1}, {'m', 2}, {'m', 3},
                     {'p', 4}, {'p', 5}, {'p', 6},
                     {'s', 7}, {'s', 8}, {'s', 9},
                     {'C', 1}, {'C', 1},
                     {'m', 5}, {'m', 6}, {'E', 1}})),
                  0));

    // Seven pairs: six pairs + two singles is tenpai at 6 - 6 = 0.
    EXPECT_EQ(0, shanten.shanten(QingqueShanten::CountsFromTiles(Tiles({
                     {'m', 1}, {'m', 1}, {'m', 2}, {'m', 2}, {'m', 3}, {'m', 3},
                     {'p', 1}, {'p', 1}, {'p', 2}, {'p', 2}, {'p', 3}, {'p', 3},
                     {'s', 9}, {'E', 1}})),
                  0));

    // Thirteen orphans: 11 kinds with a pair = 13 - 11 - 1 = 1-shanten.
    std::vector<mahjong::tile_t> orphans{
        Tile('m', 1), Tile('m', 9), Tile('p', 1), Tile('p', 9), Tile('s', 1), Tile('s', 9),
        Tile('E'), Tile('S'), Tile('W'), Tile('N'), Tile('C'), Tile('m', 1), Tile('p', 9)};
    EXPECT_EQ(1, shanten.shanten(QingqueShanten::CountsFromTiles(orphans), 0));

    // After a declared meld the concealed set evaluates toward the standard
    // form only (no seven pairs / orphans): 11 tiles + 1 meld, tenpai.
    const std::vector<mahjong::tile_t> concealed_after_claim{
        Tile('p', 4), Tile('p', 5), Tile('p', 6), Tile('s', 7), Tile('s', 8), Tile('s', 9),
        Tile('C', 1), Tile('C', 1), Tile('m', 5), Tile('m', 6), Tile('E', 1)};
    EXPECT_EQ(0, shanten.shanten(QingqueShanten::CountsFromTiles(concealed_after_claim), 1));
}

TEST(QingqueBotDiscardTest, DiscardsTheLonelyHonourToReachTenpai) {
    QingqueShanten shanten;
    // Ported from OpenMahjongC qingque-heuristic-ai tests: three melds + pair
    // + 56m partial + lone east. Discarding east reaches tenpai on 4m/7m.
    const BotView view = MakeView(0, Tiles({
        {'m', 1}, {'m', 2}, {'m', 3},
        {'p', 4}, {'p', 5}, {'p', 6},
        {'s', 7}, {'s', 8}, {'s', 9},
        {'C', 1}, {'C', 1},
        {'m', 5}, {'m', 6}, {'E', 1}}));
    const std::optional<mahjong::tile_t> discard = ChooseQingqueDiscard(shanten, view);
    ASSERT_TRUE(discard.has_value());
    EXPECT_EQ(Tile('E'), *discard);
}

TEST(QingqueBotDiscardTest, PrefersSevenPairsTenpaiOverBreakingAPair) {
    QingqueShanten shanten;
    // Six pairs + two singles: discarding a single keeps the seven-pairs
    // tenpai; breaking any pair falls back to 1-shanten.
    const BotView view = MakeView(0, Tiles({
        {'m', 1}, {'m', 1},
        {'m', 2}, {'m', 2},
        {'m', 3}, {'m', 3},
        {'p', 1}, {'p', 1},
        {'p', 2}, {'p', 2},
        {'p', 3}, {'p', 3},
        {'s', 9}, {'E', 1}}));
    const std::optional<mahjong::tile_t> discard = ChooseQingqueDiscard(shanten, view);
    ASSERT_TRUE(discard.has_value());
    EXPECT_TRUE(*discard == Tile('s', 9) || *discard == Tile('E'))
        << "expected a lone single, got tile code " << static_cast<unsigned>(*discard);
}

TEST(QingqueBotDiscardTest, PrefersTheRicherTenpai) {
    QingqueShanten shanten;
    // Pinzu flush fragment: discarding the lone east keeps a pure pinzu
    // tenpai with a high best ξ; discarding any pin splits the suit and
    // settles for a cheaper shape.
    const BotView view = MakeView(0, Tiles({
        {'p', 1}, {'p', 2}, {'p', 3},
        {'p', 2}, {'p', 3}, {'p', 4},
        {'p', 5}, {'p', 6}, {'p', 7},
        {'p', 7}, {'p', 8}, {'p', 9},
        {'p', 9}, {'E', 1}}));
    const std::optional<mahjong::tile_t> discard = ChooseQingqueDiscard(shanten, view);
    ASSERT_TRUE(discard.has_value());
    EXPECT_EQ(Tile('E'), *discard);
}

TEST(QingqueBotClaimTest, AcceptsOnlyShantenReducingClaims) {
    QingqueShanten shanten;

    // 1-shanten hand that becomes tenpai on the pung of C.
    const std::vector<mahjong::tile_t> closed = Tiles({
        {'m', 1}, {'m', 2}, {'m', 3},
        {'p', 4}, {'p', 5}, {'p', 6},
        {'s', 7}, {'s', 8}, {'s', 9},
        {'C', 1}, {'C', 1}, {'E', 1}, {'S', 1}});
    const std::array<int, 34> counts = QingqueShanten::CountsFromTiles(closed);
    const int before = shanten.shanten(counts, 0);
    ASSERT_EQ(1, before);

    // Pung of C: removes the pair, but the remaining 11 tiles keep the two
    // other melds and pair candidates; the best discard afterwards is a
    // honour, leaving tenpai.
    const int after_pung = PostClaimShanten(shanten, counts, 1, {Tile('C'), Tile('C')}, true);
    EXPECT_LT(after_pung, before);

    // Claiming the lone east instead (two tiles needed, only one held) is
    // not formable from this hand.
    const int after_bad = PostClaimShanten(shanten, counts, 1, {Tile('E'), Tile('E')}, true);
    EXPECT_GE(after_bad, 100);
}

// ── protocol-level policy behaviour on crafted snapshots ───────────────────

Json::Value MakeSnapshot(int seat,
                         const std::vector<mahjong::tile_t>& hand,
                         bool has_drawn,
                         mahjong::tile_t drawn,
                         const std::vector<const char*>& action_kinds,
                         std::uint64_t stage_counter = 7) {
    Json::Value snapshot(Json::objectValue);
    Json::Value state(Json::objectValue);
    state["stage_counter"] = Json::UInt64(stage_counter);
    snapshot["state"] = state;

    Json::Value seats(Json::arrayValue);
    for (int i = 0; i < 4; ++i) {
        Json::Value seat_entry(Json::objectValue);
        seat_entry["seat_index"] = i;
        seat_entry["discard_pile"] = Json::Value(Json::arrayValue);
        seat_entry["melds"] = Json::Value(Json::arrayValue);
        if (i == seat) {
            Json::Value tiles(Json::arrayValue);
            for (const mahjong::tile_t tile : hand) {
                tiles.append(Json::UInt(tile));
            }
            seat_entry["hand_tiles"] = tiles;
            if (has_drawn) {
                seat_entry["drawn_tile"] = Json::UInt(drawn);
            } else {
                seat_entry["drawn_tile"] = Json::Value(Json::nullValue);
            }
        }
        seats.append(seat_entry);
    }
    snapshot["seats"] = seats;

    Json::Value viewer(Json::objectValue);
    viewer["seat_index"] = seat;
    Json::Value actions(Json::arrayValue);
    for (const char* kind : action_kinds) {
        Json::Value action(Json::objectValue);
        action["kind"] = std::string(kind);
        actions.append(action);
    }
    viewer["available_actions"] = actions;
    snapshot["viewer"] = viewer;
    return snapshot;
}

TEST(QingqueBotPolicyTest, TsumogiriDiscardsTheDrawnTile) {
    const std::vector<mahjong::tile_t> hand = Tiles({{'m', 1}, {'m', 2}, {'p', 9}});
    const Json::Value snapshot =
        MakeSnapshot(1, hand, true, Tile('s', 3), {"discard_tile", "concealed_kong"});
    const std::optional<Json::Value> action = TsumogiriBotAct(snapshot);
    ASSERT_TRUE(action.has_value());
    EXPECT_EQ("game.input", (*action)["type"].asString());
    EXPECT_EQ("discard_tile", (*action)["payload"]["kind"].asString());
    EXPECT_EQ(static_cast<unsigned>(Tile('s', 3)), (*action)["payload"]["tile"].asUInt());
    EXPECT_TRUE((*action)["payload"]["use_drawn_tile"].asBool());
}

TEST(QingqueBotPolicyTest, TsumogiriNeverClaims) {
    const Json::Value snapshot = MakeSnapshot(2, Tiles({{'m', 1}, {'p', 9}}), false,
                                              mahjong::tile::invalid, {"chow", "pass", "final_pass"});
    const std::optional<Json::Value> action = TsumogiriBotAct(snapshot);
    ASSERT_TRUE(action.has_value());
    EXPECT_EQ("final_pass", (*action)["payload"]["kind"].asString());
}

TEST(QingqueBotPolicyTest, HeuristicTakesTheOfferedWin) {
    const Json::Value snapshot =
        MakeSnapshot(0, Tiles({{'m', 1}, {'m', 2}}), false, mahjong::tile::invalid,
                     {"discard_tile", "self_drawn_win"});
    const std::optional<Json::Value> action = QingqueHeuristicBotAct(snapshot);
    ASSERT_TRUE(action.has_value());
    EXPECT_EQ("self_drawn_win", (*action)["payload"]["kind"].asString());
}

TEST(QingqueBotPolicyTest, HeuristicDeclinesAddedKong) {
    // The OpenMahjongC policy has no add-to-kong branch: decline and discard.
    const std::vector<mahjong::tile_t> hand =
        Tiles({{'m', 1}, {'m', 2}, {'m', 3}, {'p', 4}, {'p', 5}});
    const Json::Value snapshot = MakeSnapshot(0, hand, true, Tile('p', 6),
                                              {"discard_tile", "added_kong"});
    const std::optional<Json::Value> action = QingqueHeuristicBotAct(snapshot);
    ASSERT_TRUE(action.has_value());
    EXPECT_EQ("discard_tile", (*action)["payload"]["kind"].asString());
}

// ── alignment fixture generated by the OpenMahjongC implementation ─────────

#ifndef QINGQUE_BOT_FIXTURE_DIR
#define QINGQUE_BOT_FIXTURE_DIR ""
#endif

TEST(QingqueBotAlignmentTest, MatchesOpenMahjongDecisions) {
    const std::string path = std::string(QINGQUE_BOT_FIXTURE_DIR) + "/qingque_bot_alignment.json";
    std::ifstream input(path);
    if (!input.good()) {
        GTEST_SKIP() << "alignment fixture not present at " << path;
    }
    std::stringstream buffer;
    buffer << input.rdbuf();
    const std::string contents = buffer.str();
    std::string errors;
    Json::CharReaderBuilder reader_builder;
    std::unique_ptr<Json::CharReader> reader(reader_builder.newCharReader());
    Json::Value fixture;
    if (!reader->parse(contents.c_str(), contents.c_str() + contents.size(), &fixture,
                       &errors)) {
        FAIL() << "failed to parse fixture: " << errors;
    }

    QingqueShanten shanten;
    ASSERT_TRUE(fixture.isArray()) << "fixture must be an array of cases";
    int checked = 0;
    for (const Json::Value& entry : fixture) {
        ASSERT_TRUE(entry.isObject());
        const Json::Value& hand_value = entry["hand_tiles"];
        ASSERT_TRUE(hand_value.isArray());
        BotView view;
        view.seat = entry.get("seat", 0).asInt();
        for (const Json::Value& tile : hand_value) {
            if (tile.isUInt()) {
                view.closed.push_back(static_cast<mahjong::tile_t>(tile.asUInt()));
            }
        }
        const Json::Value& melds = entry["melds"];
        if (melds.isArray()) {
            for (const Json::Value& meld : melds) {
                const std::optional<BotMeld> parsed = [&]() -> std::optional<BotMeld> {
                    if (!meld.isObject() || !meld["tile"].isUInt() || !meld["type"].isString()) {
                        return std::nullopt;
                    }
                    BotMeld out;
                    out.tile = static_cast<mahjong::tile_t>(meld["tile"].asUInt());
                    const std::string type = meld["type"].asString();
                    if (type == "sequence") {
                        out.type = mahjong::meld_type::sequence;
                    } else if (type == "triplet") {
                        out.type = mahjong::meld_type::triplet;
                    } else if (type == "kong") {
                        out.type = mahjong::meld_type::kong;
                    } else {
                        return std::nullopt;
                    }
                    out.concealed = meld.get("concealed", false).asBool();
                    return out;
                }();
                ASSERT_TRUE(parsed.has_value());
                view.melds.push_back(*parsed);
            }
        }
        const Json::Value& visible = entry["visible"];
        ASSERT_TRUE(visible.isArray() && visible.size() == 34);
        for (Json::ArrayIndex i = 0; i < visible.size(); ++i) {
            view.visible[i] = visible[i].asInt();
        }
        ASSERT_TRUE(entry["expected_discard"].isUInt());

        const std::optional<mahjong::tile_t> discard = ChooseQingqueDiscard(shanten, view);
        ASSERT_TRUE(discard.has_value());
        EXPECT_EQ(static_cast<mahjong::tile_t>(entry["expected_discard"].asUInt()), *discard)
            << "case " << checked << " diverged from the OpenMahjongC decision";
        ++checked;
    }
    EXPECT_GE(checked, 100) << "fixture unexpectedly small: " << checked << " cases";
}

}  // namespace
}  // namespace mmcr::bot
