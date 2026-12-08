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

//Definition of input features K6H4 of NNUE evaluation function

#ifndef NNUE_FEATURES_K6H4_H_INCLUDED
#define NNUE_FEATURES_K6H4_H_INCLUDED

#include <array>
#include <initializer_list>
#include <utility>

#include "../../bitboard.h"
#include "../../misc.h"
#include "../../types.h"
#include "../nnue_common.h"

namespace Stockfish {
class Position;
}

namespace Stockfish::Eval::NNUE::Features {

// Feature K6H4: Combination of own king position (6 buckets), own rook presence (2 states),
// own knight or cannon presence (2 states), and piece-square positions.
// Position mirrored such that king is always on d..e files.
class K6H4 {
   public:
    // Hash value embedded in the evaluation file
    static constexpr u32 HashValue = 0xab005cefu;

    // Number of features per plane
    static constexpr IndexType PS_NB = 689;

    // Piece-square block: own rook presence * 2 + own knight or cannon presence.
    static constexpr int NumBlocks = 4;

    struct Block {
        u8   attackBucket;
        bool mirror;

        bool operator!=(const Block& other) const {
            return attackBucket != other.attackBucket || mirror != other.mirror;
        }
    };

    // Block of each perspective
    using BlockState = std::array<Block, COLOR_NB>;

    static int        block(const Position& pos, Color perspective);
    static BlockState block_state(const Position& pos);

    // Number of features per block (six king buckets).
    static constexpr IndexType BlockDimensions = 6 * PS_NB;

    static constexpr IndexType block_offset(int block) {
        return IndexType(block) * BlockDimensions;
    }

    // Number of feature dimensions
    static constexpr IndexType Dimensions = NumBlocks * BlockDimensions;

    static constexpr Bitboard ValidBB[PIECE_NB]{
      0,                                                                                        // _
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // R
      ((Rank0BB | Rank2BB) & (FileDBB | FileFBB)) | (Rank1BB & FileEBB),                        // A
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // C
      PawnBB[WHITE],                                                                            // P
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // N
      ((Rank0BB | Rank4BB) & (FileCBB | FileGBB)) | (Rank2BB & (FileABB | FileEBB | FileIBB)),  // B
      HalfBB[WHITE] & Palace & ~FileFBB,                                                        // K
      0,                                                                                        // _
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // r
      ((Rank7BB | Rank9BB) & (FileDBB | FileFBB)) | (Rank8BB & FileEBB),                        // a
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // c
      PawnBB[BLACK],                                                                            // p
      HalfBB[WHITE] | HalfBB[BLACK],                                                            // n
      ((Rank5BB | Rank9BB) & (FileCBB | FileGBB)) | (Rank7BB & (FileABB | FileEBB | FileIBB)),  // b
      HalfBB[BLACK] & Palace,                                                                   // k
    };

    static constexpr std::array<Piece, 14> AllPieces{
      W_ROOK, W_ADVISOR, W_CANNON, W_PAWN, W_KNIGHT, W_BISHOP, W_KING,
      B_ROOK, B_ADVISOR, B_CANNON, B_PAWN, B_KNIGHT, B_BISHOP, B_KING};

    // Get king_index and mirror information
    static constexpr auto KingBuckets = []() {
#define M(s) ((1 << 3) | s)
        // Stored as (mirror << 3 | bucket)
        constexpr u8 KingBuckets[SQUARE_NB] = {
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
        MultiArray<std::pair<int, bool>, SQUARE_NB, SQUARE_NB, 2> v{};
        for (u8 ksq = SQ_A0; ksq <= SQ_I9; ++ksq)
            for (u8 oksq = SQ_A0; oksq <= SQ_I9; ++oksq)
                for (u8 midm = 0; midm <= 1; ++midm)
                {
                    u8   king_bucket_ = KingBuckets[ksq];
                    int  king_bucket  = king_bucket_ & 0x7;
                    int  oking_bucket = KingBuckets[oksq] & 0x7;
                    bool mirror =
                      (king_bucket_ >> 3)
                      || ((king_bucket & 1)
                          && ((KingBuckets[oksq] >> 3) || (bool(oking_bucket & 1) && midm)));
                    v[ksq][oksq][midm].first  = king_bucket;
                    v[ksq][oksq][midm].second = mirror;
                }
        return v;
    }();

    // Square index mapping based on condition (Mirror, Rotate)
    static constexpr auto IndexMap = []() {
        MultiArray<u8, 2, 2, SQUARE_NB> v{};
        for (u8 m = 0; m < 2; ++m)
            for (u8 r = 0; r < 2; ++r)
                for (u8 s = 0; s < SQUARE_NB; ++s)
                {
                    u8 ss      = s;
                    ss         = m ? u8(flip_file(Square(ss))) : ss;
                    ss         = r ? u8(flip_rank(Square(ss))) : ss;
                    v[m][r][s] = ss;
                }
        return v;
    }();

    /* 64 bit encoding related to mid mirror, which is divided into two parts, piece counts and squares except for king
    *
    *  Encoding representations:
    *    Middle king   : | 1 bit | -> Active when king in FILE_E
    *    Piece types   : |advisor|bishop| pawn |knight|cannon| rook |
    *    Piece counts  : | 3 bits|3 bits|4 bits|3 bits|3 bits|3 bits| -> 19 bits
    *    Guarding bit  : | 1 bit | -> Set to one to prevent overflow from piece squares part into piece counts part
    *    Padding       : | 3 bits|
    *    Piece squares : | 2 bits|3 bits|14 bits|7 bits|7 bits|7 bits| -> 40 bits
    *
    *  Piece counts for the left flank (i.e. FILE_A to FILE_D) of the board are 1, for the right flank (i.e. FILE_F to
    *  FILE_I) are -1, mirroring that of the left flank but with a negative sign, and for the center is 0.
    *
    *  The base square index on the left flank ranges from 0 to 39. After the transformations below, the right
    *  flank uses the negated encoding of its mirrored square, and the center uses 0. For black pieces, the encoding
    *  is vertically flipped. Rook, knight and cannon squares use the base index unchanged.
    *  Advisor squares use rank / 2, and bishop squares C0, C4, A2 use 0, 1, 2, preserving their order.
    *  Pawn squares use 82 * x + x * x % 41, where x is the original square encoding. With balanced
    *  counts, each flank has at most two pawns. The first term preserves the order of square sums,
    *  while the quadratic residues distinguish pairs with the same sum, since 41 is prime and x < 41.
    *
    *  Encoding for piece at the left flank of the board is positive, for example, encoding for a single piece 'rook'
    *  at square 'A3' (assuming A3 is 33) is:
    *    Middle king   : | 0|
    *    Piece counts  : | 0| 0| 0| 0| 0| 1|
    *    Guarding bits : | 0|
    *    Piece squares : | 0| 0| 0| 0| 0|33|
    *
    *  Encoding for piece at the right flank of the board is getting negated, which means a negative sign is added to
    *  the final encoding of that piece, for example, the encoding of the same piece on square 'I3' (assuming I3 is -33)
    *  is:
    *    -(Middle king   : | 0|
    *      Piece counts  : | 0| 0| 0| 0| 0| 1|
    *      Guarding bits : | 0|
    *      Piece squares : | 0| 0| 0| 0| 0|33|)
    *
    *  Encoding for piece at FILE_E of the board is all zero, for example, the encoding of some piece on square 'E3'
    *  is:
    *    Middle king   : | 0| (| 1| if the piece is king)
    *    Piece counts  : | 0| 0| 0| 0| 0| 0|
    *    Guarding bits : | 0|
    *    Piece squares : | 0| 0| 0| 0| 0| 0|
    *
    *  The overall encoding of a balanced position is (with the concept of complement numbers being used):
    *    Middle king   : | 1|
    *    Piece counts  : | 2| 2| 5| 2| 2| 2|
    *    Guarding bits : | 1|
    *    Padding       : | 0|
    *    Piece squares : | 1| 2|6327|39|39|39|
    *  These offsets cover subtraction when piece counts are balanced. The pawn offset is the sum of the
    *  two largest encoded squares, 3202 + 3125, and fits together with its positive counterpart in 14 bits.
    *
    *  Each piece placed will add its encoding to the overall representation, and removing a piece will do a subtraction.
    *
    *  Now we just need to test if the encoding of the board is smaller than balanced position to see if we need mirroring:
    *    If the piece count is imbalanced for both flanks, the result will be fully decided by the first part of the
    *    encoding, regardless of the second part and overflows.
    *    If the piece count is balanced, the first part of the encoding must be the same, and the result will be decided
    *    by the second part, and all overflows of the second part will be automatically resolved at this time.
    */
    static constexpr auto MidMirrorEncoding = [] {
        MultiArray<u64, PIECE_NB, SQUARE_NB> encodings{};
        constexpr u8                         shifts[8][2]{{0, 0},   {44, 0},  {60, 38}, {47, 7},
                                                          {53, 21}, {50, 14}, {57, 35}, {0, 0}};
        for (const auto& c : {WHITE, BLACK})
            for (u8 pt = ROOK; pt <= KING; ++pt)
                for (u8 r = RANK_0; r < RANK_NB; ++r)
                    for (u8 f = FILE_A; f < FILE_NB; ++f)
                    {
                        u64 encoding = 0;
                        if (f != FILE_E && pt != KING)
                        {
                            u8 r_                = c == WHITE ? r : RANK_9 - r;
                            u8 f_                = f < FILE_E ? f : FILE_I - f;
                            const auto& [s1, s2] = shifts[pt];
                            u64 square           = u64(File::FILE_D - f_) * 10 + u64(r_);
                            if (pt == ADVISOR)
                                square = r_ / 2;
                            else if (pt == BISHOP)
                                square = f_ == FILE_A ? 2 : r_ / 4;
                            else if (pt == PAWN)
                                square = 82 * square + square * square % 41;
                            encoding = (1ULL << s1) | (square << s2);
                            encoding = f < FILE_E ? encoding : u64(-i64(encoding));
                        }
                        else if (f != FILE_E && pt == KING)
                            encoding = 1ULL << 63;
                        u8 p             = static_cast<u8>(make_piece(c, PieceType(pt)));
                        u8 sq            = static_cast<u8>(make_square(File(f), Rank(r)));
                        encodings[p][sq] = encoding;
                    }
        return encodings;
    }();

    static constexpr u64 BalanceEncoding{0xa4a9285316e9d3a7};

    // Maximum number of simultaneously active features.
    static constexpr IndexType MaxActiveDimensions = 32;
    using IndexList                                = ValueList<u16, MaxActiveDimensions>;
    using DiffType                                 = DirtyPiece;

    // Returns whether the middle mirror is required.
    static bool requires_mid_mirror(const Position& pos, Color c);

    // Get king bucket and mirror
    static std::pair<int, bool> make_king_bucket(Color perspective, const Position& pos);

    // Get king bucket from king square alone
    static constexpr int king_bucket(Square ksq) { return KingBuckets[ksq][SQ_A0][0].first; }

    // Index of a feature within its block for a given king position and another piece
    // on some square
    static IndexType make_index(Color perspective, Square s, Piece pc, int bucket, bool mirror);

    // Get a list of indices for recently changed features
    static void append_changed_indices(Color           perspective,
                                       int             bucket,
                                       bool            mirror,
                                       const DiffType& diff,
                                       IndexList&      removed,
                                       IndexList&      added);

    // Returns whether the change stored in this DirtyPiece means
    // that a full accumulator refresh is required.
    static bool
    requires_refresh(const DiffType& diff, Color perspective, Block blockBefore, Block blockAfter);
};

}  // namespace Stockfish::Eval::NNUE::Features

#endif  // #ifndef NNUE_FEATURES_K6H4_H_INCLUDED
