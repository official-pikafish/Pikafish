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
#include <cassert>
#include <memory>
#include <utility>
#include <vector>

#include "../../attacks.h"
#include "../../bitboard.h"
#include "../../misc.h"
#include "../../position.h"
#include "../../types.h"
#include "../nnue_common.h"
#include "k6h4.h"

namespace Stockfish::Eval::NNUE::Features {

namespace {

bool is_semi_excluded(Piece attacker, Square from, Square to, Piece attacked) {
    const PieceType pt        = type_of(attacker);
    const bool      enemy     = color_of(attacker) != color_of(attacked);
    const bool      same_file = file_of(from) == file_of(to);
    const bool      same_rank = rank_of(from) == rank_of(to);
    return pt == type_of(attacked) && (pt != PAWN || (enemy && same_file) || (!enemy && same_rank))
        && pt != KNIGHT;
}

bool is_canonical(Piece attacker, Square from, Square to, Piece attacked) {
    if (!is_semi_excluded(attacker, from, to, attacked))
        return true;
    return color_of(attacker) != color_of(attacked) ? color_of(attacker) == WHITE : from > to;
}

Bitboard attacks_for_table(Piece attacker, Square from) {
    const PieceType pt = type_of(attacker);
    if (pt == PAWN)
        return Attacks::attacks_bb(PAWN, from, color_of(attacker));
    if (pt == CANNON)
        return Attacks::sliding_attack<CANNON>(from, Attacks::unconstrained_attacks_bb(KING, from));
    return Attacks::attacks_bb(pt, from);
}

// Lookup array mapping raw board threats (attacker, from, to, attacked) to their WHITE unmirrored
// row index inside a 4-row block, or RowCount if there is no such threat row.
MultiArray<u16, PIECE_NB, SQUARE_NB, SQUARE_NB, PIECE_NB> ThreatRows;
std::array<u16, FullThreats::RowCount>                    FeaturesOfRows;

void init_threat_tables() {
    static const bool initialized = []() {
        constexpr u16 D = FullThreats::Dimensions;
        constexpr u16 R = FullThreats::RowCount;

        auto offsets =
          std::make_unique<MultiArray<u16, PIECE_NB, SQUARE_NB, SQUARE_NB, PIECE_NB>>();
        for (u8 i = 0; i < PIECE_NB; ++i)
            for (u8 j = 0; j < SQUARE_NB; ++j)
                for (u8 k = 0; k < SQUARE_NB; ++k)
                    for (u8 l = 0; l < PIECE_NB; ++l)
                        (*offsets)[i][j][k][l] = D;

        u16 cumulativeOffset = 0;
        for (Piece attacker : K6H4::AllPieces)
            for (Square from = SQ_A0; from <= SQ_I9; ++from)
                if (K6H4::ValidBB[attacker] & from)
                {
                    const Bitboard attacks = attacks_for_table(attacker, from);
                    for (Piece attacked : K6H4::AllPieces)
                        if (FullThreats::ValidPairs[attacker][attacked])
                        {
                            Bitboard targets = attacks & K6H4::ValidBB[attacked];
                            while (targets)
                            {
                                const Square to = pop_lsb(targets);
                                // Some threats imply the existence of the corresponding ones in
                                // the opposite direction. Filter them so only one is active.
                                if (!is_semi_excluded(attacker, from, to, attacked) || from > to)
                                    (*offsets)[attacker][from][to][attacked] = cumulativeOffset++;
                            }
                        }
                }
        assert(cumulativeOffset == D);

        const auto raw_feature = [&](Piece a, Square fr, Square to, Piece b) -> u16 {
            const u16 f = (*offsets)[a][fr][to][b];
            if (f < D)
                return f;
            if (is_semi_excluded(a, fr, to, b))
                return (*offsets)[b][to][fr][a];
            return D;
        };

        for (u8 i = 0; i < PIECE_NB; ++i)
            for (u8 j = 0; j < SQUARE_NB; ++j)
                for (u8 k = 0; k < SQUARE_NB; ++k)
                    for (u8 l = 0; l < PIECE_NB; ++l)
                        ThreatRows[i][j][k][l] = R;
        FeaturesOfRows.fill(D);

        // On the physical board W_KING can stand on file F (always mirrored to file D for WHITE)
        const auto full_valid_bb = [](Piece pc) {
            return pc == W_KING ? (HalfBB[WHITE] & Palace) : K6H4::ValidBB[pc];
        };

        u16 blockIdx = 0;
        for (Piece attacker : K6H4::AllPieces)
        {
            const Bitboard attackerBB = full_valid_bb(attacker);
            for (Square from = SQ_A0; from <= SQ_I9; ++from)
            {
                if (!(attackerBB & from))
                    continue;

                const Bitboard attacks = attacks_for_table(attacker, from);
                for (Piece attacked : K6H4::AllPieces)
                {
                    Bitboard targets = attacks & full_valid_bb(attacked);
                    while (targets)
                    {
                        const Square to = pop_lsb(targets);
                        if (!is_canonical(attacker, from, to, attacked)
                            || ThreatRows[attacker][from][to][attacked] != R)
                            continue;

                        const Square frR  = flip_rank(from);
                        const Square toR  = flip_rank(to);
                        const Square frM  = flip_file(from);
                        const Square toM  = flip_file(to);
                        const Square frRM = flip_rank(frM);
                        const Square toRM = flip_rank(toM);

                        const u16 w0 = raw_feature(attacker, from, to, attacked);
                        const u16 b0 = raw_feature(~attacker, frR, toR, ~attacked);
                        const u16 w1 = raw_feature(attacker, frM, toM, attacked);
                        const u16 b1 = raw_feature(~attacker, frRM, toRM, ~attacked);

                        if (w0 == D && b0 == D && w1 == D && b1 == D)
                            continue;

                        const u16 base = u16(4 * blockIdx);
                        const u16 odd  = u16(2 * (blockIdx & 1));
                        assert(base + 3 < R);

                        FeaturesOfRows[base + (0 ^ odd)] = w0;
                        FeaturesOfRows[base + (1 ^ odd)] = b0;
                        FeaturesOfRows[base + (2 ^ odd)] = w1;
                        FeaturesOfRows[base + (3 ^ odd)] = b1;

                        const auto assign = [&](Piece pa, Square pf, Square pt, Piece pb,
                                                u16 slot) {
                            if (!is_canonical(pa, pf, pt, pb))
                            {
                                std::swap(pa, pb);
                                std::swap(pf, pt);
                            }
                            assert(is_canonical(pa, pf, pt, pb));
                            const u16 row = base + (slot ^ odd);
                            if (ThreatRows[pa][pf][pt][pb] == R)
                                ThreatRows[pa][pf][pt][pb] = row;
#ifndef NDEBUG
                            else
                            {
                                const u16 prev = ThreatRows[pa][pf][pt][pb];
                                for (u16 flip = 0; flip < 4; ++flip)
                                    assert(FeaturesOfRows[prev ^ flip]
                                           == FeaturesOfRows[row ^ flip]);
                            }
#endif
                        };

                        assign(attacker, from, to, attacked, 0);
                        assign(~attacker, frR, toR, ~attacked, 1);
                        assign(attacker, frM, toM, attacked, 2);
                        assign(~attacker, frRM, toRM, ~attacked, 3);
                        ++blockIdx;
                    }
                }
            }
        }

        assert(blockIdx * 4 == R);
        return true;
    }();
    (void) initialized;
}

const bool ThreatTablesInitialized = (init_threat_tables(), true);

}  // namespace

std::vector<u16> FullThreats::features_of_rows() {
    init_threat_tables();
    return {FeaturesOfRows.begin(), FeaturesOfRows.end()};
}

void FullThreats::list_active_rows(Color                   perspective,
                                   const Position&         pos,
                                   const ThreatWeightType* weights,
                                   RowLists&               lists) {
    const Square ksq  = pos.king_square(perspective);
    const Square oksq = pos.king_square(~perspective);
    auto& [_, mirror] = K6H4::KingBuckets[ksq][oksq][K6H4::requires_mid_mirror(pos, perspective)];
    const IndexType flip     = IndexType(perspective) | (IndexType(mirror) << 1);
    const Bitboard  occupied = pos.pieces();
    const Bitboard  beside   = shift(occupied, EAST) | shift(occupied, WEST);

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
            const IndexType row =
              ThreatRows[dirty.pc()][dirty.pc_sq()][dirty.threatened_sq()][dirty.threatened_pc()];
            lists.push(RowLists::row(weights, row ^ flip), true, row < RowCount);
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
            Square          to       = pop_lsb(attacks);
            Piece           attacked = pos.piece_on(to);
            const IndexType row      = ThreatRows[attacker][from][to][attacked];

            lists.push(RowLists::row(weights, row ^ flip), true, row < RowCount);
        }
    }
#endif
}

// No branches but the loop itself: what is listed where is a surprise
void FullThreats::list_changed_rows(Color                   perspective,
                                    bool                    mirror,
                                    const DiffType&         diff,
                                    const ThreatWeightType* weights,
                                    RowLists&               lists,
                                    bool                    takeBack) {
    const IndexType flip = IndexType(perspective) | (IndexType(mirror) << 1);

    for (const auto& dirty : diff.list)
    {
        const IndexType row =
          ThreatRows[dirty.pc()][dirty.pc_sq()][dirty.threatened_sq()][dirty.threatened_pc()];

        lists.push(RowLists::fetched_row(weights, row ^ flip), dirty.add() != takeBack,
                   row < RowCount);
    }
}

}  // namespace Stockfish::Eval::NNUE::Features
