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

//Definition of input features K32H3 of NNUE evaluation function

#include "k32h3.h"

#include <array>

#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"

namespace Stockfish::Eval::NNUE::Features {

// Index of a feature within its block for a given king position and another piece on
// some square

IndexType K32H3::make_index(int block, Color perspective, Square s, Piece pc, Square ksq) {
    alignas(64) static constexpr auto bases = [] {
        std::array<std::array<std::array<i16, PIECE_NB>, COLOR_NB * SQUARE_NB>, NumBlocks> result{};
        for (int material = 0; material < NumBlocks; ++material)
            for (int side = 0; side < COLOR_NB; ++side)
                for (int king = 0; king < SQUARE_NB; ++king)
                    for (int piece = 0; piece < PIECE_NB; ++piece)
                    {
                        int bucket = KingBuckets[king ^ (side * 56)] / PS_NB;
                        int plane  = PieceSquareIndex[side][piece] / SQUARE_NB;
                        int stride = CompactLayout::KingBucketStride[material];
                        // Pawn planes contain ranks 2 through 7. The king plane
                        // follows the last heavy-piece plane present in this block.
                        int offset = plane == 0 ? -8 : plane == 1 ? 40 : plane * SQUARE_NB - 32;
                        if (plane == PS_KING / SQUARE_NB)
                            offset = stride - SQUARE_NB;
                        result[material][SQUARE_NB * side + king][piece] = bucket * stride + offset;
                    }
        return result;
    }();
    return bases[block][SQUARE_NB * perspective + ksq][pc]
         + (int(s) ^ OrientTBL[ksq] ^ (56 * perspective));
}

// Get a list of indices for recently changed features

void K32H3::append_changed_indices(int             block,
                                   Color           perspective,
                                   Square          ksq,
                                   const DiffType& diff,
                                   IndexList&      removed,
                                   IndexList&      added) {
    removed.push_back(make_index(block, perspective, diff.from, diff.pc, ksq));
    if (diff.to != SQ_NONE)
        added.push_back(make_index(block, perspective, diff.to, diff.pc, ksq));

    if (diff.remove_sq != SQ_NONE)
        removed.push_back(make_index(block, perspective, diff.remove_sq, diff.remove_pc, ksq));

    if (diff.add_sq != SQ_NONE)
        added.push_back(make_index(block, perspective, diff.add_sq, diff.add_pc, ksq));
}

int K32H3::block(const Position& pos, Color perspective) {
    return pos.count<QUEEN>(~perspective) ? 2 : bool(pos.pieces(ROOK, QUEEN));
}

K32H3::BlockState K32H3::block_state(const Position& pos) {
    return {u8(block(pos, WHITE)), u8(block(pos, BLACK))};
}

bool K32H3::requires_refresh(const DiffType& diff,
                             Color           perspective,
                             int             blockBefore,
                             int             blockAfter) {
    return diff.pc == make_piece(perspective, KING) || blockBefore != blockAfter;
}

}  // namespace Stockfish::Eval::NNUE::Features
