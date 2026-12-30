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

#include "movegen.h"

#include <cassert>

#include "attacks.h"
#include "bitboard.h"
#include "position.h"

#ifdef USE_AVX512ICL
    #include <immintrin.h>
    #include "geometry.h"
#endif

namespace Stockfish {

using namespace Attacks;

namespace {

sf_always_inline Move* emit_moves(Move* moveList, Square from, Bitboard b) {
    u64 lo = u64(b);
    while (lo)
        *moveList++ = Move(from, pop_lsb(lo));
    u64 hi = u64(b >> 64);
    while (hi)
        *moveList++ = Move(from, Square(pop_lsb(hi) + 64));
    return moveList;
}

template<GenType Type>
Bitboard legal_targets(const Position& pos, Bitboard occupied, Bitboard checkers, Bitboard target) {
    Color  us  = pos.side_to_move();
    Square ksq = pos.king_square(us);

    assert(!(target & pos.pieces(us)));
    assert(Type != CAPTURES || !(target & ~occupied));

    // Every remaining check must be blocked or captured.
    while (checkers)
    {
        Square s = pop_lsb(checkers);
        target &= type_of(pos.piece_on(s)) == CANNON ? (between_bb(ksq, s) & ~occupied) | s
                                                     : between_bb(ksq, s);
    }

    // Placing a piece between an unobstructed cannon and our king creates a check.
    // Captures only land on occupied squares, so they can never block an unobstructed cannon.
    if constexpr (Type != CAPTURES)
        if (target)
        {
            Bitboard cannons = attacks_bb(ROOK, ksq) & pos.pieces(~us, CANNON);
            while (cannons)
            {
                Square   s       = pop_lsb(cannons);
                Bitboard between = between_bb(ksq, s) ^ square_bb(s);
                if (!(between & occupied))
                    target &= ~between;
            }
        }

    return target;
}

template<PieceType Pt, GenType Type>
Move* generate_moves(const Position& pos,
                     Move*           moveList,
                     Bitboard        target,
                     Color           us,
                     Bitboard        constrained,
                     Bitboard        safeTarget) {

    static_assert(Pt != KING, "Unsupported piece type in generate_moves()");

#ifdef USE_AVX512ICL
    if constexpr (Pt == ROOK || Pt == CANNON)
    {
        using namespace Geometry;

        Bitboard bb = pos.pieces(us, Pt);
        if (!bb)
            return moveList;

        const BoardBytes board       = load_board(pos.piece_array());
        const __m512i    colorBit    = _mm512_set1_epi8(8);
        const bool       hasSafeMask = Type == EVASIONS || (Type == QUIETS && safeTarget != target);

        while (bb)
        {
            const Square  from    = pop_lsb(bb);
            const __m512i squares = rayspace_permutation_for(from);
            const __m512i pieces  = permute_board(squares, board);
            const u64     occ     = non_zero(pieces) & ORTH_MASK;

            u64 mask = 0;
            if constexpr (Type != QUIETS)
            {
                const u64 first = find_first(occ);
                const u64 cand  = Pt == ROOK ? first : find_first(occ ^ first);
                const u64 enemy = us == WHITE ? _mm512_test_epi8_mask(pieces, colorBit)
                                              : _mm512_testn_epi8_mask(pieces, colorBit);
                mask |= cand & enemy;
            }
            if constexpr (Type != CAPTURES)
            {
                const u64 o = occ | OrthSentinel[from];
                mask |= (o - LANE_ONE) & ~o;
            }

            if constexpr (Type == CAPTURES)
                if (!(constrained & from))
                {
                    moveList = emit_orth_captures(moveList, from, squares, mask);
                    continue;
                }

            if (!mask)
                continue;

            if (constrained & from)
            {
                const Bitboard occupied = pos.pieces() ^ from;
                const Bitboard legal    = legal_targets<Type>(
                  pos, occupied, pos.checkers_to(~us, pos.king_square(us), occupied), target);
                if (!legal)
                    continue;
                mask &= ray_bitboard_mask(squares, legal);
            }
            else if (hasSafeMask)
            {
                if (!safeTarget)
                    continue;
                mask &= ray_bitboard_mask(squares, safeTarget);
            }

            moveList = emit_orth_moves(moveList, from, squares, mask);
        }

        return moveList;
    }
#endif

    Bitboard bb = pos.pieces(us, Pt);

    while (bb)
    {
        const Square   from          = pop_lsb(bb);
        const bool     isConstrained = bool(constrained & from);
        const Bitboard moveTarget    = Type == CAPTURES || isConstrained ? target : safeTarget;
        Bitboard       b;
        if constexpr (Pt != CANNON)
            b = (Pt != PAWN ? attacks_bb(Pt, from, pos.pieces()) : attacks_bb(PAWN, from, us))
              & moveTarget;
        else if constexpr (Type == CAPTURES)
            b = attacks_bb(CANNON, from, pos.pieces()) & moveTarget;
        else if constexpr (Type == QUIETS)
            b = attacks_bb(ROOK, from, pos.pieces()) & moveTarget;
        else
        {
            const auto [rookAtt, cannonAtt] = SliderMagics[from].attack_bb_both(from, pos.pieces());
            b = ((cannonAtt & pos.pieces(~us)) | (rookAtt & ~pos.pieces())) & moveTarget;
        }

        if (b && isConstrained)
        {
            Bitboard occupied = pos.pieces() ^ from;
            b = legal_targets<Type>(pos, occupied,
                                    pos.checkers_to(~us, pos.king_square(us), occupied), b);
        }

#ifdef USE_AVX512ICL
        if constexpr (Type != EVASIONS)
        {
            moveList = Geometry::emit_near_moves(moveList, from, b);
            continue;
        }
#endif

        moveList = emit_moves(moveList, from, b);
    }

    return moveList;
}

}  // namespace


// <CAPTURES> Generates all legal captures
// <QUIETS>   Generates all legal non-captures
// <EVASIONS> Generates all legal check evasions
//
// Returns a pointer to the end of the move list.
template<GenType Type>
Move* generate(const Position& pos, Move* moveList) {

    static_assert(Type != ALL, "Unsupported type in generate()");
    assert((Type == EVASIONS) == bool(pos.checkers()));

    pos.ensure_check_info();

    const Color  us     = pos.side_to_move();
    const Square ksq    = pos.king_square(us);
    Bitboard     target = Type == EVASIONS ? ~pos.pieces(us)
                        : Type == CAPTURES ? pos.pieces(~us)
                                           : ~pos.pieces();  // QUIETS

    Bitboard constrained = pos.blockers_for_king(us);
    if constexpr (Type == EVASIONS)
    {
        // Moving a checking cannon's screen also changes the set of legal targets.
        Bitboard checkers = pos.checkers() & pos.pieces(~us, CANNON);
        while (checkers)
            constrained |= between_bb(ksq, pop_lsb(checkers)) & pos.pieces(us);
    }

    Bitboard safeTarget = target;
    if constexpr (Type != CAPTURES)
        safeTarget = legal_targets<Type>(pos, pos.pieces(),
                                         Type == EVASIONS ? pos.checkers() : Bitboard(0), target);

    // Skip piece types with no enemy capture targets.
    const bool pawns   = Type != CAPTURES || (target & pawn_attacks_bb(us, pos.pieces(us, PAWN)));
    const bool bishops = Type != CAPTURES || (target & BishopBB[us]);
    const bool palace  = Type != CAPTURES || (target & Palace & HalfBB[us]);

    if (pawns)
        moveList = generate_moves<PAWN, Type>(pos, moveList, target, us, constrained, safeTarget);
    if (bishops)
        moveList = generate_moves<BISHOP, Type>(pos, moveList, target, us, constrained, safeTarget);
    if (palace)
        moveList =
          generate_moves<ADVISOR, Type>(pos, moveList, target, us, constrained, safeTarget);
    moveList = generate_moves<KNIGHT, Type>(pos, moveList, target, us, constrained, safeTarget);
    moveList = generate_moves<CANNON, Type>(pos, moveList, target, us, constrained, safeTarget);
    moveList = generate_moves<ROOK, Type>(pos, moveList, target, us, constrained, safeTarget);

    if (!palace)
        return moveList;

    Bitboard b = attacks_bb(KING, ksq) & target;
    if (b)
        b &= ~pos.threats_by(ALL_PIECES);
#ifdef USE_AVX512ICL
    moveList = Geometry::emit_near_moves(moveList, ksq, b);
#else
    moveList = emit_moves(moveList, ksq, b);
#endif

    return moveList;
}

// Explicit template instantiations
template Move* generate<CAPTURES>(const Position&, Move*);
template Move* generate<QUIETS>(const Position&, Move*);
template Move* generate<EVASIONS>(const Position&, Move*);

// generate<ALL> generates all the legal moves in the given position
template<>
Move* generate<ALL>(const Position& pos, Move* moveList) {
    return pos.checkers() ? generate<EVASIONS>(pos, moveList)
                          : generate<QUIETS>(pos, generate<CAPTURES>(pos, moveList));
}

}  // namespace Stockfish
