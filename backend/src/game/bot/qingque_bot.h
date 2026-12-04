#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <jsoncpp/json/json.h>

#include "external/qingque/basic/mahjong.h"
#include "game/bot/shanten.h"

namespace mmcr::bot {

// A computer player for the qingque table.  Two policies ship:
//
//  * QingqueHeuristicBot — ported from the OpenMahjongC project's
//    `qingque-heuristic-ai`.  It minimises shanten across the three qingque
//    winning forms, prefers tenpai shapes by their best achievable ξ fan and
//    live wait thickness, only claims when the claim strictly reduces
//    shanten, keeps a concealed tenpai concealed, and only declares a
//    concealed kong when the kong strictly reduces shanten.
//
//  * TsumogiriBot — the baseline: wins when it is allowed to, never claims,
//    otherwise discards the tile it just drew (or its largest tile after a
//    forced discard).  This mirrors what the engine does for absent players.
//
// Both policies act on exactly the information a human client receives: the
// `session.snapshot` payload built by ActiveSession::build_snapshot_for_player.
// The returned value is a `game.input` message ready for
// ActiveSession::handle_message / GameHub::handle_message.
std::optional<Json::Value> QingqueHeuristicBotAct(const Json::Value& snapshot);
std::optional<Json::Value> TsumogiriBotAct(const Json::Value& snapshot);

// ── decision core (exposed for unit tests and league harnesses) ────────────

struct BotMeld {
    mahjong::tile_t tile{};
    mahjong::meld_type type{};
    bool concealed{false};
};

struct BotView {
    int seat = 0;
    std::vector<mahjong::tile_t> closed{};  // hand list + drawn tile, any order
    std::vector<BotMeld> melds{};
    std::array<int, 34> visible{};  // own closed tiles + all discards + all melds
};

struct DiscardScore {
    int shanten = 0;
    int winning_shanten = 0;
    double max_fan = 0.0;
    bool breaks_pair = false;
    int ukeire = 0;
};

// Full discard evaluation for one candidate tile (must be present in closed).
DiscardScore ScoreQingqueDiscard(const QingqueShanten& shanten, const BotView& view,
                                 mahjong::tile_t discard);

// Best discard by the ordering above; candidates are visited in ascending
// tile order and the first strict improvement wins, so ties resolve the same
// way as the OpenMahjongC implementation.
std::optional<mahjong::tile_t> ChooseQingqueDiscard(const QingqueShanten& shanten,
                                                    const BotView& view);

// Shanten after removing `removed` tiles from the closed hand and declaring
// one more meld.  When `discard_after_claim` is true the best discard after
// the claim is taken into account (chow/pung), otherwise the replacement draw
// is assumed (melded kong).
int PostClaimShanten(const QingqueShanten& shanten, std::array<int, 34> counts, int n_melds,
                     const std::vector<mahjong::tile_t>& removed, bool discard_after_claim);

}  // namespace mmcr::bot
