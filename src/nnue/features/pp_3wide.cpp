/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2026 The Stockfish developers (see AUTHORS file)

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "pp_3wide.h"
#include "../compact_layout.h"

#include <algorithm>
#include <cassert>
#include <cstdint>

#include "../../bitboard.h"
#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"

namespace Stockfish::Eval::NNUE::Features {

static constexpr IndexType make_pawn_id(Color color, Square square) {
    assert(square >= SQ_A2 && square <= SQ_H7);
    return 48 * int(color) + square - SQ_A2;
}

static constexpr IndexType pp_idx(IndexType a, IndexType b) {
    return CompactLayout::PairIndex[a * PP_3Wide::PawnIds + b];
}

sf_always_inline IndexType PP_3Wide::make_index(
  Color perspective, Color color, Square from, Square to, Color pairedColor, Square ksq) {
    const u8 orientation   = OrientTBL[ksq] ^ (56 * perspective);
    unsigned from_oriented = u8(from) ^ orientation;
    unsigned to_oriented   = u8(to) ^ orientation;

    Color color_oriented       = Color(color ^ perspective);
    Color pairedColor_oriented = Color(pairedColor ^ perspective);

    assert(from_oriented >= SQ_A2 && from_oriented <= SQ_H7);
    assert(to_oriented >= SQ_A2 && to_oriented <= SQ_H7);

    const IndexType idA = make_pawn_id(color_oriented, Square(from_oriented));
    const IndexType idB = make_pawn_id(pairedColor_oriented, Square(to_oriented));
    return pp_idx(idA, idB);
}

template<usize N>
static void append_indices_impl(Color perspective,
                                const Square (&ksq)[N],
                                Bitboard updated,
                                Bitboard pawnsW,
                                Bitboard pawnsB,
                                PP_3Wide::IndexList* const (&out)[N],
                                [[maybe_unused]] const ThreatWeightType* prefetchBase,
                                [[maybe_unused]] IndexType               prefetchStride) {
    static_assert(N == 1 || N == 2);

    if (!updated)
        return;

    u8 orientation[N];
    for (usize i = 0; i < N; ++i)
        orientation[i] = OrientTBL[ksq[i]] ^ u8(56 * (perspective ^ i));

    // Enumerate changed pawns and their partners once for all requested perspectives.
    const Bitboard unchanged = (pawnsW | pawnsB) & ~updated;
    for (Bitboard u = updated; u;)
    {
        const Square   a        = pop_lsb(u);
        const Bitboard partners = pawn_pair_bb(a) & (unchanged | u);
        if (!partners)
            continue;

        const Color aCol = (pawnsB & a) ? BLACK : WHITE;
        IndexType   aId[N];
        for (usize i = 0; i < N; ++i)
            aId[i] = make_pawn_id(Color(aCol ^ perspective ^ i), Square(u8(a) ^ orientation[i]));

        auto push = [&](Square to, Color pairedColor) {
            for (usize i = 0; i < N; ++i)
            {
                const IndexType bId   = make_pawn_id(Color(pairedColor ^ perspective ^ i),
                                                     Square(u8(to) ^ orientation[i]));
                const IndexType index = pp_idx(aId[i], bId);
                if (prefetchBase)
                    prefetch<PrefetchRw::READ, PrefetchLoc::LOW>(
                      reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(prefetchBase)
                                                    + uintptr_t(index) * prefetchStride));
                out[i]->push_back(index);
            }
        };

        for (Bitboard pb = pawnsB & partners; pb;)
            push(pop_lsb(pb), BLACK);
        for (Bitboard pw = pawnsW & partners; pw;)
            push(pop_lsb(pw), WHITE);
    }
}

template<usize N>
static void append_changed_indices_impl(Color perspective,
                                        const Square (&ksq)[N],
                                        const PP_3Wide::DiffType& diff,
                                        PP_3Wide::IndexList* const (&removed)[N],
                                        PP_3Wide::IndexList* const (&added)[N],
                                        const ThreatWeightType* prefetchBase,
                                        IndexType               prefetchStride) {
    const Bitboard whiteBefore = diff.before[WHITE];
    const Bitboard blackBefore = diff.before[BLACK];
    const Bitboard whiteAfter  = diff.after[WHITE];
    const Bitboard blackAfter  = diff.after[BLACK];

    if (whiteBefore == whiteAfter && blackBefore == blackAfter)
        return;

    append_indices_impl<N>(perspective, ksq,
                           (whiteAfter & ~whiteBefore) | (blackAfter & ~blackBefore), whiteAfter,
                           blackAfter, added, prefetchBase, prefetchStride);
    append_indices_impl<N>(perspective, ksq,
                           (whiteBefore & ~whiteAfter) | (blackBefore & ~blackAfter), whiteBefore,
                           blackBefore, removed, prefetchBase, prefetchStride);
}

void PP_3Wide::append_active_indices(Color perspective, const Position& pos, IndexList& active) {
    const Bitboard white = pos.pieces(WHITE, PAWN);
    const Bitboard black = pos.pieces(BLACK, PAWN);
    append_indices_impl<1>(perspective, {pos.square<KING>(perspective)}, white | black, white,
                           black, {&active}, nullptr, 0);
}

void PP_3Wide::append_changed_indices(Color                   perspective,
                                      Square                  ksq,
                                      const DiffType&         diff,
                                      IndexList&              removed,
                                      IndexList&              added,
                                      const ThreatWeightType* prefetchBase,
                                      IndexType               prefetchStride) {
    append_changed_indices_impl<1>(perspective, {ksq}, diff, {&removed}, {&added}, prefetchBase,
                                   prefetchStride);
}

void PP_3Wide::append_changed_indices_both(Square                  white_ksq,
                                           Square                  black_ksq,
                                           const DiffType&         diff,
                                           IndexList&              white_removed,
                                           IndexList&              white_added,
                                           IndexList&              black_removed,
                                           IndexList&              black_added,
                                           const ThreatWeightType* prefetchBase,
                                           IndexType               prefetchStride) {
    append_changed_indices_impl<2>(WHITE, {white_ksq, black_ksq}, diff,
                                   {&white_removed, &black_removed}, {&white_added, &black_added},
                                   prefetchBase, prefetchStride);
}

}  // namespace Stockfish::Eval::NNUE::Features
