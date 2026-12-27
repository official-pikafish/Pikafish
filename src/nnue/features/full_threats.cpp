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

// Definition of input features FullThreats of NNUE evaluation function

#include "full_threats.h"

#include <array>
#include <utility>

#include "../../attacks.h"
#include "../../bitboard.h"
#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"
#include "k6h4.h"

namespace Stockfish::Eval::NNUE::Features {

// Lookup array for indexing threats
auto ThreatOffsets = []() {
    MultiArray<u16, PIECE_NB, SQUARE_NB, SQUARE_NB, PIECE_NB> ThreatOffsets{};

    // Initialize threat offsets to be all Dimension
    for (u8 i = 0; i < PIECE_NB; ++i)
        for (u8 j = 0; j < SQUARE_NB; ++j)
            for (u8 k = 0; k < SQUARE_NB; ++k)
                for (u8 l = 0; l < PIECE_NB; ++l)
                    ThreatOffsets[i][j][k][l] = FullThreats::Dimensions;

    int cumulativeOffset = 0;
    for (Piece attacker : K6H4::AllPieces)
    {
        PieceType pt = type_of(attacker);

        for (Square from = SQ_A0; from <= SQ_I9; ++from)
            if (K6H4::ValidBB[attacker] & from)
            {
                Bitboard attacks = Bitboard(0);
                if (pt == PAWN)
                    attacks = Attacks::attacks_bb(PAWN, from, color_of(attacker));
                else if (pt == CANNON)
                    attacks = Attacks::sliding_attack<CANNON>(
                      from, Attacks::unconstrained_attacks_bb(KING, from));
                else
                    attacks = Attacks::attacks_bb(pt, from);

                for (Piece attacked : K6H4::AllPieces)
                    if (FullThreats::ValidPairs[attacker][attacked])
                    {
                        Bitboard targets = attacks & K6H4::ValidBB[attacked];
                        while (targets)
                        {
                            Square to = pop_lsb(targets);

                            // Some threats imply the existence of the corresponding ones in the opposite
                            // direction. We filter them here to ensure only one such threat is active.
                            bool enemy     = color_of(attacker) != color_of(attacked);
                            bool same_file = file_of(from) == file_of(to);
                            bool same_rank = rank_of(from) == rank_of(to);
                            bool semi_excluded =
                              pt == type_of(attacked)
                              && (pt != PAWN || (enemy && same_file) || (!enemy && same_rank))
                              && pt != KNIGHT;
                            if (!semi_excluded || from > to)
                                ThreatOffsets[attacker][from][to][attacked] = cumulativeOffset++;
                        }
                    }
            }
    }

    return ThreatOffsets;
}();

// Index of a feature for a given king position and another piece on some square
sf_always_inline IndexType FullThreats::make_index(
  Color perspective, Piece attacker, Square from, Square to, Piece attacked, bool mirror) {
    from = (Square) K6H4::IndexMap[mirror][perspective == BLACK][from];
    to   = (Square) K6H4::IndexMap[mirror][perspective == BLACK][to];

    if (perspective == BLACK)
    {
        attacker = ~attacker;
        attacked = ~attacked;
    }

    return ThreatOffsets[attacker][from][to][attacked];
}

void FullThreats::list_active_rows(Color                   perspective,
                                   const Position&         pos,
                                   const ThreatWeightType* weights,
                                   RowLists&               lists) {
    const Square ksq  = pos.king_square(perspective);
    const Square oksq = pos.king_square(~perspective);
    auto& [_, mirror] = K6H4::KingBuckets[ksq][oksq][K6H4::requires_mid_mirror(pos, perspective)];
    const Bitboard occupied = pos.pieces();
    const Bitboard beside   = shift(occupied, EAST) | shift(occupied, WEST);

    Bitboard bb = occupied ^ pos.pieces(PAWN);
    bb |= pos.pieces(WHITE, PAWN) & (shift(occupied, SOUTH) | (HalfBB[BLACK] & beside));
    bb |= pos.pieces(BLACK, PAWN) & (shift(occupied, NORTH) | (HalfBB[WHITE] & beside));

#ifdef USE_AVX512ICL
    do
    {
        DirtyThreats threats;
        bb = pos.add_threats(bb, threats);
        for (const auto& dirty : threats.list)
        {
            IndexType index = make_index(perspective, dirty.pc(), dirty.pc_sq(),
                                         dirty.threatened_sq(), dirty.threatened_pc(), mirror);
            lists.push(RowLists::row(weights, index), true, index < Dimensions);
        }
    } while (bb);
#else
    while (bb)
    {
        Square    from     = pop_lsb(bb);
        Piece     attacker = pos.piece_on(from);
        PieceType pt       = type_of(attacker);
        Color     c        = color_of(attacker);
        Bitboard  attacks  = (pt == PAWN ? Attacks::attacks_bb(PAWN, from, c)
                                         : Attacks::attacks_bb(pt, from, occupied))
                           & occupied;

        while (attacks)
        {
            Square    to       = pop_lsb(attacks);
            Piece     attacked = pos.piece_on(to);
            IndexType index    = make_index(perspective, attacker, from, to, attacked, mirror);

            lists.push(RowLists::row(weights, index), true, index < Dimensions);
        }
    }
#endif
}

void FullThreats::list_changed_rows(Color                   perspective,
                                    bool                    mirror,
                                    const DiffType&         diff,
                                    const ThreatWeightType* weights,
                                    RowLists&               lists,
                                    bool                    takeBack) {
    for (const auto& dirty : diff.list)
    {
        auto attacker = dirty.pc();
        auto attacked = dirty.threatened_pc();
        auto from     = dirty.pc_sq();
        auto to       = dirty.threatened_sq();

        IndexType index = make_index(perspective, attacker, from, to, attacked, mirror);

        lists.push(RowLists::fetched_row(weights, index), dirty.add() != takeBack,
                   index < Dimensions);
    }
}

void FullThreats::list_changed_rows_both(bool                    white_mirror,
                                         bool                    black_mirror,
                                         const DiffType&         diff,
                                         const ThreatWeightType* weights,
                                         RowLists&               white_lists,
                                         RowLists&               black_lists) {
    for (const auto& dirty : diff.list)
    {
        const Piece  attacker = dirty.pc();
        const Piece  attacked = dirty.threatened_pc();
        const Square from     = dirty.pc_sq();
        const Square to       = dirty.threatened_sq();
        const bool   add      = dirty.add();

        const IndexType white_index = make_index(WHITE, attacker, from, to, attacked, white_mirror);
        const IndexType black_index = make_index(BLACK, attacker, from, to, attacked, black_mirror);

        white_lists.push(RowLists::fetched_row(weights, white_index), add,
                         white_index < Dimensions);
        black_lists.push(RowLists::fetched_row(weights, black_index), add,
                         black_index < Dimensions);
    }
}

}  // namespace Stockfish::Eval::NNUE::Features
