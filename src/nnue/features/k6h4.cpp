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

// Stored as (mirror << 3 | bucket); odd buckets (1, 3, 5) are on FILE_E.
#define M(s) ((1 << 3) | s)
constexpr u8 BaseBuckets[SQUARE_NB] = {
  // clang-format off
  0,  0,  0,  0,  1, M(0),  0,  0,  0,
  0,  0,  0,  2,  3, M(2),  0,  0,  0,
  0,  0,  0,  4,  5, M(4),  0,  0,  0,
  0,  0,  0,  0,  0,   0 ,  0,  0,  0,
  0,  0,  0,  0,  0,   0 ,  0,  0,  0,
  0,  0,  0,  0,  0,   0 ,  0,  0,  0,
  0,  0,  0,  0,  0,   0 ,  0,  0,  0,
  0,  0,  0,  4,  5, M(4),  0,  0,  0,
  0,  0,  0,  2,  3, M(2),  0,  0,  0,
  0,  0,  0,  0,  1, M(0),  0,  0,  0,
  // clang-format on
};
#undef M

}  // namespace

// Get king bucket and mirror
std::pair<int, bool> K6H4::make_king_bucket(Color perspective, const Position& pos) {
    const u8  b    = BaseBuckets[pos.king_square(perspective)];
    const u8  ob   = BaseBuckets[pos.king_square(~perspective)];
    const u64 us   = pos.mid_encoding(perspective);
    const u64 them = pos.mid_encoding(~perspective);
    assert(!(b & ob & 1) || ((1ULL << 63) & us & them));
    const bool midMirror =
      (us < BalanceEncoding) | ((us == BalanceEncoding) & (them < BalanceEncoding));
    const bool mirror = bool(b >> 3) | (bool(b & 1) & (bool(ob >> 3) | (bool(ob & 1) & midMirror)));
    return {b & 7, mirror};
}

// Index of a feature within its block for a given king position and another piece on
// some square
IndexType K6H4::make_index(Color perspective, Square s, Piece pc, int bucket, bool mirror) {
    s = (Square) K6H4::IndexMap[mirror][perspective == BLACK][s];

    if (perspective == BLACK)
        pc = ~pc;

    return PSQOffsets[pc][s] + PS_NB * bucket;
}

void K6H4::list_changed_rows(Color             perspective,
                             int               bucket,
                             bool              mirror,
                             const DiffType&   diff,
                             const WeightType* weights,
                             RowLists&         lists,
                             bool              takeBack) {
    const auto push = [&](Square s, Piece pc, bool add) {
        lists.push(RowLists::fetched_row(weights, make_index(perspective, s, pc, bucket, mirror)),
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
    return (block(pos, perspective) << 1) | make_king_bucket(perspective, pos).second;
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
