#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <vector>

#include "external/qingque/basic/mahjong.h"

namespace mmcr::bot {

// Shanten for the three qingque winning forms: the standard form (4 melds +
// pair), seven pairs, and thirteen orphans.  Knitted straight / fully
// isolated shapes are not qingque winning forms and are deliberately absent.
//
// The algorithm mirrors the OpenMahjongC implementation (a direct descendant
// of kobalab's xiangting_yiban) so both projects evaluate hands identically.
// Results are memoised per instance; a QingqueShanten object may be reused
// across games but is not thread-safe.
class QingqueShanten {
public:
    // `closed_counts` is indexed by IndexOf(tile_t). `n_melds` counts every
    // declared meld (chow/pung/kong, concealed or not).
    int shanten(const std::array<int, 34>& closed_counts, int n_melds) const;

    // Tiles whose addition would lower `shanten` by one step.
    std::vector<mahjong::tile_t> effective_tiles(const std::array<int, 34>& closed_counts,
                                                 int n_melds) const;

    // Stable index of a tile in ascending tile_t order
    // (m1..m9, p1..p9, s1..s9, E/S/W/N, C/F/P).
    static std::size_t IndexOf(mahjong::tile_t tile);

    static std::array<int, 34> CountsFromTiles(const std::vector<mahjong::tile_t>& tiles) {
        std::array<int, 34> counts{};
        for (const mahjong::tile_t tile : tiles) {
            if (tile != mahjong::tile::invalid) {
                ++counts[IndexOf(tile)];
            }
        }
        return counts;
    }

private:
    int shanten_standard(const std::array<int, 34>& counts, int n_melds) const;
    static int shanten_qidui(const std::array<int, 34>& counts);
    static int shanten_shisanyao(const std::array<int, 34>& counts);

    static std::pair<std::uint64_t, std::uint64_t> PackCounts(const std::array<int, 34>& counts,
                                                              int n_melds);

    mutable std::map<std::pair<std::uint64_t, std::uint64_t>, int> shanten_cache_;
};

}  // namespace mmcr::bot
