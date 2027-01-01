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

#include "attacks.h"

#include "misc.h"

namespace Stockfish::Attacks {

namespace {

#ifdef USE_PEXT
alignas(64) MultiArray<u32, RANK_NB, 256, 2> FileAttacks;
alignas(64) MultiArray<u8, FILE_NB, 128, 2> RankAttacks;
#else
alignas(64) std::array<std::array<u32, 256>, RANK_NB> FileAttacks;
alignas(64) std::array<std::array<u32, 128>, FILE_NB> RankAttacks;
#endif

std::array<SliderMagic, SQUARE_NB> init_slider_magics() {

    std::array<SliderMagic, SQUARE_NB> magics{};

#ifdef USE_PEXT
    const Bitboard innerFileA = FileABB & ~(Rank0BB | Rank9BB);
    for (int r = 0; r < RANK_NB; ++r)
    {
        const Square   s      = make_square(FILE_A, Rank(r));
        const Bitboard pseudo = attacks_bb(ROOK, s);
        const int      shift  = popcount(u64(pseudo));
        for (int idx = 0; idx < 256; ++idx)
        {
            const Bitboard occ =
              (Bitboard(idx >> 7) << u8(SQ_A8)) | _pdep_u64(idx, u64(innerFileA));
            const Bitboard rookAtt   = sliding_attack<ROOK>(s, occ) & FileABB;
            const Bitboard cannonAtt = sliding_attack<CANNON>(s, occ) & FileABB;
            FileAttacks[r][idx][0]   = u32(pext(rookAtt, pseudo, shift));
            FileAttacks[r][idx][1]   = u32(pext(cannonAtt, pseudo, shift));
        }
    }

    for (int f = 0; f < FILE_NB; ++f)
    {
        const Square s    = make_square(File(f), RANK_0);
        const u64    mask = u64(Rank0BB ^ s);
        for (int occ7 = 0; occ7 < 128; ++occ7)
        {
            const Bitboard occ      = Bitboard(occ7) << 1;
            RankAttacks[f][occ7][0] = u8(_pext_u64(u64(sliding_attack<ROOK>(s, occ)), mask));
            RankAttacks[f][occ7][1] = u8(_pext_u64(u64(sliding_attack<CANNON>(s, occ)), mask));
        }
    }

    for (Square s = SQ_A0; s <= SQ_I9; ++s)
    {
        const File     f      = file_of(s);
        const Rank     r      = rank_of(s);
        const Bitboard inner  = (FileABB << f) & ~(Rank0BB | Rank9BB);
        const Bitboard pseudo = attacks_bb(ROOK, s);

        magics[s] = {inner,
                     pseudo,
                     &FileAttacks[r],
                     &RankAttacks[f],
                     u8(popcount(u64(inner))),
                     u8((int(r) * FILE_NB + 1) & 63),
                     u8(r),
                     u8(popcount(u64(pseudo)))};
    }
#else
    for (usize index = 0; index < 1024; ++index)
    {
        Bitboard onFile = 0, onRank = index % 512;
        for (int i = 0; i < RANK_NB; ++i)
            if (index >> i & 1)
                onFile |= Square(i * FILE_NB);

        for (Rank r = RANK_0; r <= RANK_9; ++r)
        {
            const Square s      = make_square(FILE_A, r);
            const u64    rook   = fold(sliding_attack<ROOK>(s, onFile) & FileABB);
            const u64    cannon = fold(sliding_attack<CANNON>(s, onFile) & FileABB);
            const u64    both   = rook | rotr(cannon, -SliderMagic::CannonOnFile);
            FileAttacks[r][fold(onFile) * SliderMagic::FileMagic >> 56] = u32(both | both >> 32);
        }
        for (File f = FILE_A; f <= FILE_I; ++f)
        {
            const Square s                    = make_square(f, RANK_0);
            const u64    rook                 = fold(sliding_attack<ROOK>(s, onRank) & Rank0BB);
            const u64    cannon               = fold(sliding_attack<CANNON>(s, onRank) & Rank0BB);
            RankAttacks[f][index >> 1 & 0x7F] = u32(rook | cannon << SliderMagic::CannonOnRank);
        }
    }

    for (Square s = SQ_A0; s <= SQ_I9; ++s)
    {
        const File f = file_of(s);
        const Rank r = rank_of(s);

        magics[s] = {file_bb(s),
                     rank_bb(s),
                     rotr(SliderMagic::FileMagic, f),
                     &FileAttacks[r],
                     &RankAttacks[f],
                     u8(-int(f) & 63),
                     u8((int(r) * FILE_NB + 1) & 63),
                     u8(-int(r) * FILE_NB & 63)};
    }
#endif

    return magics;
}

}  // namespace

extern const std::array<SliderMagic, SQUARE_NB> SliderMagics = init_slider_magics();

alignas(64) extern constexpr SquarePairBB LineBB = []() {
    SquarePairBB t{};
    for (Square s1 = SQ_A0; s1 <= SQ_I9; ++s1)
        for (Square s2 = SQ_A0; s2 <= SQ_I9; ++s2)
            if (PseudoAttacks[ROOK][s1] & s2)
                t[s1][s2] = (PseudoAttacks[ROOK][s1] & PseudoAttacks[ROOK][s2]) | s1 | s2;
    return t;
}();

alignas(64) extern constexpr SquarePairBB BetweenBB = []() {
    SquarePairBB t{};
    for (Square s1 = SQ_A0; s1 <= SQ_I9; ++s1)
        for (Square s2 = SQ_A0; s2 <= SQ_I9; ++s2)
        {
            t[s1][s2] = (LineBB[s1][s2] & ((~Bitboard(0) << u8(s1)) ^ (~Bitboard(0) << u8(s2)))
                         & ~square_bb(s1))
                      | s2;

            if (PseudoAttacks[KNIGHT][s1] & s2)
                t[s1][s2] |= lame_leaper_leg<KNIGHT_TO>(s1, s2);
        }
    return t;
}();

alignas(64) extern constexpr SquarePairBB inverse_RayPassBB = []() {
    SquarePairBB t{};
    for (Square s1 = SQ_A0; s1 <= SQ_I9; ++s1)
        for (Square s2 = SQ_A0; s2 <= SQ_I9; ++s2)
            t[s2][s1] =
              LineBB[s1][s2] & (s2 > s1 ? ~Bitboard(0) << (u8(s2) + 1) : square_bb(s2) - 1);
    return t;
}();

}  // namespace Stockfish::Attacks
