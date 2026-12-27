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

#include "../../bitboard.h"
#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"

namespace Stockfish::Eval::NNUE::Features {

// Lookup array for indexing
constexpr auto PSQOffsets = [] {
    int cumulativeOffset = 0;

    MultiArray<u16, PIECE_NB, SQUARE_NB> PSQOffsets{};
    for (Piece pc : K6H4::AllPieces)
        for (Square sq = SQ_A0; sq <= SQ_I9; ++sq)
            if (K6H4::ValidBB[pc] & sq)
                PSQOffsets[pc][sq] = cumulativeOffset++;
    return PSQOffsets;
}();

bool K6H4::requires_mid_mirror(const Position& pos, Color c) {
    return ((1ULL << 63) & pos.mid_encoding(c) & pos.mid_encoding(~c))
        && (pos.mid_encoding(c) < BalanceEncoding
            || (pos.mid_encoding(c) == BalanceEncoding && pos.mid_encoding(~c) < BalanceEncoding));
}

// Get king bucket and mirror
std::pair<int, bool> K6H4::make_king_bucket(Color perspective, const Position& pos) {
    const Square ksq  = pos.king_square(perspective);
    const Square oksq = pos.king_square(~perspective);
    return KingBuckets[ksq][oksq][requires_mid_mirror(pos, perspective)];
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

    push(diff.from, diff.pc, false);

    if (diff.to != SQ_NONE)
        push(diff.to, diff.pc, true);

    if (diff.remove_sq != SQ_NONE)
        push(diff.remove_sq, diff.remove_pc, false);
}

int K6H4::block(const Position& pos, Color perspective) {
    static constexpr auto AttackBucket = []() {
        MultiArray<int, 3, 3, 3> v{};
        for (u8 rook = 0; rook <= 2; ++rook)
            for (u8 knight = 0; knight <= 2; ++knight)
                for (u8 cannon = 0; cannon <= 2; ++cannon)
                    v[rook][knight][cannon] = bool(rook) * 2 + bool(knight + cannon);
        return v;
    }();

    return AttackBucket[pos.count<ROOK>(perspective)][pos.count<KNIGHT>(perspective)]
                       [pos.count<CANNON>(perspective)];
}

K6H4::BlockState K6H4::block_state(const Position& pos) {
    BlockState state;
    for (Color c : {WHITE, BLACK})
        state[c] = {u8(block(pos, c)), make_king_bucket(c, pos).second};
    return state;
}

bool K6H4::requires_refresh(const DiffType& diff,
                            Color           perspective,
                            Block           blockBefore,
                            Block           blockAfter) {
    return diff.pc == make_piece(perspective, KING) || blockBefore != blockAfter;
}

}  // namespace Stockfish::Eval::NNUE::Features
