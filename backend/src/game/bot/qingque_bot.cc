#include "game/bot/qingque_bot.h"

#include <algorithm>
#include <cassert>
#include <cmath>

#include "external/qingque/rules/qingque.h"
#include "external/qingque/rules/w_data.h"

namespace mmcr::bot {

namespace {

using WaitsMap = std::vector<std::pair<mahjong::tile_t, std::pair<double, double>>>;

std::vector<mahjong::tile_t> ParseTileArray(const Json::Value& value) {
    std::vector<mahjong::tile_t> tiles;
    if (!value.isArray()) {
        return tiles;
    }
    tiles.reserve(value.size());
    for (const auto& entry : value) {
        if (entry.isUInt()) {
            tiles.push_back(static_cast<mahjong::tile_t>(entry.asUInt()));
        }
    }
    return tiles;
}

std::optional<BotMeld> ParseMeld(const Json::Value& value) {
    if (!value.isObject()) {
        return std::nullopt;
    }
    const Json::Value& tile_value = value["tile"];
    const Json::Value& type_value = value["type"];
    if (!tile_value.isUInt() || !type_value.isString()) {
        return std::nullopt;
    }
    const std::string type = type_value.asString();
    BotMeld meld;
    meld.tile = static_cast<mahjong::tile_t>(tile_value.asUInt());
    if (type == "sequence") {
        meld.type = mahjong::meld_type::sequence;
    } else if (type == "triplet") {
        meld.type = mahjong::meld_type::triplet;
    } else if (type == "kong") {
        meld.type = mahjong::meld_type::kong;
    } else {
        return std::nullopt;
    }
    meld.concealed = value["concealed"].isBool() ? value["concealed"].asBool() : false;
    return meld;
}

void AddMeldTiles(const BotMeld& meld, std::array<int, 34>& visible) {
    const auto bump = [&visible](mahjong::tile_t tile) {
        const std::size_t index = QingqueShanten::IndexOf(tile);
        if (index < visible.size()) {
            ++visible[index];
        }
    };
    switch (meld.type) {
        case mahjong::meld_type::sequence:
            bump(meld.tile);
            bump(static_cast<mahjong::tile_t>(meld.tile + 1));
            bump(static_cast<mahjong::tile_t>(meld.tile - 1));
            break;
        case mahjong::meld_type::triplet:
            for (int i = 0; i < 3; ++i) {
                bump(meld.tile);
            }
            break;
        case mahjong::meld_type::kong:
            for (int i = 0; i < 4; ++i) {
                bump(meld.tile);
            }
            break;
    }
}

struct ParsedSnapshot {
    int seat = 0;
    std::uint64_t stage_counter = 0;
    std::vector<mahjong::tile_t> closed{};
    bool has_drawn = false;
    mahjong::tile_t drawn_tile = mahjong::tile::invalid;
    std::vector<BotMeld> melds{};
    std::array<int, 34> visible{};
    const Json::Value* actions = nullptr;
};

std::optional<ParsedSnapshot> ParseSnapshot(const Json::Value& snapshot) {
    if (!snapshot.isObject()) {
        return std::nullopt;
    }
    const Json::Value& viewer = snapshot["viewer"];
    const Json::Value& seats = snapshot["seats"];
    const Json::Value& state = snapshot["state"];
    if (!viewer.isObject() || !seats.isArray() || !state.isObject()) {
        return std::nullopt;
    }
    if (!viewer["seat_index"].isInt() || !state["stage_counter"].isUInt64()) {
        return std::nullopt;
    }

    ParsedSnapshot parsed;
    parsed.seat = viewer["seat_index"].asInt();
    parsed.stage_counter = state["stage_counter"].asUInt64();
    parsed.actions = viewer.isMember("available_actions") && viewer["available_actions"].isArray()
                         ? &viewer["available_actions"]
                         : nullptr;

    for (const auto& seat_entry : seats) {
        if (!seat_entry.isObject()) {
            continue;
        }
        for (const mahjong::tile_t tile : ParseTileArray(seat_entry["discard_pile"])) {
            const std::size_t index = QingqueShanten::IndexOf(tile);
            if (index < parsed.visible.size()) {
                ++parsed.visible[index];
            }
        }
        const Json::Value& melds = seat_entry["melds"];
        if (melds.isArray()) {
            for (const auto& meld_value : melds) {
                const std::optional<BotMeld> meld = ParseMeld(meld_value);
                if (!meld.has_value()) {
                    continue;
                }
                AddMeldTiles(*meld, parsed.visible);
                if (seat_entry["seat_index"].isInt() &&
                    seat_entry["seat_index"].asInt() == parsed.seat) {
                    parsed.melds.push_back(*meld);
                }
            }
        }
    }

    for (const auto& seat_entry : seats) {
        if (seat_entry.isObject() && seat_entry["seat_index"].isInt() &&
            seat_entry["seat_index"].asInt() == parsed.seat) {
            parsed.closed = ParseTileArray(seat_entry["hand_tiles"]);
            const Json::Value& drawn = seat_entry["drawn_tile"];
            if (drawn.isUInt()) {
                parsed.has_drawn = true;
                parsed.drawn_tile = static_cast<mahjong::tile_t>(drawn.asUInt());
                parsed.closed.push_back(parsed.drawn_tile);
            }
            break;
        }
    }
    for (const mahjong::tile_t tile : parsed.closed) {
        ++parsed.visible[QingqueShanten::IndexOf(tile)];
    }
    return parsed;
}

const Json::Value* FindAction(const Json::Value* actions, const char* kind) {
    if (actions == nullptr) {
        return nullptr;
    }
    for (const auto& action : *actions) {
        if (action.isObject() && action["kind"].isString() &&
            action["kind"].asString() == kind) {
            return &action;
        }
    }
    return nullptr;
}

std::vector<mahjong::tile_t> DistinctTilesAscending(const std::vector<mahjong::tile_t>& tiles) {
    std::vector<mahjong::tile_t> distinct;
    for (const mahjong::tile_t tile : tiles) {
        if (std::find(distinct.begin(), distinct.end(), tile) == distinct.end()) {
            distinct.push_back(tile);
        }
    }
    std::sort(distinct.begin(), distinct.end());
    return distinct;
}

Json::Value BuildInput(const char* kind, std::uint64_t stage_counter) {
    Json::Value message(Json::objectValue);
    message["version"] = 1;
    message["type"] = "game.input";
    Json::Value payload(Json::objectValue);
    payload["kind"] = std::string(kind);
    payload["stage_counter"] = Json::UInt64(stage_counter);
    message["payload"] = std::move(payload);
    return message;
}

Json::Value BuildTileInput(const char* kind,
                           std::uint64_t stage_counter,
                           mahjong::tile_t tile,
                           bool use_drawn_tile) {
    Json::Value message = BuildInput(kind, stage_counter);
    message["payload"]["tile"] = Json::UInt(static_cast<unsigned int>(tile));
    message["payload"]["use_drawn_tile"] = use_drawn_tile;
    return message;
}

// Tenpai value of a 13-tile closed remainder: the best achievable ξ fan over
// live waits plus the live-wait thickness, mirroring the OpenMahjongC
// tenpaiValue probe (waits with no live copies do not count at all).
struct TenpaiValue {
    double max_fan = 0.0;
    int ukeire = 0;
};

TenpaiValue TenpaiValueOf(int seat,
                          const std::vector<mahjong::tile_t>& remainder,
                          const std::vector<BotMeld>& melds,
                          const std::array<int, 34>& visible) {
    std::vector<mahjong::meld> engine_melds;
    engine_melds.reserve(melds.size());
    for (const BotMeld& meld : melds) {
        engine_melds.emplace_back(meld.tile, meld.type, meld.concealed, true);
    }
    const mahjong::tile_t seat_wind = mahjong::tile_set::wind_tiles[static_cast<std::size_t>(seat)];

    TenpaiValue value;
    for (const mahjong::tile_t wait : mahjong::tile_set::all_tiles) {
        const std::size_t wait_index = QingqueShanten::IndexOf(wait);
        if (visible[wait_index] >= 4) {
            continue;
        }
        std::vector<mahjong::tile_t> tiles14 = remainder;
        tiles14.push_back(wait);
        const mahjong::hand ron_hand(tiles14, engine_melds, wait,
                                     mahjong::win_type(false, false, false, false, seat_wind),
                                     true);
        if (!qingque::is_winning_hand(ron_hand)) {
            continue;
        }
        const mahjong::hand tsumo_hand(tiles14, engine_melds, wait,
                                       mahjong::win_type(true, false, false, false, seat_wind),
                                       true);
        const double fan = std::max(qingque::get_fan(qingque_wd::get_wd(), ron_hand).first,
                                    qingque::get_fan(qingque_wd::get_wd(), tsumo_hand).first);
        if (fan > value.max_fan) {
            value.max_fan = fan;
        }
        if (fan > 0) {
            value.ukeire += 4 - visible[wait_index];
        }
    }
    return value;
}

}  // namespace

DiscardScore ScoreQingqueDiscard(const QingqueShanten& shanten, const BotView& view,
                                 mahjong::tile_t discard) {
    DiscardScore score;
    std::array<int, 34> counts{};
    for (const mahjong::tile_t tile : view.closed) {
        ++counts[QingqueShanten::IndexOf(tile)];
    }
    score.breaks_pair = counts[QingqueShanten::IndexOf(discard)] >= 2;
    std::vector<mahjong::tile_t> remainder;
    remainder.reserve(view.closed.size());
    bool removed = false;
    for (const mahjong::tile_t tile : view.closed) {
        if (!removed && tile == discard) {
            removed = true;
            continue;
        }
        remainder.push_back(tile);
    }

    score.shanten = shanten.shanten(QingqueShanten::CountsFromTiles(remainder),
                                    static_cast<int>(view.melds.size()));
    if (score.shanten == 0) {
        const TenpaiValue value = TenpaiValueOf(view.seat, remainder, view.melds, view.visible);
        if (value.max_fan <= 0.0) {
            score.winning_shanten = 1;
            score.max_fan = 0.0;
            score.ukeire = 0;
        } else {
            score.winning_shanten = 0;
            score.max_fan = value.max_fan;
            score.ukeire = value.ukeire;
        }
        return score;
    }

    score.winning_shanten = score.shanten;
    score.max_fan = 0.0;
    for (const mahjong::tile_t tile : shanten.effective_tiles(
             QingqueShanten::CountsFromTiles(remainder), static_cast<int>(view.melds.size()))) {
        score.ukeire += std::max(0, 4 - view.visible[QingqueShanten::IndexOf(tile)]);
    }
    return score;
}

namespace {

bool IsBetterDiscard(const DiscardScore& a, const DiscardScore& b) {
    if (a.winning_shanten != b.winning_shanten) {
        return a.winning_shanten < b.winning_shanten;
    }
    if (a.shanten != b.shanten) {
        return a.shanten < b.shanten;
    }
    if (a.max_fan != b.max_fan) {
        return a.max_fan > b.max_fan;
    }
    if (a.breaks_pair != b.breaks_pair) {
        return !a.breaks_pair;
    }
    return a.ukeire > b.ukeire;
}

}  // namespace

std::optional<mahjong::tile_t> ChooseQingqueDiscard(const QingqueShanten& shanten,
                                                    const BotView& view) {
    std::optional<mahjong::tile_t> best_tile;
    DiscardScore best_score;
    for (const mahjong::tile_t candidate : DistinctTilesAscending(view.closed)) {
        const DiscardScore score = ScoreQingqueDiscard(shanten, view, candidate);
        if (!best_tile.has_value() || IsBetterDiscard(score, best_score)) {
            best_tile = candidate;
            best_score = score;
        }
    }
    return best_tile;
}

int PostClaimShanten(const QingqueShanten& shanten, std::array<int, 34> counts, int n_melds,
                     const std::vector<mahjong::tile_t>& removed, bool discard_after_claim) {
    for (const mahjong::tile_t tile : removed) {
        const std::size_t index = QingqueShanten::IndexOf(tile);
        if (counts[index] <= 0) {
            return 100;  // claim cannot be formed from this hand
        }
        --counts[index];
    }
    if (!discard_after_claim) {
        return shanten.shanten(counts, n_melds);
    }
    int best = 100;
    for (std::size_t index = 0; index < counts.size(); ++index) {
        if (counts[index] <= 0) {
            continue;
        }
        --counts[index];
        best = std::min(best, shanten.shanten(counts, n_melds));
        ++counts[index];
    }
    return best;
}

// ── heuristic policy ───────────────────────────────────────────────────────

std::optional<Json::Value> QingqueHeuristicBotAct(const Json::Value& snapshot) {
    const std::optional<ParsedSnapshot> parsed = ParseSnapshot(snapshot);
    if (!parsed.has_value() || parsed->actions == nullptr || parsed->actions->empty()) {
        return std::nullopt;
    }

    QingqueShanten shanten;
    const std::array<int, 34> counts = QingqueShanten::CountsFromTiles(parsed->closed);
    const int n_melds = static_cast<int>(parsed->melds.size());

    // Own-turn decisions (a discard_tile action is offered).
    if (FindAction(parsed->actions, "discard_tile") != nullptr) {
        if (FindAction(parsed->actions, "self_drawn_win") != nullptr) {
            return BuildInput("self_drawn_win", parsed->stage_counter);
        }

        // Concealed kong only when it strictly reduces shanten.
        const int before = shanten.shanten(counts, n_melds);
        for (const auto& action : *parsed->actions) {
            if (!action.isObject() || !action["kind"].isString() ||
                action["kind"].asString() != "concealed_kong") {
                continue;
            }
            if (!action["tile"].isUInt()) {
                continue;
            }
            const mahjong::tile_t tile = static_cast<mahjong::tile_t>(action["tile"].asUInt());
            std::array<int, 34> reduced = counts;
            reduced[QingqueShanten::IndexOf(tile)] -= 4;
            if (shanten.shanten(reduced, n_melds + 1) < before) {
                const bool use_drawn =
                    parsed->has_drawn && parsed->drawn_tile == tile &&
                    action["use_drawn_tile"].isBool() && action["use_drawn_tile"].asBool();
                return BuildTileInput("concealed_kong", parsed->stage_counter, tile, use_drawn);
            }
        }

        // Discard selection.
        BotView view;
        view.seat = parsed->seat;
        view.closed = parsed->closed;
        view.melds = parsed->melds;
        view.visible = parsed->visible;
        const std::optional<mahjong::tile_t> discard = ChooseQingqueDiscard(shanten, view);
        if (!discard.has_value()) {
            return std::nullopt;
        }
        if (parsed->has_drawn && parsed->drawn_tile == *discard) {
            return BuildTileInput("discard_tile", parsed->stage_counter, *discard, true);
        }
        return BuildTileInput("discard_tile", parsed->stage_counter, *discard, false);
    }

    // Reaction window: win first.
    if (FindAction(parsed->actions, "discard_win") != nullptr) {
        return BuildInput("discard_win", parsed->stage_counter);
    }
    if (FindAction(parsed->actions, "rob_added_kong_win") != nullptr) {
        return BuildInput("rob_added_kong_win", parsed->stage_counter);
    }

    const Json::Value* pass = FindAction(parsed->actions, "final_pass");
    const Json::Value* chow = FindAction(parsed->actions, "chow");
    const Json::Value* pung = FindAction(parsed->actions, "pung");
    const Json::Value* kong = FindAction(parsed->actions, "melded_kong");
    if (chow == nullptr && pung == nullptr && kong == nullptr) {
        if (pass != nullptr) {
            return BuildInput("final_pass", parsed->stage_counter);
        }
        return std::nullopt;
    }

    const int before = shanten.shanten(counts, n_melds);

    // A concealed tenpai is never broken up for a claim.
    if (n_melds == 0 && before == 0) {
        if (pass != nullptr) {
            return BuildInput("final_pass", parsed->stage_counter);
        }
        return std::nullopt;
    }

    mahjong::tile_t reaction = mahjong::tile::invalid;
    if (chow != nullptr && chow->isMember("tile") && (*chow)["tile"].isUInt()) {
        reaction = static_cast<mahjong::tile_t>((*chow)["tile"].asUInt());
    } else if (pung != nullptr && pung->isMember("tile") && (*pung)["tile"].isUInt()) {
        reaction = static_cast<mahjong::tile_t>((*pung)["tile"].asUInt());
    } else if (kong != nullptr && kong->isMember("tile") && (*kong)["tile"].isUInt()) {
        reaction = static_cast<mahjong::tile_t>((*kong)["tile"].asUInt());
    }
    if (reaction == mahjong::tile::invalid) {
        if (pass != nullptr) {
            return BuildInput("final_pass", parsed->stage_counter);
        }
        return std::nullopt;
    }

    struct ClaimChoice {
        const char* kind = nullptr;
        int mode = 0;             // chow mode (1-3), 0 otherwise
        int after = 100;
    };

    auto post_chow = [&](int mode) {
        std::vector<mahjong::tile_t> removed;
        switch (mode) {
            case 1:
                removed = {static_cast<mahjong::tile_t>(reaction + 1),
                           static_cast<mahjong::tile_t>(reaction + 2)};
                break;
            case 2:
                removed = {static_cast<mahjong::tile_t>(reaction - 1),
                           static_cast<mahjong::tile_t>(reaction + 1)};
                break;
            default:
                removed = {static_cast<mahjong::tile_t>(reaction - 2),
                           static_cast<mahjong::tile_t>(reaction - 1)};
                break;
        }
        return PostClaimShanten(shanten, counts, n_melds + 1, removed, true);
    };

    std::optional<ClaimChoice> best;
    for (int mode = 1; mode <= 3; ++mode) {
        bool offered = false;
        for (const auto& action : *parsed->actions) {
            if (action.isObject() && action["kind"].isString() &&
                action["kind"].asString() == "chow" && action["ui64_value"].isUInt64() &&
                action["ui64_value"].asUInt64() == static_cast<std::uint64_t>(mode)) {
                offered = true;
                break;
            }
        }
        if (!offered) {
            continue;
        }
        const ClaimChoice choice{"chow", mode, post_chow(mode)};
        if (choice.after < before && (!best.has_value() || choice.after < best->after)) {
            best = choice;
        }
    }
    if (pung != nullptr) {
        const ClaimChoice choice{
            "pung", 0,
            PostClaimShanten(shanten, counts, n_melds + 1, {reaction, reaction}, true)};
        if (choice.after < before && (!best.has_value() || choice.after < best->after)) {
            best = choice;
        }
    }
    if (kong != nullptr) {
        const ClaimChoice choice{
            "melded_kong", 0,
            PostClaimShanten(shanten, counts, n_melds + 1, {reaction, reaction, reaction}, false)};
        if (choice.after < before && (!best.has_value() || choice.after < best->after)) {
            best = choice;
        }
    }

    if (best.has_value()) {
        if (best->kind == std::string("chow")) {
            Json::Value message = BuildInput("chow", parsed->stage_counter);
            message["payload"]["ui64_value"] = Json::UInt64(static_cast<std::uint64_t>(best->mode));
            message["payload"]["tile"] = Json::UInt(static_cast<unsigned int>(reaction));
            return message;
        }
        Json::Value message = BuildInput(best->kind, parsed->stage_counter);
        message["payload"]["tile"] = Json::UInt(static_cast<unsigned int>(reaction));
        return message;
    }
    if (pass != nullptr) {
        return BuildInput("final_pass", parsed->stage_counter);
    }
    return std::nullopt;
}

// ── baseline policy ────────────────────────────────────────────────────────

std::optional<Json::Value> TsumogiriBotAct(const Json::Value& snapshot) {
    const std::optional<ParsedSnapshot> parsed = ParseSnapshot(snapshot);
    if (!parsed.has_value() || parsed->actions == nullptr || parsed->actions->empty()) {
        return std::nullopt;
    }

    if (FindAction(parsed->actions, "self_drawn_win") != nullptr) {
        return BuildInput("self_drawn_win", parsed->stage_counter);
    }
    if (FindAction(parsed->actions, "discard_win") != nullptr) {
        return BuildInput("discard_win", parsed->stage_counter);
    }
    if (FindAction(parsed->actions, "rob_added_kong_win") != nullptr) {
        return BuildInput("rob_added_kong_win", parsed->stage_counter);
    }

    if (FindAction(parsed->actions, "discard_tile") != nullptr) {
        if (parsed->has_drawn) {
            return BuildTileInput("discard_tile", parsed->stage_counter, parsed->drawn_tile, true);
        }
        // No drawn tile (after a claim or a forced state): fall back to the
        // engine's own default, the largest held tile.
        mahjong::tile_t largest = mahjong::tile::invalid;
        for (const mahjong::tile_t tile : parsed->closed) {
            if (largest == mahjong::tile::invalid ||
                mahjong::tile(tile).value_in_order() > mahjong::tile(largest).value_in_order()) {
                largest = tile;
            }
        }
        if (largest != mahjong::tile::invalid) {
            return BuildTileInput("discard_tile", parsed->stage_counter, largest, false);
        }
        return std::nullopt;
    }

    if (FindAction(parsed->actions, "final_pass") != nullptr) {
        return BuildInput("final_pass", parsed->stage_counter);
    }
    return std::nullopt;
}

}  // namespace mmcr::bot
