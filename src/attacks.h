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

#ifndef ATTACKS_H_INCLUDED
#define ATTACKS_H_INCLUDED

#include <array>
#include <cassert>
#include <initializer_list>
#include <utility>

#ifdef USE_PEXT
    #include <immintrin.h>
#endif

#include "bitboard.h"
#include "misc.h"
#include "types.h"

namespace Stockfish::Attacks {

// Puts one half of a bitboard on top of the other. Nothing gets lost if no two of its squares are
// 64 apart, as on a file, on a rank or around a square.
constexpr u64 fold(Bitboard b) { return u64(b) | u64(b >> 64); }

// Undoes this for a bitboard that has none but the given squares.
constexpr Bitboard unfold(u64 b, Bitboard squares) {
    return Bitboard(b & u64(squares >> 64)) << 64 | (b & u64(squares));
}

constexpr u64 rotr(u64 b, int shift) { return b >> (shift & 63) | b << (-shift & 63); }

// Split rank/file lookup for rook and cannon attacks.
struct alignas(64) SliderMagic {
#ifdef USE_PEXT
    Bitboard                       fileMask;
    Bitboard                       pseudoAttacks;
    const MultiArray<u32, 256, 2>* fileAttacks;
    const MultiArray<u8, 128, 2>*  rankAttacks;
    u8                             fileShift;
    u8                             rankOccShift;
    u8                             rankAttackShift;
    u8                             attackShift;

    template<PieceType Pt>
    sf_always_inline Bitboard attack_bb(Square s, Bitboard occupied) const {
        static_assert(Pt == ROOK || Pt == CANNON);
        const u64 lo   = u64(occupied);
        const u64 hi   = u64(occupied >> 64);
        const u32 fidx = u32(pext(occupied, fileMask, fileShift));
        const u32 ridx = u32((((s >= SQ_A7) ? hi : lo) >> rankOccShift) & 0x7F);
        const u64 att  = (*fileAttacks)[fidx][Pt == CANNON]
                       | (u64((*rankAttacks)[ridx][Pt == CANNON]) << rankAttackShift);
        return (Bitboard(_pdep_u64(att >> attackShift, u64(pseudoAttacks >> 64))) << 64)
             | _pdep_u64(att, u64(pseudoAttacks));
    }

    sf_always_inline std::pair<Bitboard, Bitboard> attack_bb_both(Square   s,
                                                                  Bitboard occupied) const {
        const u64   lo       = u64(occupied);
        const u64   hi       = u64(occupied >> 64);
        const u32   fidx     = u32(pext(occupied, fileMask, fileShift));
        const u32   ridx     = u32((((s >= SQ_A7) ? hi : lo) >> rankOccShift) & 0x7F);
        const auto& filePair = (*fileAttacks)[fidx];
        const auto& rankPair = (*rankAttacks)[ridx];
        const u64   attR     = filePair[0] | (u64(rankPair[0]) << rankAttackShift);
        const u64   attC     = filePair[1] | (u64(rankPair[1]) << rankAttackShift);
        const u64   pLo      = u64(pseudoAttacks);
        const u64   pHi      = u64(pseudoAttacks >> 64);
        return {(Bitboard(_pdep_u64(attR >> attackShift, pHi)) << 64) | _pdep_u64(attR, pLo),
                (Bitboard(_pdep_u64(attC >> attackShift, pHi)) << 64) | _pdep_u64(attC, pLo)};
    }
#else
    static constexpr int CannonOnFile = 2, CannonOnRank = 16;
    static constexpr u64 FileMagic = 0x0004004041010101ULL;

    Bitboard                    file, rank;
    u64                         fileMagic;
    const std::array<u32, 256>* fileAttacks;
    const std::array<u32, 128>* rankAttacks;
    u8                          fileShift, rankIndexShift, rankShift;

    sf_always_inline u64 file_attacks(Bitboard occupied) const {
        const u64 entry = (*fileAttacks)[fold(occupied & file) * fileMagic >> 56];
        return rotr(entry | entry << 32, fileShift);
    }

    sf_always_inline u64 rank_attacks(Bitboard occupied) const {
        return rotr((*rankAttacks)[rotr(fold(occupied & rank), rankIndexShift) & 0x7F], rankShift);
    }

    template<PieceType Pt>
    sf_always_inline Bitboard unfold_attacks(u64 onFile, u64 onRank) const {
        return unfold(Pt == CANNON ? rotr(onFile, CannonOnFile) : onFile, file)
             | unfold(Pt == CANNON ? rotr(onRank, CannonOnRank) : onRank, rank);
    }

    template<PieceType Pt>
    sf_always_inline Bitboard attack_bb(Square, Bitboard occupied) const {
        static_assert(Pt == ROOK || Pt == CANNON);
        return unfold_attacks<Pt>(file_attacks(occupied), rank_attacks(occupied));
    }

    sf_always_inline std::pair<Bitboard, Bitboard> attack_bb_both(Square, Bitboard occupied) const {
        const u64 onFile = file_attacks(occupied), onRank = rank_attacks(occupied);
        return {unfold_attacks<ROOK>(onFile, onRank), unfold_attacks<CANNON>(onFile, onRank)};
    }
#endif
};

extern const std::array<SliderMagic, SQUARE_NB> SliderMagics;

using SquareBB     = std::array<Bitboard, SQUARE_NB>;
using SquarePairBB = std::array<SquareBB, SQUARE_NB>;

extern const SquarePairBB LineBB;
extern const SquarePairBB BetweenBB;
extern const SquarePairBB inverse_RayPassBB;

// horizontal/vertical line passing through s1 and s2
inline Bitboard line_bb(Square s1, Square s2) {
    assert(is_ok(s1) && is_ok(s2));
    return LineBB[s1][s2];
}

// horizontal/vertical line segment or knight blocking square
// between s1 and s2, excluding s1 but including s2
inline Bitboard between_bb(Square s1, Square s2) {
    assert(is_ok(s1) && is_ok(s2));
    return BetweenBB[s1][s2];
}

// horizontal/vertical ray beyond s2 in the direction from s1 to s2,
// excluding both s1 and s2
inline Bitboard ray_pass_bb(Square s1, Square s2) {
    assert(is_ok(s1) && is_ok(s2));
    return inverse_RayPassBB[s2][s1];
}

// Returns true if the squares s1, s2 and s3 are aligned on a rank or file.
inline bool aligned(Square s1, Square s2, Square s3) { return bool(line_bb(s1, s2) & s3); }

// Returns the squares attacked by all pawns of the given color in a bitboard.
constexpr Bitboard pawn_attacks_bb(Color c, Bitboard pawns) {
    const Bitboard crossed = pawns & HalfBB[~c];
    return (c == WHITE ? shift(pawns, NORTH) : shift(pawns, SOUTH)) | shift(crossed, WEST)
         | shift(crossed, EAST);
}

// Returns the bitboard of target square for the given step
// from the given square. If the step is off the board, returns empty bitboard.
constexpr Bitboard safe_destination(Square s, int step) {
    constexpr auto abs = [](int v) { return v < 0 ? -v : v; };
    Square         to  = Square(s + step);
    return is_ok(to) && abs(file_of(s) - file_of(to)) <= 2 ? square_bb(to) : Bitboard(0);
}

template<PieceType pt>
constexpr Bitboard sliding_attack(Square sq, Bitboard occupied) {
    assert(pt == ROOK || pt == CANNON);
    Bitboard attacks = 0;

    for (Direction d : {NORTH, SOUTH, EAST, WEST})
    {
        bool hurdle = false;
        for (Square s = sq; Bitboard dest = safe_destination(s, d); s += d)
        {
            if (pt == ROOK || hurdle)
                attacks |= dest;

            if (occupied & dest)
            {
                if (pt == CANNON && !hurdle)
                    hurdle = true;
                else
                    break;
            }
        }
    }

    return attacks;
}

template<PieceType pt>
constexpr Square lame_leaper_leg(Square s, Square to) {
    const Direction step = ((int(rank_of(to)) - int(rank_of(s))) / 2) * NORTH
                         + ((int(file_of(to)) - int(file_of(s))) / 2) * EAST;
    return pt == KNIGHT_TO ? to - step : s + step;
}

template<PieceType pt>
constexpr auto lame_leaper_dirs() {
    if constexpr (pt == BISHOP)
        return std::array<Direction, 4>{2 * NORTH_EAST, 2 * SOUTH_EAST, 2 * SOUTH_WEST,
                                        2 * NORTH_WEST};
    else
        return std::array<Direction, 8>{2 * SOUTH + WEST, 2 * SOUTH + EAST, SOUTH + 2 * WEST,
                                        SOUTH + 2 * EAST, NORTH + 2 * WEST, NORTH + 2 * EAST,
                                        2 * NORTH + WEST, 2 * NORTH + EAST};
}

template<PieceType pt>
constexpr Bitboard lame_leaper_attack(Square s, Bitboard occupied) {
    Bitboard b = 0;
    for (Direction d : lame_leaper_dirs<pt>())
        if (Bitboard dest = safe_destination(s, d);
            dest && !(occupied & lame_leaper_leg<pt>(s, s + d)))
            b |= dest;
    if constexpr (pt == BISHOP)
        b &= HalfBB[rank_of(s) > RANK_4];
    return b;
}

inline constexpr auto PseudoAttacks = []() constexpr {
    std::array<std::array<Bitboard, SQUARE_NB>, PIECE_TYPE_NB + 3> t{};

    for (Square s1 = SQ_A0; s1 <= SQ_I9; ++s1)
    {
        const Bitboard b    = square_bb(s1);
        const Bitboard ns   = shift(b, NORTH) | shift(b, SOUTH);
        const Bitboard side = shift(b, WEST) | shift(b, EAST);

        t[NO_PIECE_TYPE][s1] = shift(b, NORTH) | (b & HalfBB[BLACK] ? side : Bitboard(0));
        t[PAWN][s1]          = shift(b, SOUTH) | (b & HalfBB[WHITE] ? side : Bitboard(0));
        t[PAWN_TO - 1][s1]   = shift(b, SOUTH) | (b & HalfBB[BLACK] ? side : Bitboard(0));
        t[PAWN_TO][s1]       = shift(b, NORTH) | (b & HalfBB[WHITE] ? side : Bitboard(0));

        t[ROOK][s1]   = rank_bb(s1) ^ file_bb(s1);
        t[BISHOP][s1] = lame_leaper_attack<BISHOP>(s1, 0);
        t[KNIGHT][s1] = lame_leaper_attack<KNIGHT>(s1, 0);

        // Unconstrained 1-step attacks, and palace-restricted attacks for king and advisor
        t[KING + 3][s1]    = ns | side;
        t[ADVISOR + 1][s1] = shift(ns, WEST) | shift(ns, EAST);
        if (Palace & s1)
        {
            t[KING][s1]    = t[KING + 3][s1] & Palace;
            t[ADVISOR][s1] = t[ADVISOR + 1][s1] & Palace;
        }
    }

    return t;
}();

// The bitboards of the squares around a square, all of them in two cache lines.
struct alignas(128) SquaresAround {
    Bitboard beside, diagonal;   // The squares next to it, whose pieces block knights and bishops
    Bitboard knight, bishop;     // Attacks on an empty board
    Bitboard pawnsTo[COLOR_NB];  // Where pawns attack it from
    Bitboard advisor, king;

    // From any of the squares that can block, the same four steps lead to a target or to another
    // square that is none. So a few rotations replace a table of the attacks.
    template<PieceType Pt>
    sf_always_inline Bitboard attack_bb(Bitboard occupied) const {
        u64 b = fold(~occupied & (Pt == KNIGHT ? beside : diagonal));
        if constexpr (Pt == KNIGHT_TO)
        {
            b |= rotr(b, NORTH - EAST);
            return unfold(rotr(b, EAST) | rotr(b, -NORTH), knight);
        }
        else
        {
            b |= rotr(b, NORTH_EAST - NORTH_WEST);
            return unfold(rotr(b, NORTH_WEST) | rotr(b, -NORTH_EAST),
                          Pt == KNIGHT ? knight : bishop);
        }
    }
};

inline constexpr auto Around = []() constexpr {
    std::array<SquaresAround, SQUARE_NB> around{};
    for (Square s = SQ_A0; s <= SQ_I9; ++s)
        around[s] = {PseudoAttacks[KING + 3][s],
                     PseudoAttacks[ADVISOR + 1][s],
                     PseudoAttacks[KNIGHT][s],
                     PseudoAttacks[BISHOP][s],
                     {PseudoAttacks[PAWN_TO - 1][s], PseudoAttacks[PAWN_TO][s]},
                     PseudoAttacks[ADVISOR][s],
                     PseudoAttacks[KING][s]};
    return around;
}();

// Returns the pseudo attacks of the given piece type
// assuming an empty board.
sf_always_inline constexpr Bitboard attacks_bb(PieceType pt, Square s, Color c = COLOR_NB) {

    assert(pt != KNIGHT_TO && ((pt != PAWN && pt != PAWN_TO) || c < COLOR_NB) && is_ok(s));
#if defined(__GNUC__)
    if (__builtin_constant_p(pt))
        switch (pt)
        {
        case KNIGHT :
            return Around[s].knight;
        case BISHOP :
            return Around[s].bishop;
        case PAWN_TO :
            return Around[s].pawnsTo[c];
        case ADVISOR :
            return Around[s].advisor;
        case KING :
            return Around[s].king;
        default :
            break;
        }
#endif
    if (pt != PAWN && pt != PAWN_TO)
        return PseudoAttacks[pt][s];
    else if (pt == PAWN)
        return PseudoAttacks[c == WHITE ? NO_PIECE_TYPE : PAWN][s];
    else  // if (pt == PAWN_TO)
        return PseudoAttacks[c == WHITE ? PAWN_TO - 1 : PAWN_TO][s];
}

// Returns the attacks by the given piece
// assuming the board is occupied according to the passed Bitboard.
// Sliding piece attacks do not continue past an occupied square.
sf_always_inline Bitboard attacks_bb(PieceType pt, Square s, Bitboard occupied) {

    assert(pt != PAWN && pt != PAWN_TO && is_ok(s));

    switch (pt)
    {
    case BISHOP :
        return Around[s].attack_bb<BISHOP>(occupied);
    case ROOK :
        return SliderMagics[s].attack_bb<ROOK>(s, occupied);
    case CANNON :
        return SliderMagics[s].attack_bb<CANNON>(s, occupied);
    case KNIGHT :
        return Around[s].attack_bb<KNIGHT>(occupied);
    case KNIGHT_TO :
        return Around[s].attack_bb<KNIGHT_TO>(occupied);
    default :
        return PseudoAttacks[pt][s];
    }
}

sf_always_inline constexpr Bitboard unconstrained_attacks_bb(PieceType pt, Square s) {

    assert((pt == KING || pt == ADVISOR) && is_ok(s));
    return PseudoAttacks[pt == KING ? KING + 3 : ADVISOR + 1][s];
}

constexpr Bitboard leaper_pass_bb(Square s1, Square s2) {
    assert(is_ok(s1) && is_ok(s2));
    const Bitboard base = unconstrained_attacks_bb(KING, s1) & s2    ? attacks_bb(KNIGHT, s1)
                        : unconstrained_attacks_bb(ADVISOR, s1) & s2 ? attacks_bb(BISHOP, s1)
                                                                     : Bitboard(0);
    return base & unconstrained_attacks_bb(ADVISOR, s2);
}

}  // namespace Stockfish::Attacks

#endif  // #ifndef ATTACKS_H_INCLUDED
