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

#include <algorithm>
#include <array>
#include <cassert>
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

// The number of a row is the first one of its (attacker, from, attacked) triple plus four times the
// number of smaller target squares that have rows. Orthogonal (R, C, P, K) and non-orthogonal
// (N, A, B) targets are disjoint per (from, to), so all pieces share a single targets table.
struct ThreatTables {
    MultiArray<u8, SQUARE_NB, 128>  targets;  // Number of a target square
    MultiArray<u64, SQUARE_NB, 256> rows;     // First row, counting and valid targets
};

// Part of the number of a target square: the row of the mirror image is the right one. This tells
// the two sides of the middle file apart. And every second target has it, otherwise all rows for the
// threats of a piece would be in the same quarter of a first level cache of 32 KB.
constexpr u8 MirrorFlag = 64;

constexpr u32 threat_view(Color perspective, bool mirror) {
    return u32(perspective) | (u32(mirror) << 1);
}

Bitboard attacks_from(Piece pc, Square from) {
    const PieceType pt = type_of(pc);
    return pt == PAWN ? Attacks::attacks_bb(PAWN, from, color_of(pc))
         : pt == CANNON
           ? Attacks::sliding_attack<CANNON>(from, Attacks::unconstrained_attacks_bb(KING, from))
           : Attacks::attacks_bb(pt, from);
}

// Some threats imply the existence of the corresponding ones in the opposite direction
bool is_mutual(Piece attacker, Square from, Square to, Piece attacked) {
    const PieceType pt    = type_of(attacker);
    const bool      enemy = color_of(attacker) != color_of(attacked);
    return pt == type_of(attacked) && pt != KNIGHT
        && (pt != PAWN || (enemy ? file_of(from) == file_of(to) : rank_of(from) == rank_of(to)));
}

// Only one of two mutual threats counts: that of the white piece or, if both have the same color,
// that of the piece nearer to the middle file
bool counts(Piece attacker, Square from, Square to, Piece attacked) {
    const auto order = [](Square s) {
        return std::min(int(file_of(s)), FILE_I - file_of(s)) * SQUARE_NB + s;
    };
    return !is_mutual(attacker, from, to, attacked)
        || (color_of(attacker) != color_of(attacked) ? color_of(attacker) == WHITE
                                                     : order(from) > order(to));
}

const auto Threats = []() {
    ThreatTables t{};

    for (Square from = SQ_A0; from <= SQ_I9; ++from)
    {
        const Bitboard orth = attacks_from(W_ROOK, from);
        const Bitboard diag = attacks_from(W_KNIGHT, from) | attacks_from(W_ADVISOR, from)
                            | attacks_from(W_BISHOP, from);
        assert(!(orth & diag));

        for (Bitboard targets : {orth, diag})
        {
            u8 count = 0;
            while (targets)
            {
                const Square to     = pop_lsb(targets);
                u8&          number = t.targets[from][to];

                if (rank_of(from) > RANK_4)
                    number = t.targets[flip_rank(from)][flip_rank(to)];
                else if (file_of(from) > FILE_E)
                    number = t.targets[flip_file(from)][flip_file(to)];
                else if (file_of(from) == FILE_E && file_of(to) > FILE_E)
                    number = t.targets[from][flip_file(to)] ^ MirrorFlag;
                else
                {
                    number = count % 2 * MirrorFlag + count;
                    ++count;
                }
            }
            assert(count < 24);
        }
    }

    // The king of a perspective never stands on the right of its palace, that of the other side does
    const auto valid_bb = [](Piece pc) {
        return type_of(pc) == KING ? HalfBB[color_of(pc)] & Palace : K6H4::ValidBB[pc];
    };

    u64 count = 0;
    for (Piece attacker : K6H4::AllPieces)
        for (Square from = SQ_A0; from <= SQ_I9; ++from)
            for (Piece attacked : K6H4::AllPieces)
            {
                Bitboard targets = 0;
                if ((valid_bb(attacker) & from)
                    && (FullThreats::ValidPairs[attacker][attacked]
                        || FullThreats::ValidPairs[~attacker][~attacked]))
                    targets = attacks_from(attacker, from) & valid_bb(attacked);

                u64 valid = 0, counting = 0;
                while (targets)
                {
                    const Square to  = pop_lsb(targets);
                    const u64    bit = 1ULL << (t.targets[from][to] % MirrorFlag);
                    valid |= bit;
                    if (counts(attacker, from, to, attacked))
                        counting |= bit;
                }

                u64 first = count;
                if (color_of(attacker) == BLACK)
                    first = t.rows[flip_rank(from)][(u32(~attacker) << 4) | u32(~attacked)] >> 48
                          ^ threat_view(BLACK, false);
                else if (file_of(from) > FILE_E)
                    first = t.rows[flip_file(from)][(u32(attacker) << 4) | u32(attacked)] >> 48
                          ^ threat_view(WHITE, true);
                else
                    count += 4 * popcount(valid);

                t.rows[from][(u32(attacker) << 4) | u32(attacked)] =
                  first << 48 | counting << 24 | valid;
            }
    assert(count == FullThreats::RowCount);

    return t;
}();

// Number of the row of a threat for White without mirror. Returns whether the threat counts and
// is a feature for one of the perspectives at least.
sf_always_inline bool row_number(const DirtyThreat& threat, u32& number) {
    const u32 raw    = threat.raw();
    const u32 from   = raw & 0xFF;
    const u32 to     = (raw >> 8) & 0xFF;
    const u32 pair   = (raw >> 16) & 0xFF;
    const u32 target = Threats.targets[from][to];
    const u64 rows   = Threats.rows[from][pair];
    const u32 n      = target & 31;

    static_assert(MirrorFlag / 32 == threat_view(WHITE, true));
    number = (u32(rows >> 48) + 4 * popcount(rows & ((1ULL << n) - 1))) ^ (target >> 5);
    return (rows >> (24 + n)) & 1;
}

}  // namespace

std::vector<u16> FullThreats::features_of_rows() {
    std::vector<u16> features(RowCount, Dimensions);
    u16              featureIdx = 0;

    for (Piece attacker : K6H4::AllPieces)
        for (Square from = SQ_A0; from <= SQ_I9; ++from)
            for (Piece attacked : K6H4::AllPieces)
            {
                Bitboard targets = 0;
                if (ValidPairs[attacker][attacked] && (K6H4::ValidBB[attacker] & from))
                    targets = attacks_from(attacker, from) & K6H4::ValidBB[attacked];

                while (targets)
                {
                    const Square to = pop_lsb(targets);
                    if (from < to && is_mutual(attacker, from, to, attacked))
                        continue;

                    for (Color c : {WHITE, BLACK})
                        for (bool mirror : {false, true})
                        {
                            // The threat that this view shows as the feature
                            const auto&  square = K6H4::IndexMap[mirror][c];
                            const Square s1 = Square(square[from]), s2 = Square(square[to]);
                            const Piece  pc1 = c == WHITE ? attacker : ~attacker;
                            const Piece  pc2 = c == WHITE ? attacked : ~attacked;

                            u32        number;
                            const bool ok = row_number(counts(pc1, s1, s2, pc2)
                                                         ? DirtyThreat(pc1, pc2, s1, s2, true)
                                                         : DirtyThreat(pc2, pc1, s2, s1, true),
                                                       number);
                            assert(ok);
                            (void) ok;
                            const u32 row = number ^ threat_view(c, mirror);
                            assert(row < RowCount);
                            assert(features[row] == Dimensions || features[row] == featureIdx);
                            features[row] = featureIdx;
                        }
                    ++featureIdx;
                }
            }
    assert(featureIdx == Dimensions);

    return features;
}

void FullThreats::list_active_rows(Color                   perspective,
                                   const Position&         pos,
                                   const ThreatWeightType* weights,
                                   RowLists&               lists) {
    const Square ksq  = pos.king_square(perspective);
    const Square oksq = pos.king_square(~perspective);
    auto& [_, mirror] = K6H4::KingBuckets[ksq][oksq][K6H4::requires_mid_mirror(pos, perspective)];
    const u32 flip    = threat_view(perspective, mirror);

#ifdef USE_AVX512ICL
    const Bitboard occupied = pos.pieces();
    const Bitboard beside   = shift(occupied, EAST) | shift(occupied, WEST);

    Bitboard bb = occupied ^ pos.pieces(PAWN);
    bb |= pos.pieces(WHITE, PAWN) & (shift(occupied, SOUTH) | (HalfBB[BLACK] & beside));
    bb |= pos.pieces(BLACK, PAWN) & (shift(occupied, NORTH) | (HalfBB[WHITE] & beside));

    do
    {
        DirtyThreats threats;
        bb = pos.add_threats(bb, threats);
        for (const auto& dirty : threats.list)
        {
            u32        number;
            const bool valid = row_number(dirty, number);
            lists.push(RowLists::row(weights, number ^ flip), true, valid);
        }
    } while (bb);
#else
    const Bitboard occupied = pos.pieces();
    const i8**     added    = lists.added;

    const auto emit_attacks = [&](Square from, Piece attacker, Bitboard attacks) {
        if (!attacks)
            return;
        const u8*  targetRow = Threats.targets[from].data();
        const u64* rowBase   = &Threats.rows[from][u32(attacker) << 4];
        while (attacks)
        {
            const Square to     = pop_lsb(attacks);
            const u32    target = targetRow[to];
            const u64    rows   = rowBase[pos.piece_on(to)];
            const u32    n      = target & 31;
            if ((rows >> (24 + n)) & 1)
            {
                const u32 number =
                  (u32(rows >> 48) + 4 * popcount(rows & ((1ULL << n) - 1))) ^ (target >> 5);
                *added++ = RowLists::row(weights, number ^ flip);
            }
        }
    };

    for (Bitboard b = pos.pieces(ROOK); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from),
                     Attacks::SliderMagics[from].attack_bb<ROOK>(from, occupied) & occupied);
    }
    for (Bitboard b = pos.pieces(CANNON); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from),
                     Attacks::SliderMagics[from].attack_bb<CANNON>(from, occupied) & occupied);
    }
    for (Bitboard b = pos.pieces(KNIGHT); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from),
                     Attacks::magic(from, KNIGHT).attack_bb(occupied) & occupied);
    }
    for (Bitboard b = pos.pieces(BISHOP); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from),
                     Attacks::magic(from, BISHOP).attack_bb(occupied) & occupied);
    }
    for (Bitboard b = pos.pieces(ADVISOR); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from), Attacks::PseudoAttacks[ADVISOR][from] & occupied);
    }
    for (Bitboard b = pos.pieces(KING); b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, pos.piece_on(from), Attacks::PseudoAttacks[KING][from] & occupied);
    }

    const Bitboard beside = shift(occupied, EAST) | shift(occupied, WEST);
    for (Bitboard b = pos.pieces(WHITE, PAWN) & (shift(occupied, SOUTH) | (HalfBB[BLACK] & beside));
         b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, W_PAWN, Attacks::PseudoAttacks[NO_PIECE_TYPE][from] & occupied);
    }
    for (Bitboard b = pos.pieces(BLACK, PAWN) & (shift(occupied, NORTH) | (HalfBB[WHITE] & beside));
         b;)
    {
        const Square from = pop_lsb(b);
        emit_attacks(from, B_PAWN, Attacks::PseudoAttacks[PAWN][from] & occupied);
    }

    lists.added = added;
#endif
}

// No branches but the loop itself: what is listed where is a surprise
void FullThreats::list_changed_rows(Color                   perspective,
                                    bool                    mirror,
                                    const DiffType&         diff,
                                    const ThreatWeightType* weights,
                                    RowLists&               lists,
                                    bool                    takeBack) {
    const u32 flip = threat_view(perspective, mirror);

    for (const auto& dirty : diff.list)
    {
        u32        number;
        const bool valid = row_number(dirty, number);

        lists.push(RowLists::fetched_row(weights, number ^ flip), dirty.add() != takeBack, valid);
    }
}

}  // namespace Stockfish::Eval::NNUE::Features
