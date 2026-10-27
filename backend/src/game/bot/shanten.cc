#include "game/bot/shanten.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <vector>

namespace mmcr::bot {

namespace {

constexpr int kShantenInfinity = 100;

std::array<mahjong::tile_t, 34> OrderedTiles() {
    std::array<mahjong::tile_t, 34> tiles{};
    std::copy(mahjong::tile_set::all_tiles.begin(), mahjong::tile_set::all_tiles.end(),
              tiles.begin());
    std::sort(tiles.begin(), tiles.end());
    return tiles;
}

const std::array<mahjong::tile_t, 34>& OrderedTilesTable() {
    static const std::array<mahjong::tile_t, 34> kOrdered = OrderedTiles();
    return kOrdered;
}

// ── standard form (kobalab xiangting_yiban, as used by OpenMahjongC) ───────

struct SuitSides {
    int a[3]{};  // minimises guli, then dazi
    int b[3]{};  // maximises mianzi, then dazi
};

int SuitedMaxRank(const int (&ranks)[10]) {
    for (int n = 9; n >= 1; --n) {
        if (ranks[n] > 0) {
            return n;
        }
    }
    return 0;
}

int XiangtingCore(int m, int d, int g, bool has_jiang) {
    const int n = has_jiang ? 4 : 5;
    if (m > 4) {
        d += m - 4;
        m = 4;
    }
    if (m + d > 4) {
        g += m + d - 4;
        d = 4 - m;
    }
    if (m + d + g > n) {
        g = n - m - d;
    }
    if (has_jiang) {
        ++d;
    }
    return 13 - m * 3 - d * 2 - g;
}

SuitSides Dazi(const int (&ranks)[10]) {
    const int max = SuitedMaxRank(ranks);
    int n_pai = 0;
    int n_dazi = 0;
    int n_guli = 0;
    for (int n = 1; n <= max; ++n) {
        n_pai += ranks[n];
        if (n <= max - 2 && ranks[n + 1] == 0 && ranks[n + 2] == 0) {
            n_dazi += n_pai / 2;
            n_guli += n_pai % 2;
            n_pai = 0;
        }
    }
    n_dazi += n_pai / 2;
    n_guli += n_pai % 2;
    return SuitSides{{0, n_dazi, n_guli}, {0, n_dazi, n_guli}};
}

bool SideABetter(const int (&a)[3], const int (&b)[3]) {
    return a[2] < b[2] || (a[2] == b[2] && a[1] < b[1]);
}

bool SideBBetter(const int (&a)[3], const int (&b)[3]) {
    return a[0] > b[0] || (a[0] == b[0] && a[1] > b[1]);
}

SuitSides MianziSuitUncached(int (&ranks)[10], int n) {
    const int max = SuitedMaxRank(ranks);
    if (n > max) {
        return Dazi(ranks);
    }

    SuitSides result = MianziSuitUncached(ranks, n + 1);

    if (n <= max - 2 && ranks[n] > 0 && ranks[n + 1] > 0 && ranks[n + 2] > 0) {
        --ranks[n];
        --ranks[n + 1];
        --ranks[n + 2];
        SuitSides r = MianziSuitUncached(ranks, n);
        ++ranks[n];
        ++ranks[n + 1];
        ++ranks[n + 2];
        ++r.a[0];
        ++r.b[0];
        if (SideABetter(r.a, result.a)) {
            std::copy(std::begin(r.a), std::end(r.a), std::begin(result.a));
        }
        if (SideBBetter(r.b, result.b)) {
            std::copy(std::begin(r.b), std::end(r.b), std::begin(result.b));
        }
    }

    if (ranks[n] >= 3) {
        ranks[n] -= 3;
        SuitSides r = MianziSuitUncached(ranks, n + 1);
        ranks[n] += 3;
        ++r.a[0];
        ++r.b[0];
        if (SideABetter(r.a, result.a)) {
            std::copy(std::begin(r.a), std::end(r.a), std::begin(result.a));
        }
        if (SideBBetter(r.b, result.b)) {
            std::copy(std::begin(r.b), std::end(r.b), std::begin(result.b));
        }
    }

    return result;
}

std::uint32_t PackRanks(const int (&ranks)[10]) {
    std::uint32_t key = 0;
    for (int n = 1; n <= 9; ++n) {
        key |= static_cast<std::uint32_t>(ranks[n] & 7) << (3 * (n - 1));
    }
    return key;
}

// Process-local suit memo: the suit DP dominates the cost of shanten probes.
SuitSides MianziSuit(const int (&ranks)[10]) {
    static thread_local std::unordered_map<std::uint32_t, SuitSides> cache;
    const std::uint32_t key = PackRanks(ranks);
    const auto it = cache.find(key);
    if (it != cache.end()) {
        return it->second;
    }
    int copy[10]{};
    std::copy(std::begin(ranks), std::end(ranks), std::begin(copy));
    const SuitSides result = MianziSuitUncached(copy, 1);
    cache.emplace(key, result);
    return result;
}

void HonourTriple(const int (&z)[8], int (&out)[3]) {
    out[0] = out[1] = out[2] = 0;
    for (int n = 1; n <= 7; ++n) {
        if (z[n] >= 3) {
            ++out[0];
        } else if (z[n] == 2) {
            ++out[1];
        } else if (z[n] == 1) {
            ++out[2];
        }
    }
}

int FromSides(const SuitSides& rm, const SuitSides& rp, const SuitSides& rs, const int (&zz)[3],
              int n_fulou, bool has_jiang) {
    int min = 13;
    for (const int (*m_side)[3] : {&rm.a, &rm.b}) {
        for (const int (*p_side)[3] : {&rp.a, &rp.b}) {
            for (const int (*s_side)[3] : {&rs.a, &rs.b}) {
                min = std::min(min,
                               XiangtingCore(n_fulou + (*m_side)[0] + (*p_side)[0] + (*s_side)[0] + zz[0],
                                             (*m_side)[1] + (*p_side)[1] + (*s_side)[1] + zz[1],
                                             (*m_side)[2] + (*p_side)[2] + (*s_side)[2] + zz[2],
                                             has_jiang));
            }
        }
    }
    return min;
}

struct Counts34 {
    int m[10]{};
    int p[10]{};
    int s[10]{};
    int z[8]{};
};

Counts34 ToCounts34(const std::array<int, 34>& counts) {
    const auto& ordered = OrderedTilesTable();
    Counts34 out;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        if (counts[i] <= 0) {
            continue;
        }
        const mahjong::tile_t tile = ordered[i];
        // the low nibble is the rank for suited tiles and the honour index
        // (1-7) for E/S/W/N/C/F/P; tile::num() returns 0 for honours
        const int n = static_cast<int>(tile & 0x0Fu);
        switch (mahjong::tile(tile).suit()) {
            case mahjong::suit_type::m: out.m[n] = counts[i]; break;
            case mahjong::suit_type::p: out.p[n] = counts[i]; break;
            case mahjong::suit_type::s: out.s[n] = counts[i]; break;
            default: out.z[n] = counts[i]; break;
        }
    }
    return out;
}

int YibanShanten(const Counts34& counts, int n_fulou) {
    const SuitSides rm = MianziSuit(counts.m);
    const SuitSides rp = MianziSuit(counts.p);
    const SuitSides rs = MianziSuit(counts.s);
    int zz[3]{};
    HonourTriple(counts.z, zz);

    int min = FromSides(rm, rp, rs, zz, n_fulou, false);

    for (int n = 1; n <= 9; ++n) {
        if (counts.m[n] >= 2) {
            Counts34 peeled = counts;
            peeled.m[n] -= 2;
            min = std::min(min, FromSides(MianziSuit(peeled.m), rp, rs, zz, n_fulou, true));
        }
        if (counts.p[n] >= 2) {
            Counts34 peeled = counts;
            peeled.p[n] -= 2;
            min = std::min(min, FromSides(rm, MianziSuit(peeled.p), rs, zz, n_fulou, true));
        }
        if (counts.s[n] >= 2) {
            Counts34 peeled = counts;
            peeled.s[n] -= 2;
            min = std::min(min, FromSides(rm, rp, MianziSuit(peeled.s), zz, n_fulou, true));
        }
    }
    for (int n = 1; n <= 7; ++n) {
        if (counts.z[n] >= 2) {
            Counts34 peeled = counts;
            peeled.z[n] -= 2;
            int zzz[3]{};
            HonourTriple(peeled.z, zzz);
            min = std::min(min, FromSides(rm, rp, rs, zzz, n_fulou, true));
        }
    }
    return min;
}

}  // namespace

std::size_t QingqueShanten::IndexOf(mahjong::tile_t tile) {
    static const std::array<int, 256> kLookup = [] {
        const auto& ordered = OrderedTilesTable();
        std::array<int, 256> lookup{};
        lookup.fill(-1);
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            lookup[ordered[i]] = static_cast<int>(i);
        }
        return lookup;
    }();
    return static_cast<std::size_t>(kLookup[tile]);
}

std::pair<std::uint64_t, std::uint64_t> QingqueShanten::PackCounts(
    const std::array<int, 34>& counts, int n_melds) {
    // 3 bits per count (0-4) plus 3 bits of meld count = 105 bits, packed
    // exactly so cache keys can never collide.
    std::uint64_t low = static_cast<std::uint64_t>(n_melds);
    std::uint64_t high = 0;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const std::uint64_t bits = static_cast<std::uint64_t>(counts[i] & 7);
        const std::size_t offset = 3 * (i + 1);
        if (offset < 64) {
            low |= bits << offset;
        } else {
            high |= bits << (offset - 64);
        }
    }
    return {low, high};
}

int QingqueShanten::shanten_standard(const std::array<int, 34>& counts, int n_melds) const {
    const auto key = PackCounts(counts, n_melds);
    const auto it = shanten_cache_.find(key);
    if (it != shanten_cache_.end()) {
        return it->second;
    }
    const int value = YibanShanten(ToCounts34(counts), n_melds);
    shanten_cache_.emplace(key, value);
    return value;
}

int QingqueShanten::shanten_qidui(const std::array<int, 34>& counts) {
    // qingque seven pairs: four identical tiles count as two pairs
    int pairs = 0;
    for (const int count : counts) {
        pairs += count >> 1;
    }
    return 6 - pairs;
}

int QingqueShanten::shanten_shisanyao(const std::array<int, 34>& counts) {
    // ascending tile_t order: m1..m9, p1..p9, E/S/W/N, C/F/P, s1..s9
    static constexpr std::array<std::size_t, 6> kTerminals{0, 8, 9, 17, 25, 33};
    static constexpr std::size_t kHonourBase = 18;
    int kinds = 0;
    bool has_pair = false;
    const auto tally = [&counts, &kinds, &has_pair](std::size_t index) {
        if (counts[index] >= 1) {
            ++kinds;
        }
        if (counts[index] >= 2) {
            has_pair = true;
        }
    };
    for (const std::size_t index : kTerminals) {
        tally(index);
    }
    for (std::size_t index = kHonourBase; index <= kHonourBase + 6; ++index) {
        tally(index);
    }
    return 13 - kinds - (has_pair ? 1 : 0);
}

int QingqueShanten::shanten(const std::array<int, 34>& closed_counts, int n_melds) const {
    int min = shanten_standard(closed_counts, n_melds);
    if (n_melds == 0) {
        min = std::min(min, std::min(shanten_qidui(closed_counts),
                                     shanten_shisanyao(closed_counts)));
    }
    return min;
}

std::vector<mahjong::tile_t> QingqueShanten::effective_tiles(
    const std::array<int, 34>& closed_counts, int n_melds) const {
    const auto& ordered = OrderedTilesTable();
    const int base = shanten(closed_counts, n_melds);
    std::vector<mahjong::tile_t> result;
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        if (closed_counts[i] >= 4) {
            continue;
        }
        std::array<int, 34> next = closed_counts;
        ++next[i];
        if (shanten(next, n_melds) < base) {
            result.push_back(ordered[i]);
        }
    }
    return result;
}

}  // namespace mmcr::bot
