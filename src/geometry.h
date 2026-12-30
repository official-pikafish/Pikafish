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

#ifndef GEOMETRY_H_INCLUDED
#define GEOMETRY_H_INCLUDED

#include <array>
#include <tuple>

#ifdef USE_AVX2
    #include <immintrin.h>
#endif

#include "bitboard.h"
#include "nnue/features/full_threats.h"
#include "types.h"

namespace Stockfish {
namespace Geometry {

// Xiangqi 64-byte rayspace uses 4 x 16-byte lanes (N, E, S, W):
//   byte  0..8 : orthogonal ray distance 1..9 (byte 8 is SQ_NONE for E/W)
//   byte  9    : diagonal distance 1 (NE, SE, SW, NW)
//   byte 10    : diagonal distance 2 (2NE, 2SE, 2SW, 2NW)
//   byte 11..12: 2 knight squares sharing byte 0 as outgoing leg
//   byte 13..15: unused (SQ_NONE -> reads board[SQ_NONE] == NO_PIECE)
// Opposite orthogonal and diagonal lanes are strictly 32 bytes apart.
constexpr u64 ORTH_MASK    = 0x01FF'01FF'01FF'01FFULL;
constexpr u64 ORTH1_MASK   = 0x0001'0001'0001'0001ULL;
constexpr u64 DIAG1_MASK   = 0x0200'0200'0200'0200ULL;
constexpr u64 DIAG2_MASK   = 0x0400'0400'0400'0400ULL;
constexpr u64 KNIGHT_SLOTS = 0x1800'1800'1800'1800ULL;
constexpr u64 LANE_ONE     = 0x0001'0001'0001'0001ULL;

constexpr bool in_palace(Color c, Square s) {
    return file_of(s) >= FILE_D && file_of(s) <= FILE_F
        && (c == WHITE ? rank_of(s) <= RANK_2 : rank_of(s) >= RANK_7);
}

constexpr bool in_same_palace(Square s1, Square s2) {
    return (in_palace(WHITE, s1) && in_palace(WHITE, s2))
        || (in_palace(BLACK, s1) && in_palace(BLACK, s2));
}

constexpr bool same_half(Square s1, Square s2) {
    return (rank_of(s1) <= RANK_4) == (rank_of(s2) <= RANK_4);
}

alignas(64) inline constexpr auto Permutations = []() constexpr {
    // {dr, df}; {0, 0} marks an unused slot (always maps to SQ_NONE)
    // clang-format off
    constexpr std::array<std::tuple<i8, i8>, 64> offsets{{
      // Lane 0: N + NE + N-leg knights
      {1, 0},  {2, 0},  {3, 0},  {4, 0},  {5, 0},   {6, 0},  {7, 0}, {8, 0},
      {9, 0},  {1, 1},  {2, 2},  {2, -1}, {2, 1},   {0, 0},  {0, 0}, {0, 0},
      // Lane 1: E + SE + E-leg knights
      {0, 1},  {0, 2},  {0, 3},  {0, 4},  {0, 5},   {0, 6},  {0, 7}, {0, 8},
      {0, 0},  {-1, 1}, {-2, 2}, {1, 2},  {-1, 2},  {0, 0},  {0, 0}, {0, 0},
      // Lane 2: S + SW + S-leg knights
      {-1, 0}, {-2, 0}, {-3, 0}, {-4, 0}, {-5, 0},  {-6, 0}, {-7, 0}, {-8, 0},
      {-9, 0}, {-1, -1}, {-2, -2}, {-2, 1}, {-2, -1}, {0, 0}, {0, 0}, {0, 0},
      // Lane 3: W + NW + W-leg knights
      {0, -1}, {0, -2}, {0, -3}, {0, -4}, {0, -5},  {0, -6}, {0, -7}, {0, -8},
      {0, 0},  {1, -1}, {2, -2}, {-1, -2}, {1, -2}, {0, 0},  {0, 0}, {0, 0},
    }};
    // clang-format on

    std::array<std::array<Square, 64>, SQUARE_NB> permutations{};
    for (int focus = SQ_A0; focus <= SQ_I9; ++focus)
    {
        const Square s = static_cast<Square>(focus);
        for (int i = 0; i < 64; ++i)
        {
            const int dr = std::get<0>(offsets[i]);
            const int df = std::get<1>(offsets[i]);
            if (dr == 0 && df == 0)
            {
                permutations[s][i] = SQ_NONE;
                continue;
            }
            const int r        = static_cast<int>(rank_of(s)) + dr;
            const int f        = static_cast<int>(file_of(s)) + df;
            permutations[s][i] = (r < 0 || r >= RANK_NB || f < 0 || f >= FILE_NB)
                                 ? SQ_NONE
                                 : make_square(static_cast<File>(f), static_cast<Rank>(r));
        }
    }
    return permutations;
}();

enum PieceBit : u8 {
    PBIT_NONE       = 0,
    PBIT_WHITE_PAWN = 0b00000001,
    PBIT_BLACK_PAWN = 0b00000010,
    PBIT_ROOK       = 0b00000100,
    PBIT_CANNON     = 0b00001000,
    PBIT_KNIGHT     = 0b00010000,
    PBIT_BISHOP     = 0b00100000,
    PBIT_ADVISOR    = 0b01000000,
    PBIT_KING       = 0b10000000,
};

constexpr PieceBit operator|(PieceBit a, PieceBit b) {
    return static_cast<PieceBit>(static_cast<u8>(a) | static_cast<u8>(b));
}

constexpr PieceBit& operator|=(PieceBit& a, PieceBit b) { return a = a | b; }

alignas(16) inline constexpr auto PieceToPieceBit = []() constexpr {
    std::array<PieceBit, 16> lut{};
    lut[W_ROOK]    = PBIT_ROOK;
    lut[B_ROOK]    = PBIT_ROOK;
    lut[W_ADVISOR] = PBIT_ADVISOR;
    lut[B_ADVISOR] = PBIT_ADVISOR;
    lut[W_CANNON]  = PBIT_CANNON;
    lut[B_CANNON]  = PBIT_CANNON;
    lut[W_PAWN]    = PBIT_WHITE_PAWN;
    lut[B_PAWN]    = PBIT_BLACK_PAWN;
    lut[W_KNIGHT]  = PBIT_KNIGHT;
    lut[B_KNIGHT]  = PBIT_KNIGHT;
    lut[W_BISHOP]  = PBIT_BISHOP;
    lut[B_BISHOP]  = PBIT_BISHOP;
    lut[W_KING]    = PBIT_KING;
    lut[B_KING]    = PBIT_KING;
    return lut;
}();

// Incoming piece-type mask per focus square (excluding CANNON, which attacks from `second`).
alignas(64) inline constexpr auto IncomingThreatsMask = []() constexpr {
    std::array<std::array<PieceBit, 64>, SQUARE_NB> masks{};
    for (int focus = SQ_A0; focus <= SQ_I9; ++focus)
    {
        const Square s = static_cast<Square>(focus);
        for (int i = 0; i < 64; ++i)
        {
            const Square sq = Permutations[s][i];
            if (sq == SQ_NONE)
                continue;

            const int lane = i / 16;
            const int pos  = i % 16;
            PieceBit  m    = PBIT_NONE;

            if (pos == 0)
            {
                m |= PBIT_ROOK;
                if (in_same_palace(s, sq))
                    m |= PBIT_KING;
                if (lane == 2)  // s + SOUTH: white pawn attacks north
                    m |= PBIT_WHITE_PAWN;
                else if (lane == 0)  // s + NORTH: black pawn attacks south
                    m |= PBIT_BLACK_PAWN;
                else  // s + EAST / WEST: crossed-river pawn attacks sideways
                    m |= (rank_of(s) >= RANK_5 ? PBIT_WHITE_PAWN : PBIT_BLACK_PAWN);
            }
            else if (pos <= 8)
                m |= PBIT_ROOK;
            else if (pos == 9)
            {
                if (in_same_palace(s, sq))
                    m |= PBIT_ADVISOR;
            }
            else if (pos == 10)
            {
                if (same_half(s, sq))
                    m |= PBIT_BISHOP;
            }
            else if (pos == 11 || pos == 12)
                m |= PBIT_KNIGHT;

            masks[s][i] = m;
        }
    }
    return masks;
}();

// Outgoing target slot mask per (piece, focus square), before occupancy/leg/eye gating.
inline constexpr auto OutgoingThreatsMask = []() constexpr {
    std::array<std::array<u64, SQUARE_NB>, PIECE_NB> masks{};

    for (int focus = SQ_A0; focus <= SQ_I9; ++focus)
    {
        const Square s = static_cast<Square>(focus);

        masks[W_ROOK][s] = masks[B_ROOK][s] = ORTH_MASK;
        masks[W_CANNON][s] = masks[B_CANNON][s] = ORTH_MASK;
        masks[W_KNIGHT][s] = masks[B_KNIGHT][s] = KNIGHT_SLOTS;

        masks[W_PAWN][s] =
          (1ULL << 0) | (rank_of(s) >= RANK_5 ? ((1ULL << 16) | (1ULL << 48)) : 0ULL);
        masks[B_PAWN][s] =
          (1ULL << 32) | (rank_of(s) <= RANK_4 ? ((1ULL << 16) | (1ULL << 48)) : 0ULL);

        u64 kingMask    = 0;
        u64 advisorMask = 0;
        u64 bishopMask  = 0;
        for (int d = 0; d < 4; ++d)
        {
            const Square orth1 = Permutations[s][d * 16 + 0];
            if (orth1 != SQ_NONE && in_same_palace(s, orth1))
                kingMask |= 1ULL << (d * 16 + 0);

            const Square diag1 = Permutations[s][d * 16 + 9];
            if (diag1 != SQ_NONE && in_same_palace(s, diag1))
                advisorMask |= 1ULL << (d * 16 + 9);

            const Square diag2 = Permutations[s][d * 16 + 10];
            if (diag2 != SQ_NONE && same_half(s, diag2))
                bishopMask |= 1ULL << (d * 16 + 10);
        }

        masks[W_KING][s] = masks[B_KING][s] = kingMask;
        masks[W_ADVISOR][s] = masks[B_ADVISOR][s] = advisorMask;
        masks[W_BISHOP][s] = masks[B_BISHOP][s] = bishopMask;
    }
    return masks;
}();

// Valid bishop-eye discovery lanes per focus square: bit d*16+9 is set iff both
// diag1(d) and opposite diag1(d^2) are on-board and on the same half of the board.
inline constexpr auto BishopDiscMask = []() constexpr {
    std::array<u64, SQUARE_NB> masks{};
    for (int focus = SQ_A0; focus <= SQ_I9; ++focus)
    {
        const Square s = static_cast<Square>(focus);
        u64          m = 0;
        for (int d = 0; d < 4; ++d)
        {
            const Square sq1 = Permutations[s][d * 16 + 9];
            const Square sq2 = Permutations[s][((d + 2) & 3) * 16 + 9];
            if (sq1 != SQ_NONE && sq2 != SQ_NONE && same_half(sq1, sq2))
                m |= 1ULL << (d * 16 + 9);
        }
        masks[s] = m;
    }
    return masks;
}();

// Valid (attacker, attacked) pairs active in at least one NNUE perspective:
// keep if valid for WHITE perspective (a, b) or BLACK perspective (~a, ~b).
inline constexpr auto KeepPairs = []() constexpr {
    const auto& valid = Eval::NNUE::Features::FullThreats::ValidPairs;
    std::array<std::array<bool, PIECE_NB>, PIECE_NB> keep{};
    for (int a = 1; a < PIECE_NB; ++a)
        for (int b = 1; b < PIECE_NB; ++b)
            if (a != 8 && b != 8)
                keep[a][b] = valid[a][b] || valid[a ^ 8][b ^ 8];
    return keep;
}();

// 16-byte shuffle LUTs (0xFF = keep, 0x00 = drop) for direct vpshufb on `pieces`.
alignas(16) inline constexpr auto OutgoingKeepLut = []() constexpr {
    std::array<std::array<u8, 16>, PIECE_NB> lut{};
    for (int a = 0; a < PIECE_NB; ++a)
        for (int b = 0; b < 16; ++b)
            lut[a][b] = KeepPairs[a][b] ? 0xFF : 0x00;
    return lut;
}();

alignas(16) inline constexpr auto IncomingKeepLut = []() constexpr {
    std::array<std::array<u8, 16>, PIECE_NB> lut{};
    for (int victim = 0; victim < PIECE_NB; ++victim)
        for (int attacker = 0; attacker < 16; ++attacker)
            lut[victim][attacker] = KeepPairs[attacker][victim] ? 0xFF : 0x00;
    return lut;
}();

inline u64 rotl64(u64 x, int k) { return (x << k) | (x >> (64 - k)); }
inline u64 rotr64(u64 x, int k) { return (x >> k) | (x << (64 - k)); }

inline u64 ray_flip(u64 br) { return (br << 32) | (br >> 32); }

// Fills bits 0..14 of each 16-bit lane if any bit in bits 0..14 of that lane is set.
// Bit 15 of every lane must be 0.
inline u64 ray_fill16(u64 br) {
    br = (br + 0x7FFF'7FFF'7FFF'7FFFULL) & 0x8000'8000'8000'8000ULL;
    return br - (br >> 15);
}

// Lowest set bit in bits 0..8 of each 16-bit lane (bit 9 acts as borrow guard).
inline u64 find_first(u64 occ_orth) {
    const u64 o = occ_orth | DIAG1_MASK;
    return occ_orth & ~(o - LANE_ONE);
}

// Non-cannon slots reachable from the focus square given first orthogonal blockers and empty diag1.
inline u64 non_cannon_reachable(u64 first, u64 diag1_empty) {
    return first | DIAG1_MASK | (diag1_empty << 1) | (diag1_empty << 3) | rotl64(diag1_empty, 18);
}

#ifdef USE_AVX2

    #ifdef USE_AVX512ICL

using RayBytes = __m512i;

struct BoardBytes {
    __m512i lo, hi;
};

inline RayBytes load_bytes(const void* p) { return _mm512_loadu_si512(p); }

inline BoardBytes load_board(const std::array<Piece, 128>& board) {
    return {load_bytes(board.data()), load_bytes(board.data() + 64)};
}

inline RayBytes permute_board(RayBytes squares, const BoardBytes& board) {
    return _mm512_permutex2var_epi8(board.lo, squares, board.hi);
}

// All slots except the one holding `s`
inline u64 slots_without(Square s, RayBytes squares) {
    return ~_mm512_cmpeq_epi8_mask(squares, _mm512_set1_epi8(static_cast<char>(s)));
}

inline RayBytes permute_board_without(Square s, RayBytes squares, const BoardBytes& board) {
    return _mm512_maskz_permutex2var_epi8(slots_without(s, squares), board.lo, squares, board.hi);
}

inline RayBytes lookup(const void* table, RayBytes v) {
    const __m128i t = _mm_loadu_si128(static_cast<const __m128i*>(table));
    return _mm512_shuffle_epi8(_mm512_broadcast_i32x4(t), v);
}

inline u64 sign_mask(RayBytes v) { return _mm512_movepi8_mask(v); }
inline u64 test_bytes(RayBytes v, RayBytes w) { return _mm512_test_epi8_mask(v, w); }
inline u64 mask_test_bytes(u64 mask, RayBytes v, RayBytes w) {
    return _mm512_mask_test_epi8_mask(mask, v, w);
}
inline u64 non_zero(RayBytes v) { return _mm512_test_epi8_mask(v, v); }

inline u64 test_pbit(RayBytes pbit, PieceBit bit) {
    return test_bytes(pbit, _mm512_set1_epi8(static_cast<char>(bit)));
}

inline u64 mask_test_pbit(u64 mask, RayBytes pbit, PieceBit bit) {
    return _mm512_mask_test_epi8_mask(mask, pbit, _mm512_set1_epi8(static_cast<char>(bit)));
}

inline u64 is_black_mask(RayBytes pieces) {
    return _mm512_test_epi8_mask(pieces, _mm512_set1_epi8(8));
}

    #else

struct RayBytes {
    __m256i lo, hi;

    u8 operator[](int slot) const { return reinterpret_cast<const u8*>(this)[slot]; }
};

// Six 16-byte rows XOR-combined with the previous row (squares 90..95 stay NO_PIECE).
struct BoardBytes {
    __m256i rows[6];
};

inline RayBytes load_bytes(const void* p) {
    const auto* v = static_cast<const __m256i*>(p);
    return {_mm256_loadu_si256(v), _mm256_loadu_si256(v + 1)};
}

inline BoardBytes load_board(const std::array<Piece, 128>& board) {
    BoardBytes b;
    __m256i    last = _mm256_setzero_si256();
    for (int i = 0; i < 6; ++i)
    {
        const auto*   row = reinterpret_cast<const __m128i*>(board.data() + 16 * i);
        const __m256i v   = _mm256_broadcastsi128_si256(_mm_loadu_si128(row));
        b.rows[i]         = _mm256_xor_si256(v, last);
        last              = v;
    }
    return b;
}

// Telescoping row XORs: rows past a square's own row have negative indices and yield 0.
inline RayBytes permute_board(const RayBytes& squares, const BoardBytes& board) {
    const __m256i c16     = _mm256_set1_epi8(16);
    const __m256i c32     = _mm256_set1_epi8(32);
    const auto    permute = [&](__m256i sq0) {
        const __m256i sq1 = _mm256_sub_epi8(sq0, c16);
        const __m256i sq2 = _mm256_sub_epi8(sq0, c32);
        const __m256i sq3 = _mm256_sub_epi8(sq1, c32);
        const __m256i sq4 = _mm256_sub_epi8(sq2, c32);
        const __m256i sq5 = _mm256_sub_epi8(sq3, c32);
        const __m256i p01 = _mm256_xor_si256(_mm256_shuffle_epi8(board.rows[0], sq0),
                                             _mm256_shuffle_epi8(board.rows[1], sq1));
        const __m256i p23 = _mm256_xor_si256(_mm256_shuffle_epi8(board.rows[2], sq2),
                                             _mm256_shuffle_epi8(board.rows[3], sq3));
        const __m256i p45 = _mm256_xor_si256(_mm256_shuffle_epi8(board.rows[4], sq4),
                                             _mm256_shuffle_epi8(board.rows[5], sq5));
        return _mm256_xor_si256(_mm256_xor_si256(p01, p23), p45);
    };
    return {permute(squares.lo), permute(squares.hi)};
}

inline u64 sign_mask(const RayBytes& v) {
    return u32(_mm256_movemask_epi8(v.lo)) | (u64(u32(_mm256_movemask_epi8(v.hi))) << 32);
}

inline RayBytes equal(const RayBytes& v, u8 x) {
    const __m256i w = _mm256_set1_epi8(static_cast<char>(x));
    return {_mm256_cmpeq_epi8(v.lo, w), _mm256_cmpeq_epi8(v.hi, w)};
}

// All slots except the one holding `s`
inline u64 slots_without(Square s, const RayBytes& squares) {
    return ~sign_mask(equal(squares, s));
}

inline RayBytes permute_board_without(Square s, const RayBytes& squares, const BoardBytes& board) {
    const RayBytes pieces = permute_board(squares, board);
    const RayBytes gone   = equal(squares, s);
    return {_mm256_andnot_si256(gone.lo, pieces.lo), _mm256_andnot_si256(gone.hi, pieces.hi)};
}

inline RayBytes lookup(const void* table, const RayBytes& v) {
    const __m256i t =
      _mm256_broadcastsi128_si256(_mm_loadu_si128(static_cast<const __m128i*>(table)));
    return {_mm256_shuffle_epi8(t, v.lo), _mm256_shuffle_epi8(t, v.hi)};
}

inline u64 test_bytes(const RayBytes& v, const RayBytes& w) {
    return ~sign_mask(equal({_mm256_and_si256(v.lo, w.lo), _mm256_and_si256(v.hi, w.hi)}, 0));
}

inline u64 mask_test_bytes(u64 mask, const RayBytes& v, const RayBytes& w) {
    return test_bytes(v, w) & mask;
}

inline u64 non_zero(const RayBytes& v) { return ~sign_mask(equal(v, 0)); }

constexpr int shift_to_sign(PieceBit bit) {
    int n = 7;
    for (u8 b = bit; b > 1; b >>= 1)
        --n;
    return n;
}

inline u64 test_pbit(const RayBytes& pbit, PieceBit bit) {
    const int n = shift_to_sign(bit);
    if (n == 0)
        return sign_mask(pbit);
    return sign_mask({_mm256_slli_epi16(pbit.lo, n), _mm256_slli_epi16(pbit.hi, n)});
}

inline u64 mask_test_pbit(u64 mask, const RayBytes& pbit, PieceBit bit) {
    return test_pbit(pbit, bit) & mask;
}

// Piece color is bit 3 (0x08); shifting left by 4 moves it into each byte's sign bit.
inline u64 is_black_mask(const RayBytes& pieces) {
    return sign_mask({_mm256_slli_epi16(pieces.lo, 4), _mm256_slli_epi16(pieces.hi, 4)});
}

inline u64 ray_bitboard_mask(const RayBytes& squares, Bitboard bb) {
    u64 mask = 0;
    while (bb)
        mask |= ~slots_without(pop_lsb(bb), squares);
    return mask;
}

    #endif

inline RayBytes rayspace_permutation_for(Square s) { return load_bytes(Permutations[s].data()); }

inline RayBytes convert_pieces_to_pbit(const RayBytes& pieces) {
    return lookup(PieceToPieceBit.data(), pieces);
}

inline u64 outgoing_keep_mask(Piece pc, const RayBytes& pieces) {
    return sign_mask(lookup(OutgoingKeepLut[pc].data(), pieces));
}

inline u64 incoming_keep_mask(Piece pc, const RayBytes& pieces) {
    return sign_mask(lookup(IncomingKeepLut[pc].data(), pieces));
}

// Mask covering all orthogonal rays except the axis shared by `s1` and `s2`.
inline u64 orthogonal_axis_exclude(Square s1, Square s2) {
    const bool sameFile = file_of(s1) == file_of(s2);
    const bool sameRank = rank_of(s1) == rank_of(s2);
    return sameFile ? ~0x0000'7FFF'0000'7FFFULL : sameRank ? ~0x7FFF'0000'7FFF'0000ULL : ~0ULL;
}

inline u64 outgoing_threats(Piece           pc,
                            Square          s,
                            const RayBytes& pieces,
                            u64             occupied,
                            u64             first,
                            u64             second,
                            u64             diag1_empty) {
    const u64 orth1_empty = (~occupied) & ORTH1_MASK;
    const u64 base = (type_of(pc) == CANNON ? second : first) | DIAG1_MASK | (diag1_empty << 1)
                   | (orth1_empty * 0x1800ULL);
    return OutgoingThreatsMask[pc][s] & base & occupied & outgoing_keep_mask(pc, pieces);
}

inline u64 incoming_threats_raw(
  Square s, const RayBytes& pbit, u64 first, u64 second, u64 diag1_empty, u64 is_cannon) {
    const u64 non_cannon_in = test_bytes(pbit, load_bytes(IncomingThreatsMask[s].data()))
                            & non_cannon_reachable(first, diag1_empty);
    return non_cannon_in | (second & is_cannon);
}

inline u64 incoming_threats(Piece           pc,
                            Square          s,
                            const RayBytes& pieces,
                            const RayBytes& pbit,
                            u64             first,
                            u64             second,
                            u64             diag1_empty,
                            u64             is_cannon) {
    return incoming_threats_raw(s, pbit, first, second, diag1_empty, is_cannon)
         & incoming_keep_mask(pc, pieces);
}

// Extracts the single set bit in a non-zero rayspace mask whose underlying board
// square index is smallest (matching least_significant_square_bb on a Bitboard).
inline u64 pop_min_sq_bit(u64 b, Square focus) {
    if (!(b & (b - 1)))
        return b;
    const auto& perm    = Permutations[focus];
    u64         bestBit = b & -b;
    Square      bestSq  = perm[_tzcnt_u64(bestBit)];
    b &= b - 1;
    do
    {
        const u64    bit = b & -b;
        const Square sq  = perm[_tzcnt_u64(bit)];
        if (sq < bestSq)
        {
            bestSq  = sq;
            bestBit = bit;
        }
        b &= b - 1;
    } while (b);
    return bestBit;
}

#endif  // USE_AVX2

#ifdef USE_AVX512ICL

// Sentinel bit at the first out-of-board slot of each orthogonal lane.
alignas(64) inline constexpr auto OrthSentinel = []() constexpr {
    std::array<u64, SQUARE_NB> sentinels{};
    for (int focus = SQ_A0; focus <= SQ_I9; ++focus)
    {
        const Square s = static_cast<Square>(focus);
        u64          m = 0;
        for (int lane = 0; lane < 4; ++lane)
        {
            int pos = 0;
            while (pos < 9 && Permutations[s][lane * 16 + pos] != SQ_NONE)
                ++pos;
            m |= 1ULL << (lane * 16 + pos);
        }
        sentinels[s] = m;
    }
    return sentinels;
}();

// Maps the 34 orthogonal slots from (N, E, S, W) into ascending Square order (S_rev, W_rev, E, N).
alignas(64) inline constexpr std::array<u8, 64> AscOrthPerm = {
  40, 39, 38, 37, 36, 35, 34, 33, 32, 55, 54, 53, 52, 51, 50, 49, 48, 16, 17, 18, 19, 20,
  21, 22, 23, 0,  1,  2,  3,  4,  5,  6,  7,  8,  15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15};

inline __m512i flip_lanes(__m512i v) { return _mm512_shuffle_i64x2(v, v, 0b01001110); }
inline __m512i rot16_lanes(__m512i v) { return _mm512_shuffle_i64x2(v, v, 0b00111001); }

// Projects a 128-bit Bitboard into a 64-bit rayspace mask.
inline u64 ray_bitboard_mask(__m512i squares, Bitboard bb) {
    const u64     lt64 = _mm512_cmplt_epu8_mask(squares, _mm512_set1_epi8(64));
    const __m512i lo   = _mm512_set1_epi64(static_cast<long long>(static_cast<u64>(bb)));
    const __m512i hi   = _mm512_set1_epi64(static_cast<long long>(static_cast<u64>(bb >> 64)));
    return _mm512_mask_bitshuffle_epi64_mask(lt64, lo, squares)
         | _mm512_mask_bitshuffle_epi64_mask(~lt64, hi, squares);
}

// Packs selected orthogonal destinations in ascending Square order (bit 7 carries selection).
inline Move* emit_orth_moves(Move* moveList, Square from, __m512i squares, u64 mask) {
    static_assert(sizeof(Move) == 2);
    if (!mask)
        return moveList;

    const unsigned cnt    = static_cast<unsigned>(_mm_popcnt_u64(mask));
    const __m512i  tagged = _mm512_mask_add_epi8(squares, mask, squares, _mm512_set1_epi8(-128));
    const __m512i  ascTagged =
      _mm512_permutexvar_epi8(_mm512_loadu_si512(AscOrthPerm.data()), tagged);
    const u64     ascMask = _mm512_movepi8_mask(ascTagged);
    const __m512i to8     = _mm512_maskz_compress_epi8(ascMask, ascTagged);
    const __m512i to16    = _mm512_cvtepu8_epi16(_mm512_castsi512_si256(to8));
    const __m512i moves =
      _mm512_xor_si512(to16, _mm512_set1_epi16(static_cast<short>((from << 7) ^ 0x80)));

    _mm512_mask_storeu_epi16(moveList, static_cast<__mmask32>((1U << cnt) - 1U), moves);
    return moveList + cnt;
}

// Emits rook or cannon captures (at most one per ray) in ascending target order, branchlessly.
inline Move* emit_orth_captures(Move* moveList, Square from, __m512i squares, u64 mask) {
    static_assert(sizeof(Move) == 2);
    const unsigned cnt = static_cast<unsigned>(_mm_popcnt_u64(mask));
    assert(cnt <= 4);

    // Shuffle lanes from (N, E, S, W) to (S, W, E, N); bit 7 carries the selection mask.
    const __m512i tagged = _mm512_maskz_add_epi8(mask, squares, _mm512_set1_epi8(-128));
    const __m512i rays   = _mm512_shuffle_i64x2(tagged, tagged, _MM_SHUFFLE(0, 1, 3, 2));
    const __m512i to8    = _mm512_maskz_compress_epi8(_mm512_movepi8_mask(rays), rays);
    const __m128i moves  = _mm_xor_si128(_mm_cvtepu8_epi16(_mm512_castsi512_si128(to8)),
                                         _mm_set1_epi16(static_cast<short>((from << 7) ^ 0x80)));

    _mm_storel_epi64(reinterpret_cast<__m128i*>(moveList), moves);
    return moveList + cnt;
}

// Emits moves for pieces within +/-20 squares and at most 8 targets (pawns, advisors, bishops, knights, king).
inline Move* emit_near_moves(Move* moveList, Square from, Bitboard targets) {
    static_assert(sizeof(Move) == 2);
    alignas(64) static constexpr auto Numbers = [] {
        std::array<u8, 64> numbers{};
        for (int i = 0; i < 64; ++i)
            numbers[i] = u8(i);
        return numbers;
    }();

    const int      first  = from > 20 ? from - 20 : 0;
    const u64      window = static_cast<u64>(targets >> first);
    const unsigned cnt    = static_cast<unsigned>(_mm_popcnt_u64(window));
    assert(cnt <= 8 && (Bitboard(window) << first) == targets);

    const __m512i to8   = _mm512_maskz_compress_epi8(window, _mm512_load_si512(Numbers.data()));
    const __m128i moves = _mm_add_epi16(_mm_cvtepu8_epi16(_mm512_castsi512_si128(to8)),
                                        _mm_set1_epi16(static_cast<short>((from << 7) + first)));

    _mm_storeu_si128(reinterpret_cast<__m128i*>(moveList), moves);
    return moveList + cnt;
}

#endif  // USE_AVX512ICL

}  // namespace Geometry
}  // namespace Stockfish

#endif  // #ifndef GEOMETRY_H_INCLUDED
