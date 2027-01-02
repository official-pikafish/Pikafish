/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2027 The Stockfish developers (see AUTHORS file)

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

// Definition of input features K6H4 of NNUE evaluation function

#include "k6h4.h"

#include <cassert>

#include "../../bitboard.h"
#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"

namespace Stockfish::Eval::NNUE::Features {

namespace {

// Lookup array for indexing
constexpr auto PSQOffsets = [] {
    int cumulativeOffset = 0;

    MultiArray<u16, PIECE_NB, SQUARE_NB> t{};
    for (Piece pc : K6H4::AllPieces)
        for (Square sq = SQ_A0; sq <= SQ_I9; ++sq)
            if (K6H4::ValidBB[pc] & sq)
                t[pc][sq] = cumulativeOffset++;
    return t;
}();

// Stored as (bucket << 1) | mirror; bit 1 is set iff the king is on FILE_E.
constexpr u8 BaseBuckets[SQUARE_NB] = {
  // clang-format off
  0, 0, 0, 0,  2, 1, 0, 0, 0,
  0, 0, 0, 4,  6, 5, 0, 0, 0,
  0, 0, 0, 8, 10, 9, 0, 0, 0,
  0, 0, 0, 0,  0, 0, 0, 0, 0,
  0, 0, 0, 0,  0, 0, 0, 0, 0,
  0, 0, 0, 0,  0, 0, 0, 0, 0,
  0, 0, 0, 0,  0, 0, 0, 0, 0,
  0, 0, 0, 8, 10, 9, 0, 0, 0,
  0, 0, 0, 4,  6, 5, 0, 0, 0,
  0, 0, 0, 0,  2, 1, 0, 0, 0,
  // clang-format on
};

}  // namespace

// Get packed king bucket and mirror orientation: (bucket << 1) | mirror
int K6H4::make_king_bucket(Color perspective, const Position& pos) {
    const u8  b    = BaseBuckets[pos.king_square(perspective)];
    const u8  ob   = BaseBuckets[pos.king_square(~perspective)];
    const u64 us   = pos.mid_encoding(perspective);
    const u64 them = pos.mid_encoding(~perspective);
    assert(!(b & ob & 2) || ((1ULL << 63) & us & them));
    const bool midMirror =
      (us < BalanceEncoding) | ((us == BalanceEncoding) & (them < BalanceEncoding));
    return b | ((b >> 1) & ((ob & 1) | ((ob >> 1) & midMirror)));
}

// Index of a feature within its block for a given king bucket and another piece on
// some square
IndexType K6H4::make_index(Color perspective, Square s, Piece pc, int kbucket) {
    s = Square(K6H4::IndexMap[kbucket & 1][perspective][s]);

    if (perspective == BLACK)
        pc = ~pc;

    return PSQOffsets[pc][s] + PS_NB * (kbucket >> 1);
}

void K6H4::list_changed_rows(Color             perspective,
                             int               kbucket,
                             const DiffType&   diff,
                             const WeightType* weights,
                             RowLists&         lists,
                             bool              takeBack) {
    const auto push = [&](Square s, Piece pc, bool add) {
        lists.push(RowLists::fetched_row(weights, make_index(perspective, s, pc, kbucket)),
                   add != takeBack);
    };

    assert(diff.to != SQ_NONE);
    push(diff.from, diff.pc, false);
    push(diff.to, diff.pc, true);

    if (diff.remove_sq != SQ_NONE)
        push(diff.remove_sq, diff.remove_pc, false);
}

int K6H4::block(const Position& pos, Color perspective) {
    return bool(pos.count<ROOK>(perspective)) * 2
         + bool(pos.count<KNIGHT>(perspective) + pos.count<CANNON>(perspective));
}

int K6H4::block_state(const Position& pos, Color perspective) {
    return (block(pos, perspective) << 1) | (make_king_bucket(perspective, pos) & 1);
}

K6H4::BlockState K6H4::block_state(const Position& pos) {
    return {u8(block_state(pos, WHITE)), u8(block_state(pos, BLACK))};
}

bool K6H4::requires_refresh(const DiffType& diff,
                            Color           perspective,
                            int             blockBefore,
                            int             blockAfter) {
    return diff.pc == make_piece(perspective, KING) || blockBefore != blockAfter;
}

}  // namespace Stockfish::Eval::NNUE::Features
