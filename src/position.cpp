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

#include "position.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <cstddef>
#include <initializer_list>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>
#include <utility>

#include "attacks.h"
#include "bitboard.h"
#include "history.h"
#include "misc.h"
#include "movegen.h"
#include "nnue/nnue_common.h"
#include "uci.h"
#include "zobrist.h"

#ifdef USE_AVX2
    #include <immintrin.h>
    #include "geometry.h"
#endif

using std::string;

namespace Stockfish {

using namespace Attacks;

namespace Zobrist {

// The least significant bit of keys is used to store the side to move.
constexpr Key side = 1ULL;

static_assert(
  [] {
      bool any = false;
      for (int pc = 0; pc < PIECE_NB; ++pc)
          for (int sq = 0; sq < SQUARE_NB; ++sq)
              any |= (psq[pc][sq] & 1ULL);
      return !any;
  }(),
  "Least significant bit of psq keys must be zero");
}

namespace {

constexpr std::string_view PieceToChar(" RACPNBK racpnbk");

static constexpr Piece Pieces[] = {W_ROOK, W_ADVISOR, W_CANNON, W_PAWN, W_KNIGHT, W_BISHOP, W_KING,
                                   B_ROOK, B_ADVISOR, B_CANNON, B_PAWN, B_KNIGHT, B_BISHOP, B_KING};

}  // namespace

// Returns an ASCII representation of the position
std::ostream& operator<<(std::ostream& os, const Position& pos) {

    os << "\n +---+---+---+---+---+---+---+---+---+\n";

    for (Rank r = RANK_9;; --r)
    {
        for (File f = FILE_A; f <= FILE_I; ++f)
            os << " | " << PieceToChar[pos.piece_on(make_square(f, r))];

        os << " | " << int(r) << "\n +---+---+---+---+---+---+---+---+---+\n";

        if (r == RANK_0)
            break;
    }

    os << "   a   b   c   d   e   f   g   h   i\n"
       << "\nFen: " << pos.fen() << "\nKey: " << std::hex << std::uppercase << std::setfill('0')
       << std::setw(16) << pos.key() << std::setfill(' ') << std::dec << "\nCheckers: ";

    for (Bitboard b = pos.checkers(); b;)
        os << UCIEngine::square(pop_lsb(b)) << " ";

    return os;
}


// Initializes the position object with the given FEN string.
// The FEN string is strictly validated; if it is invalid or inconsistent,
// a PositionSetError describing the problem is returned, otherwise std::nullopt.
std::optional<PositionSetError> Position::set(const string& fenStr) {
    /*
   A FEN string defines a particular position using only the ASCII character set.

   A FEN string contains six fields separated by a space. The fields are:

   1) Piece placement (from white's perspective). Each rank is described, starting
      with rank 9 and ending with rank 0. Within each rank, the contents of each
      square are described from file A through file I. Following the Standard
      Algebraic Notation (SAN), each piece is identified by a single letter taken
      from the standard English names. White pieces are designated using upper-case
      letters ("RACPNBK") whilst Black uses lowercase ("racpnbk"). Blank squares are
      noted using digits 1 through 9 (the number of blank squares), and "/"
      separates ranks.

   2) Active color. "w" means white moves next, "b" means black.

   3) Halfmove clock. This is the number of halfmoves since the last pawn advance
      or capture. This is used to determine if a draw can be claimed under the
      fifty-move rule.

   4) Fullmove number. The number of the full move. It starts at 1, and is
      incremented after Black's move.
*/

    unsigned char      token;
    std::istringstream ss(fenStr);
    std::memset(reinterpret_cast<char*>(this), 0, sizeof(Position));

    st = &stateInfos[stateIdx];

    midEncoding[WHITE] = midEncoding[BLACK] = Eval::NNUE::Features::K6H4::BalanceEncoding;

    ss >> std::noskipws;

    int numPieces = 0;
    int file      = FILE_A;
    int rank      = RANK_9;

    // 1. Piece placement
    for (;;)
    {
        if (!(ss >> token))
            return PositionSetError("Invalid FEN. Unexpected end of stream.");

        if (isspace(token))
            break;

        if (isdigit(token))
        {
            const int diff = token - '0';
            if (diff < 1)
                return PositionSetError("Invalid FEN. Invalid number of squares to skip.");

            file += diff;
            if (file > FILE_NB)
                return PositionSetError("Invalid FEN. Invalid file reached.");
        }
        else if (token == '/')
        {
            if (file != FILE_NB)
                return PositionSetError(
                  "Invalid FEN. Trying to end rank when not at the end of it.");

            --rank;
            file = FILE_A;

            if (rank < RANK_0)
                return PositionSetError("Invalid FEN. Invalid rank reached.");
        }
        else
        {
            if (file >= FILE_NB)
                return PositionSetError("Invalid FEN. Invalid file reached.");

            const usize idx = PieceToChar.find(token);
            if (idx == string::npos)
                return PositionSetError(std::string("Invalid FEN. Invalid piece: ")
                                        + std::string(1, token));

            if (++numPieces > 32)
                return PositionSetError("Invalid FEN. More than 32 pieces on the board.");

            const Square sq = make_square(File(file), Rank(rank));
            put_piece(Piece(idx), sq);

            ++file;
        }
    }

    if (rank != RANK_0 || file != FILE_NB)
        return PositionSetError("Invalid FEN. Board state encoding ended but cursor not at end.");

    if (count<KING>(WHITE) != 1 || count<KING>(BLACK) != 1)
        return PositionSetError("Unsupported position. Incorrect number of kings.");

    const std::string PieceTypeToStr[PIECE_TYPE_NB] = {"",     "rook",   "advisor", "cannon",
                                                       "pawn", "knight", "bishop",  "king"};
    constexpr int     MaxPieces[PIECE_TYPE_NB - 1]  = {0, 2, 2, 2, 5, 2, 2};
    for (Color c : {WHITE, BLACK})
    {
        for (PieceType pt = ROOK; pt < KING; ++pt)
            if (popcount(pieces(c, pt)) > MaxPieces[pt])
                return PositionSetError(std::string("Unsupported position. ")
                                        + (c == WHITE ? "WHITE " : "BLACK ") + "has more than "
                                        + std::to_string(MaxPieces[pt]) + " " + PieceTypeToStr[pt]
                                        + "s.");

        for (PieceType pt : {ADVISOR, PAWN, BISHOP, KING})
        {
            Bitboard valid = Eval::NNUE::Features::K6H4::ValidBB[make_piece(c, pt)];
            // NNUE mirroring feature does not allow white king on the right flank, we allow here.
            if (c == WHITE && pt == KING)
                valid = HalfBB[WHITE] & Palace;
            if (pieces(c, pt) & ~valid)
                return PositionSetError(std::string("Unsupported position. ")
                                        + (c == WHITE ? "WHITE " : "BLACK ") + PieceTypeToStr[pt]
                                        + "(s) on invalid positions.");
        }
    }

    // 2. Active color
    if (!(ss >> token))
        return PositionSetError("Invalid FEN. Unexpected end of stream.");
    if (token != 'w' && token != 'b')
        return PositionSetError(std::string("Invalid FEN. Invalid side to move: ")
                                + std::string(1, token));
    sideToMove = token == 'w' ? WHITE : BLACK;
    if (!(ss >> token) || !isspace(token) || ss.eof())
        return PositionSetError("Invalid FEN. Expected whitespace after side to move.");

    while ((ss >> token) && !isspace(token))
        ;

    while ((ss >> token) && !isspace(token))
        ;

    // 3-4. Halfmove clock and fullmove number
    ss >> std::skipws >> st->rule60 >> gamePly;

    if (st->rule60 < 0 || st->rule60 > 119)
        return PositionSetError("Unsupported position. Rule60 counter out of range.");

    if (gamePly < 0 || gamePly > 100000)
        return PositionSetError("Unsupported position. Game ply out of range.");

    // Convert from fullmove starting from 1 to gamePly starting from 0,
    // handle also common incorrect FEN with fullmove = 0.
    gamePly = std::max(2 * (gamePly - 1), 0) + (sideToMove == BLACK);

    set_state();

    if (checkers_to(sideToMove, king_square(~sideToMove)))
        return PositionSetError("Unsupported position. King can be captured.");

    assert(pos_is_ok());

    return std::nullopt;
}


// Computes blockers, pinners and where stm can give check. Called on demand
// by ensure_check_info().
void Position::compute_check_info() const {

    update_blockers<WHITE>();
    update_blockers<BLACK>();

    Square ksq = king_square(~sideToMove);

    const auto [rookAtt, cannonAtt] = SliderMagics[ksq].attack_bb_both(ksq, pieces());

    st->checkSquares[PAWN]   = attacks_bb(PAWN_TO, ksq, sideToMove);
    st->checkSquares[KNIGHT] = attacks_bb(KNIGHT_TO, ksq, pieces());
    st->checkSquares[CANNON] = cannonAtt;
    st->checkSquares[ROOK]   = rookAtt;
    st->checkSquares[KING] = st->checkSquares[ADVISOR] = st->checkSquares[BISHOP] = 0;

    Bitboard hollowCannons = st->checkSquares[ROOK] & pieces(sideToMove, CANNON);
    if (hollowCannons)
    {
        Bitboard hollowCannonDiscover = Bitboard(0);
        while (hollowCannons)
            hollowCannonDiscover |= between_bb(pop_lsb(hollowCannons), ksq);
        for (PieceType pt = ROOK; pt < KING; ++pt)
            st->checkSquares[pt] |= hollowCannonDiscover;
    }
}


// Computes the squares threatened by ~stm. Called on demand by threats_by().
void Position::compute_threats() const {

    const Bitboard occ  = pieces() ^ pieces(sideToMove, KING);
    const Color    them = ~sideToMove;

    const Bitboard pawns    = xattacks_by(PAWN, them, occ);
    const Bitboard bishops  = xattacks_by(BISHOP, them, occ);
    const Bitboard advisors = xattacks_by(ADVISOR, them, occ);
    const Bitboard knights  = xattacks_by(KNIGHT, them, occ);
    const Bitboard cannons  = xattacks_by(CANNON, them, occ);
    const Bitboard rooks    = xattacks_by(ROOK, them, occ);
    const Bitboard king     = xattacks_by(KING, them, occ);

    st->threats[PAWN]       = pawns;
    st->threats[BISHOP]     = bishops;
    st->threats[ADVISOR]    = advisors;
    st->threats[KNIGHT]     = knights;
    st->threats[CANNON]     = cannons;
    st->threats[ROOK]       = rooks;
    st->threats[KING]       = king;
    st->threats[ALL_PIECES] = pawns | bishops | advisors | knights | cannons | rooks | king;
}


// Computes the hash keys of the position, and other
// data that once computed is updated incrementally as moves are made.
// The function is only used when a new position is set up
void Position::set_state() const {

    st->key               = sideToMove;
    st->minorPieceKey     = 0ULL;
    st->nonPawnKey[WHITE] = st->nonPawnKey[BLACK] = 0ULL;
    st->pawnKey                                   = 0ULL;
    st->majorMaterial[WHITE] = st->majorMaterial[BLACK] = VALUE_ZERO;
    st->checkersBB = checkers_to(~sideToMove, king_square(sideToMove));
    st->move       = Move::none();
    st->repetition = 0;

    clear_extra_bitboards();

    for (Bitboard b = pieces(); b;)
    {
        Square    s  = pop_lsb(b);
        Piece     pc = piece_on(s);
        PieceType pt = type_of(pc);
        st->key ^= Zobrist::psq[pc][s];

        if (pt == PAWN)
            st->pawnKey ^= Zobrist::psq[pc][s];

        else
        {
            st->nonPawnKey[color_of(pc)] ^= Zobrist::psq[pc][s];

            if (pt != KING && (pt & 1))
            {
                st->majorMaterial[color_of(pc)] += PieceValue[pc];
                if (pt != ROOK)
                    st->minorPieceKey ^= Zobrist::psq[pc][s];
            }
        }
    }
}


// Returns a FEN representation of the position.
string Position::fen() const {

    int                emptyCnt;
    std::ostringstream ss;

    for (Rank r = RANK_9;; --r)
    {
        for (File f = FILE_A; f <= FILE_I; ++f)
        {
            for (emptyCnt = 0; f <= FILE_I && empty(make_square(f, r)); ++f)
                ++emptyCnt;

            if (emptyCnt)
                ss << emptyCnt;

            if (f <= FILE_I)
                ss << PieceToChar[piece_on(make_square(f, r))];
        }

        if (r == RANK_0)
            break;
        ss << '/';
    }

    ss << (sideToMove == WHITE ? " w " : " b ");

    ss << '-';

    ss << " - " << st->rule60 << " " << 1 + (gamePly - (sideToMove == BLACK)) / 2;

    return ss.str();
}


// Calculates st->blockersForKing[c] and st->pinners[~c],
// which store respectively the pieces preventing king of color c from being in check
// and the slider pieces of color ~c pinning pieces of color c to the king.
template<Color c>
void Position::update_blockers() const {

    const Square   ksq       = king_square(c);
    const Bitboard rookLines = attacks_bb(ROOK, ksq);
    const Bitboard themBB    = pieces(~c);
    const Bitboard usBB      = pieces(c);
    const Bitboard allPieces = pieces();

    Bitboard blockers = 0;
    Bitboard pinners  = 0;

    // Non-cannon snipers (rooks, enemy king, knights)
    Bitboard nonCannonSnipers =
      ((rookLines & pieces(ROOK, KING)) | (attacks_bb(KNIGHT, ksq) & pieces(KNIGHT))) & themBB;
    const Bitboard occupancy = allPieces ^ nonCannonSnipers;

    while (nonCannonSnipers)
    {
        const Square   sniperSq = pop_lsb(nonCannonSnipers);
        const Bitboard b        = between_bb(ksq, sniperSq) & occupancy;

        if (b && !more_than_one(b))
        {
            blockers |= b;
            if (b & usBB)
                pinners |= sniperSq;
        }
    }

    // Cannon snipers require two pieces strictly between ksq and sniperSq
    Bitboard cannonSnipers = rookLines & pieces(CANNON) & themBB;
    while (cannonSnipers)
    {
        const Square   sniperSq = pop_lsb(cannonSnipers);
        const Bitboard b        = (between_bb(ksq, sniperSq) ^ sniperSq) & allPieces;

        if (popcount(b) == 2)
        {
            blockers |= b;
            if (b & usBB)
                pinners |= sniperSq;
        }
    }

    st->blockersForKing[c] = blockers;
    st->pinners[~c]        = pinners;
}


// Computes a bitboard of all pieces which attack a given square.
// Slider attacks use the occupied bitboard to indicate occupancy.
Bitboard Position::attackers_to(Square s, Bitboard occupied) const {

    const auto [rookAtt, cannonAtt] = SliderMagics[s].attack_bb_both(s, occupied);
    return (attacks_bb(PAWN_TO, s, WHITE) & pieces(WHITE, PAWN))
         | (attacks_bb(PAWN_TO, s, BLACK) & pieces(BLACK, PAWN))
         | (attacks_bb(KNIGHT_TO, s, occupied) & pieces(KNIGHT)) | (rookAtt & pieces(ROOK))
         | (cannonAtt & pieces(CANNON)) | (attacks_bb(BISHOP, s, occupied) & pieces(BISHOP))
         | (attacks_bb(ADVISOR, s) & pieces(ADVISOR)) | (attacks_bb(KING, s) & pieces(KING));
}


// Computes a bitboard of all pieces of a given color
// which gives check to a given square. Slider attacks use the occupied bitboard
// to indicate occupancy.
Bitboard Position::checkers_to(Color c, Square s, Bitboard occupied) const {

    const auto [rookAtt, cannonAtt] = SliderMagics[s].attack_bb_both(s, occupied);
    return ((attacks_bb(PAWN_TO, s, c) & pieces(PAWN))
            | (attacks_bb(KNIGHT_TO, s, occupied) & pieces(KNIGHT)) | (rookAtt & pieces(KING, ROOK))
            | (cannonAtt & pieces(CANNON)))
         & pieces(c);
}


// Takes a random move and tests whether the move is legal. It is used to validate moves
// from TT that can be corrupted due to SMP concurrent access or hash position key aliasing.
bool Position::legal(Move m) const {

    if (!m.is_ok() || !is_ok(m.from_sq()) || !is_ok(m.to_sq()))
        return false;

    Color  us   = sideToMove;
    Square from = m.from_sq();
    Square to   = m.to_sq();
    Piece  pc   = moved_piece(m);

    // If the 'from' square is not occupied by a piece belonging to the side to
    // move, the move is obviously not legal.
    if (pc == NO_PIECE || color_of(pc) != us)
        return false;

    // The destination square cannot be occupied by a friendly piece
    if (pieces(us) & to)
        return false;

    // Handle the special cases
    if (type_of(pc) == PAWN)
    {
        if (!(attacks_bb(PAWN, from, us) & to))
            return false;
    }
    else if (type_of(pc) == CANNON && !capture(m))
    {
        if (!(attacks_bb(ROOK, from, pieces()) & to))
            return false;
    }
    else if (!(attacks_bb(type_of(pc), from, pieces()) & to))
        return false;

    ensure_check_info();

    Bitboard occupied = (pieces() ^ from) | to;

    // If the moving piece is a king, check whether the destination square is
    // attacked by the opponent.
    if (type_of(piece_on(from)) == KING)
        return !(to & threats_by(ALL_PIECES));

    // Moving an unpinned piece cannot expose an attack.
    if (!checkers() && !(blockers_for_king(us) & from))
    {
        // Only a quiet move onto a king ray can create a new cannon screen.
        if (capture(m) || !(attacks_bb(ROOK, king_square(us)) & to))
            return true;

        return !(attacks_bb(CANNON, king_square(us), occupied) & pieces(~us, CANNON));
    }

    // A non-king move is legal if the king is not under attack after the move.
    return !(checkers_to(~us, king_square(us), occupied) & ~square_bb(to));
}


// The rare cases of gives_check(): moves of a piece that blocks a line to the enemy king,
// or a cannon on the same file or rank as the enemy king
bool Position::gives_special_check(Move m) const {

    Square from = m.from_sq();
    Square to   = m.to_sq();
    Square ksq  = king_square(~sideToMove);

    PieceType pt = type_of(moved_piece(m));

    // Direct check (a cannon aligned with the enemy king needs a screen via capture)
    if (pt == CANNON && (check_squares(ROOK) & from) && aligned(from, to, ksq))
    {
        if (capture(m) && (ray_pass_bb(ksq, from) & to))
            return true;
    }
    else if (check_squares(pt) & to)
        return true;

    // Discovered check
    return (blockers_for_king(~sideToMove) & from) && (!aligned(from, to, ksq) || capture(m));
}


// Makes a move, and saves all information necessary
// to a StateInfo object. The move is assumed to be legal. Pseudo-legal
// moves should be filtered out before this function is called.
// If a pointer to the shared histories is passed, their entries for the
// new position will be prefetched.
void Position::do_move(Move m, bool givesCheck, Dirties& dirties, const SharedHistories* history) {

    using namespace Eval::NNUE;

    assert(m.is_ok());

    StateInfo* previousSt = st;
    stateIdx              = (stateIdx + 1) & (MAX_HIST - 1);
    st                    = &stateInfos[stateIdx];

    // Copy some fields of the old state to our new StateInfo object except the
    // ones which are going to be recalculated from scratch anyway
    std::memcpy(st, previousSt, offsetof(StateInfo, key));
    st->move = m;

    Key k = previousSt->key ^ Zobrist::side;

    // Increment ply counters. Clamp to 10 checks for each side in rule 60
    // In particular, rule60 will be reset to zero later on in case of a capture.
    ++gamePly;
    if (!givesCheck || ++st->check10[sideToMove] <= 10)
    {
        if (st->check10[~sideToMove] > 10 && previousSt->checkersBB)
            ++st->check10[~sideToMove];
        else
            ++st->rule60;
    }
    // States further back may have been overwritten by a deeper search
    st->repWindow = std::min(st->repWindow + 1, MAX_HIST - MAX_PLY - 10 - 1);

    auto& dts = dirties.dirtyThreats;
    auto& dp  = dirties.dirtyPiece;

    Color  us       = sideToMove;
    Color  them     = ~us;
    Square from     = m.from_sq();
    Square to       = m.to_sq();
    Piece  pc       = piece_on(from);
    Piece  captured = piece_on(to);

    dp.pc   = pc;
    dp.from = from;
    dp.to   = to;

    assert(color_of(pc) == us);
    assert(captured == NO_PIECE || color_of(captured) == them);
    assert(type_of(captured) != KING);

    if (captured)
    {
        Square capsq = to;

        // If the captured piece is a pawn, update pawn hash key, otherwise
        // update major material.
        if (type_of(captured) == PAWN)
            st->pawnKey ^= Zobrist::psq[captured][capsq];

        else
        {
            st->nonPawnKey[them] ^= Zobrist::psq[captured][capsq];

            if (type_of(captured) & 1)
            {
                st->majorMaterial[them] -= PieceValue[captured];
                if (type_of(captured) != ROOK)
                    st->minorPieceKey ^= Zobrist::psq[captured][capsq];
            }
        }

        dp.remove_pc = captured;
        dp.remove_sq = capsq;

        // Update hash key
        k ^= Zobrist::psq[captured][capsq];

        // Reset rule 60 counter
        st->check10[WHITE] = st->check10[BLACK] = st->rule60 = st->repWindow = 0;
    }
    else
        dp.remove_sq = SQ_NONE;

    // Update hash key
    k ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
    // Update the key with the final value
    st->key = dirties.key = k;

    // If the moving piece is a pawn, update pawn hash key.
    if (type_of(pc) == PAWN)
        st->pawnKey ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
    else
    {
        st->nonPawnKey[us] ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];

        if (type_of(pc) == KNIGHT || type_of(pc) == CANNON)
            st->minorPieceKey ^= Zobrist::psq[pc][from] ^ Zobrist::psq[pc][to];
    }

    // Switch side before prefetching to get correct history entries
    sideToMove = ~sideToMove;

    if (history)
    {
        prefetch(&history->pawn_entry(*this)[pc][to]);
        prefetch(&history->pawn_correction_entry(*this));
        prefetch(&history->minor_piece_correction_entry(*this));
        prefetch(&history->nonpawn_correction_entry<WHITE>(*this));
        prefetch(&history->nonpawn_correction_entry<BLACK>(*this));
    }

    if (captured)
        capture_piece(from, to, &dts);
    else
        move_piece(from, to, &dts);

    // Set capture piece
    st->capturedPiece = captured;

    // Calculate checkers bitboard (if move gives check)
    st->checkersBB = givesCheck ? checkers_to(us, king_square(them)) : Bitboard(0);
    assert(givesCheck == bool(checkers_to(us, king_square(them))));

    clear_extra_bitboards();

    // Calculate the repetition info. It is the ply distance from the previous
    // occurrence of the same position, negative in the 3-fold case, or zero
    // if the position was not repeated.
    st->repetition = 0;
    for (int i = 4; i <= st->repWindow; i += 2)
    {
        StateInfo* stp = &stateInfos[(stateIdx - i) & (MAX_HIST - 1)];
        if (stp->key == st->key && same_placement(i))
        {
            st->repetition = stp->repetition ? -i : i;
            break;
        }
    }

    assert(pos_is_ok());

    assert(dp.pc != NO_PIECE);
    assert(!bool(captured) ^ (dp.remove_sq != SQ_NONE));
    assert(dp.from != SQ_NONE && dp.to != SQ_NONE);
}


// Unmakes a move. When it returns, the position should
// be restored to exactly the same state as before the move was made.
void Position::undo_move(Move m) {

    assert(m.is_ok());

    sideToMove = ~sideToMove;

    Square from = m.from_sq();
    Square to   = m.to_sq();

    assert(empty(from));
    assert(type_of(st->capturedPiece) != KING);

    move_piece(to, from);  // Put the piece back at the source square

    if (st->capturedPiece)
    {
        Square capsq = to;

        put_piece(st->capturedPiece, capsq);  // Restore the captured piece
    }

    // Finally point our state pointer back to the previous state
    stateIdx = (stateIdx - 1) & (MAX_HIST - 1);
    st       = &stateInfos[stateIdx];
    --gamePly;

    assert(pos_is_ok());
}

#ifdef USE_AVX2

namespace {

using Geometry::RayBytes;

    #ifdef USE_AVX512ICL

template<bool PutPiece, bool Incoming>
sf_always_inline void write_multiple_dirties(
  __m512i squares, __m512i pieces, u64 br, Piece pc, Square s, DirtyThreats* dts) {
    static_assert(sizeof(DirtyThreat) == 4);
    static_assert(DirtyThreat::PcSqOffset == 0);

    const int dt_count = int(_mm_popcnt_u64(br));

    const DirtyThreat dt_template = Incoming ? DirtyThreat{NO_PIECE, pc, Square(0), s, PutPiece}
                                             : DirtyThreat{pc, NO_PIECE, s, Square(0), PutPiece};

    auto* write = dts->list.make_space(dt_count);

    const __m128i comp_sq = _mm512_castsi512_si128(_mm512_maskz_compress_epi8(br, squares));
    const __m128i comp_pc = _mm512_castsi512_si128(_mm512_maskz_compress_epi8(br, pieces));

    if constexpr (Incoming)
    {
        assert(dt_count <= 16);
        assert(dts->list.size() - dt_count + 16 <= DirtyThreatCapacity);
        const __m512i template_v     = _mm512_set1_epi32(static_cast<int>(dt_template.raw()));
        const __m512i threat_squares = _mm512_cvtepu8_epi32(comp_sq);
        const __m512i threat_pieces =
          _mm512_slli_epi32(_mm512_cvtepu8_epi32(comp_pc), DirtyThreat::PcOffset);
        const __m512i dirties =
          _mm512_ternarylogic_epi32(template_v, threat_squares, threat_pieces, 254 /* A | B | C */);
        _mm512_storeu_si512(write, dirties);
    }
    else
    {
        assert(dt_count <= 8);
        assert(dts->list.size() - dt_count + 8 <= DirtyThreatCapacity);
        const __m256i template_v = _mm256_set1_epi32(static_cast<int>(dt_template.raw()));
        const __m256i threat_squares =
          _mm256_slli_epi32(_mm256_cvtepu8_epi32(comp_sq), DirtyThreat::ThreatenedSqOffset);
        const __m256i threat_pieces =
          _mm256_slli_epi32(_mm256_cvtepu8_epi32(comp_pc), DirtyThreat::ThreatenedPcOffset);
        const __m256i dirties =
          _mm256_ternarylogic_epi32(template_v, threat_squares, threat_pieces, 254 /* A | B | C */);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(write), dirties);
    }
}

// Threats of marked pieces against those in the opposite lane (Opposite=true)
// or in the next lane (Opposite=false).
template<bool Add, bool Opposite = true>
sf_always_inline void write_pair_dirties(
  Square, __m512i squares, __m512i pieces, u64 sliders, u64 victims, DirtyThreats* dts) {
    static_assert(sizeof(DirtyThreat) == 4);
    static_assert(DirtyThreat::PcSqOffset == 0);

    const int dt_count = int(_mm_popcnt_u64(sliders));
    assert(dt_count == int(_mm_popcnt_u64(victims)) && dt_count <= 8);

    const auto compress = [](u64 m, __m512i v) {
        return _mm256_cvtepu8_epi32(_mm512_castsi512_si128(_mm512_maskz_compress_epi8(m, v)));
    };

    const auto rotate = [](__m512i v) {
        return Opposite ? Geometry::flip_lanes(v) : Geometry::rot16_lanes(v);
    };

    auto* write = dts->list.make_space(dt_count);
    assert(dts->list.size() - dt_count + 8 <= DirtyThreatCapacity);

    const __m256i p1  = _mm256_slli_epi32(compress(sliders, pieces), DirtyThreat::PcOffset);
    const __m256i sq1 = compress(sliders, squares);
    const __m256i p2 =
      _mm256_slli_epi32(compress(victims, rotate(pieces)), DirtyThreat::ThreatenedPcOffset);
    const __m256i sq2 =
      _mm256_slli_epi32(compress(victims, rotate(squares)), DirtyThreat::ThreatenedSqOffset);

    const __m256i t1 = _mm256_ternarylogic_epi32(p1, sq1, p2, 254);
    __m256i       dirties;
    if constexpr (Add)
        dirties = _mm256_ternarylogic_epi32(
          t1, sq2, _mm256_set1_epi32(static_cast<int>(1u << DirtyThreat::AddOffset)), 254);
    else
        dirties = _mm256_or_si256(t1, sq2);
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(write), dirties);
}

    #else

template<bool PutPiece, bool Incoming>
sf_always_inline void write_multiple_dirties(
  const RayBytes&, const RayBytes& pieces, u64 br, Piece pc, Square s, DirtyThreats* dts) {
    const int dt_count = int(_mm_popcnt_u64(br));
    auto*     write    = dts->list.make_space(dt_count);
    assert(dts->list.size() - dt_count + 2 <= DirtyThreatCapacity);

    const auto& perm = Geometry::Permutations[s];

    const auto write_at = [&](int i) {
        const int    slot    = int(_tzcnt_u64(br)) & 63;
        const Piece  otherPc = Piece(pieces[slot]);
        const Square otherSq = perm[slot];
        write[i]             = Incoming ? DirtyThreat{otherPc, pc, otherSq, s, PutPiece}
                                        : DirtyThreat{pc, otherPc, s, otherSq, PutPiece};
    };

    // Unroll the first two writes branchlessly (most pieces have 0..2 threats);
    // unused scratch slots past `write + dt_count` stay within list capacity.
    write_at(0);
    br &= br - 1;
    write_at(1);
    br &= br - 1;
    for (int i = 2; br; br &= br - 1, ++i)
        write_at(i);
}

template<bool Add, bool Opposite = true>
sf_always_inline void write_pair_dirties(
  Square s, const RayBytes&, const RayBytes& pieces, u64 sliders, u64 victims, DirtyThreats* dts) {
    const auto& perm = Geometry::Permutations[s];
    for (; sliders; sliders &= sliders - 1, victims &= victims - 1)
    {
        const int slider = int(_tzcnt_u64(sliders));
        const int victim = (int(_tzcnt_u64(victims)) + (Opposite ? 32 : 16)) & 63;
        dts->list.push_back(
          {Piece(pieces[slider]), Piece(pieces[victim]), perm[slider], perm[victim], Add});
    }
}

    #endif

template<bool PutPiece>
sf_always_inline void write_discoveries(Square          s,
                                        const RayBytes& squares,
                                        const RayBytes& pieces,
                                        const RayBytes& pbit,
                                        u64             occupied,
                                        u64             first_disc,
                                        u64             second_disc,
                                        u64             is_cannon,
                                        DirtyThreats*   dts) {
    using namespace Geometry;

    const u64 is_rook   = test_pbit(pbit, PBIT_ROOK);
    const u64 is_bishop = test_pbit(pbit, PBIT_BISHOP);
    const u64 is_knight = test_pbit(pbit, PBIT_KNIGHT);

    const u64 opp_first  = ray_flip(first_disc);
    const u64 opp_second = ray_flip(second_disc);

    const u64 opp_first_fill  = ray_fill16(opp_first);
    const u64 opp_second_fill = ray_fill16(opp_second);

    const u64 rook_s    = first_disc & is_rook;
    const u64 cannon1_s = first_disc & is_cannon;
    const u64 cannon2_s = second_disc & is_cannon;

    const u64 diag1_occ = occupied & DIAG1_MASK;
    const u64 opp_diag1 = ray_flip(diag1_occ);

    // Discovered threats are rare per focus square, so guard each writer with a branch.

    // Rook (first -> opp first), cannon (first -> opp second), and bishop (diag1 -> opp diag1)
    // share sign !PutPiece and have strictly ordered lane bits (bits 0..8 below bit 9).
    // Opposite diag1 squares are on the same half iff `s` is not on the river (ranks 4..5).
    const u64 bishop_disc = (s < SQ_A4 || s > SQ_I5) ? (diag1_occ & is_bishop & opp_diag1) : 0;
    if (const u64 fused_sliders =
          (rook_s & opp_first_fill) | (cannon1_s & opp_second_fill) | bishop_disc)
        write_pair_dirties<!PutPiece>(s, squares, pieces, fused_sliders,
                                      (opp_first & ray_fill16(rook_s))
                                        | (opp_second & ray_fill16(cannon1_s)) | bishop_disc,
                                      dts);

    // Cannon at first jumping over `s` -> opposite first
    if (const u64 c1_sliders = cannon1_s & opp_first_fill)
        write_pair_dirties<PutPiece>(s, squares, pieces, c1_sliders,
                                     opp_first & ray_fill16(cannon1_s), dts);

    // Cannon at second jumping over first -> opposite first
    if (const u64 c2_sliders = cannon2_s & opp_first_fill)
        write_pair_dirties<!PutPiece>(s, squares, pieces, c2_sliders,
                                      opp_first & ray_fill16(c2_sliders), dts);

    // Knight at orth1 (lane d bit 0) jumping over `s` to diag1 in lanes (d + 1) % 4 and (d + 2) % 4
    const u64 knight_s = ORTH1_MASK & is_knight;
    if (const u64 kA_s = knight_s & (rotr64(diag1_occ, 16) >> 9))
        write_pair_dirties<!PutPiece, false>(s, squares, pieces, kA_s, kA_s << 9, dts);
    if (const u64 kB_s = knight_s & (opp_diag1 >> 9))
        write_pair_dirties<!PutPiece>(s, squares, pieces, kB_s, kB_s << 9, dts);
}

template<bool PutPiece, bool ExcludeAxis = false>
sf_always_inline void update_focus_threats(Piece                   pc,
                                           Square                  s,
                                           const RayBytes&         squares,
                                           const RayBytes&         pieces,
                                           DirtyThreats*           dts,
                                           [[maybe_unused]] Square excludeSq = SQ_NONE) {
    using namespace Geometry;

    const u64      occupied    = non_zero(pieces);
    const RayBytes pbit        = convert_pieces_to_pbit(pieces);
    const u64      occ_orth    = occupied & ORTH_MASK;
    const u64      first       = find_first(occ_orth);
    const u64      second      = find_first(occ_orth ^ first);
    const u64      diag1_empty = (~occupied) & DIAG1_MASK;
    const u64      is_cannon   = test_pbit(pbit, PBIT_CANNON);

    const u64 outgoing = outgoing_threats(pc, s, pieces, occupied, first, second, diag1_empty);
    const u64 incoming =
      incoming_threats(pc, s, pieces, pbit, first, second, diag1_empty, is_cannon);

    write_multiple_dirties<PutPiece, false>(squares, pieces, outgoing, pc, s, dts);
    write_multiple_dirties<PutPiece, true>(squares, pieces, incoming, pc, s, dts);

    if constexpr (ExcludeAxis)
    {
        const u64 axis = orthogonal_axis_exclude(s, excludeSq);
        write_discoveries<PutPiece>(s, squares, pieces, pbit, occupied, first & axis, second & axis,
                                    is_cannon, dts);
    }
    else
        write_discoveries<PutPiece>(s, squares, pieces, pbit, occupied, first, second, is_cannon,
                                    dts);
}

}  // namespace

    #ifdef USE_AVX512ICL
Bitboard Position::add_threats(Bitboard attackers, DirtyThreats& dts) const {
    using namespace Geometry;

    const BoardBytes before = load_board(board);

    while (attackers && dts.list.size() + 8 <= DirtyThreatCapacity)
    {
        const Square  s           = pop_lsb(attackers);
        const Piece   pc          = piece_on(s);
        const __m512i squares     = rayspace_permutation_for(s);
        const __m512i pieces      = permute_board(squares, before);
        const u64     occupied    = non_zero(pieces);
        const u64     occ_orth    = occupied & ORTH_MASK;
        const u64     first       = find_first(occ_orth);
        const u64     second      = find_first(occ_orth ^ first);
        const u64     diag1_empty = (~occupied) & DIAG1_MASK;

        const u64 outgoing = outgoing_threats(pc, s, pieces, occupied, first, second, diag1_empty);
        write_multiple_dirties<true, false>(squares, pieces, outgoing, pc, s, &dts);
    }
    return attackers;
}
    #endif

void update_piece_threats_on_move(
  std::array<Piece, 128>& board, Piece pc, Square from, Square to, DirtyThreats* const dts) {
    using namespace Geometry;

    const BoardBytes before = load_board(board);

    board[from] = NO_PIECE;
    board[to]   = pc;

    const RayBytes src_squares = rayspace_permutation_for(from);
    const RayBytes dst_squares = rayspace_permutation_for(to);
    const RayBytes src_pieces  = permute_board(src_squares, before);
    const RayBytes dst_pieces  = permute_board_without(from, dst_squares, before);

    update_focus_threats<false, true>(pc, from, src_squares, src_pieces, dts, to);
    update_focus_threats<true, true>(pc, to, dst_squares, dst_pieces, dts, from);
}

void update_piece_threats_on_capture(std::array<Piece, 128>& board,
                                     Piece                   pc,
                                     Piece                   captured,
                                     Square                  from,
                                     Square                  to,
                                     DirtyThreats* const     dts) {
    using namespace Geometry;

    const BoardBytes before = load_board(board);

    board[from] = NO_PIECE;
    board[to]   = pc;

    const RayBytes src_squares = rayspace_permutation_for(from);
    const RayBytes src_pieces  = permute_board(src_squares, before);
    const RayBytes squares     = rayspace_permutation_for(to);
    const RayBytes pieces      = permute_board_without(from, squares, before);

    update_focus_threats<false>(pc, from, src_squares, src_pieces, dts);

    const u64      occupied    = non_zero(pieces);
    const RayBytes pbit        = convert_pieces_to_pbit(pieces);
    const u64      occ_orth    = occupied & ORTH_MASK;
    const u64      first       = find_first(occ_orth);
    const u64      second      = find_first(occ_orth ^ first);
    const u64      diag1_empty = (~occupied) & DIAG1_MASK;
    const u64      is_cannon   = test_pbit(pbit, PBIT_CANNON);

    const u64 raw_incoming = incoming_threats_raw(to, pbit, first, second, diag1_empty, is_cannon);
    const u64 old_outgoing =
      outgoing_threats(captured, to, pieces, occupied, first, second, diag1_empty);
    const u64 old_incoming = raw_incoming & incoming_keep_mask(captured, pieces);
    const u64 new_outgoing = outgoing_threats(pc, to, pieces, occupied, first, second, diag1_empty);
    const u64 new_incoming = raw_incoming & incoming_keep_mask(pc, pieces);

    write_multiple_dirties<false, false>(squares, pieces, old_outgoing, captured, to, dts);
    write_multiple_dirties<false, true>(squares, pieces, old_incoming, captured, to, dts);
    write_multiple_dirties<true, false>(squares, pieces, new_outgoing, pc, to, dts);
    write_multiple_dirties<true, true>(squares, pieces, new_incoming, pc, to, dts);
}

#else

inline void add_dirty_threat(DirtyThreats* const dts,
                             bool                putPiece,
                             Piece               pc,
                             Piece               threatened,
                             Square              s,
                             Square              threatenedSq) {
    dts->list.push_back({pc, threatened, s, threatenedSq, putPiece});
}


// Discovered threats along the line of a quiet move cancel out and are skipped.
template<bool PutPiece, bool ComputeRay>
void Position::update_piece_threats(Piece                     pc,
                                    Square                    s,
                                    DirtyThreats* const       dts,
                                    [[maybe_unused]] Bitboard line) const {
    const Bitboard occupied = pieces();

    const auto [rAttacks, cAttacks] = SliderMagics[s].attack_bb_both(s, occupied);

    // Outgoing threats
    const PieceType pt         = type_of(pc);
    Bitboard        threatened = (pt == PAWN     ? attacks_bb(PAWN, s, color_of(pc))
                                  : pt == ROOK   ? rAttacks
                                  : pt == CANNON ? cAttacks
                                                 : attacks_bb(pt, s, occupied))
                               & occupied;

    while (threatened)
    {
        Square threatenedSq = pop_lsb(threatened);
        Piece  threatenedPc = piece_on(threatenedSq);
        assert(threatenedSq != s);
        assert(threatenedPc != NO_PIECE);

        add_dirty_threat(dts, PutPiece, pc, threatenedPc, s, threatenedSq);
    }

    // Incoming threats
    Bitboard incomingThreats = (attacks_bb(PAWN_TO, s, WHITE) & pieces(WHITE, PAWN))
                             | (attacks_bb(PAWN_TO, s, BLACK) & pieces(BLACK, PAWN))
                             | (attacks_bb(KNIGHT_TO, s, occupied) & pieces(KNIGHT))
                             | (attacks_bb(BISHOP, s, occupied) & pieces(BISHOP))
                             | (attacks_bb(ADVISOR, s) & pieces(ADVISOR))
                             | (attacks_bb(KING, s) & pieces(KING));

    // Discovered threats
    if constexpr (ComputeRay)
    {
        const auto discover = [&](bool add, Piece slider, Square sliderSq, Bitboard attacks) {
            const Bitboard discovered = ray_pass_bb(sliderSq, s) & attacks & occupied & ~line;

            assert(!more_than_one(discovered));
            if (discovered)
            {
                const Square threatenedSq = lsb(discovered);
                const Piece  threatenedPc = piece_on(threatenedSq);
                add_dirty_threat(dts, add, slider, threatenedPc, sliderSq, threatenedSq);
            }
        };

        // Rooks and cannons (jumping over the first piece before 's') threat pieces on the other side
        Bitboard sliders = (rAttacks & pieces(ROOK)) | (cAttacks & pieces(CANNON));
        while (sliders)
        {
            Square sliderSq = pop_lsb(sliders);
            Piece  slider   = piece_on(sliderSq);

            discover(!PutPiece, slider, sliderSq, rAttacks);
            add_dirty_threat(dts, PutPiece, slider, pc, sliderSq, s);
        }

        sliders = rAttacks & pieces(CANNON);
        while (sliders)
        {
            Square sliderSq = pop_lsb(sliders);
            Piece  slider   = piece_on(sliderSq);

            // Jumping over 's'
            discover(PutPiece, slider, sliderSq, rAttacks);
            // Jumping over the first piece after 's'
            discover(!PutPiece, slider, sliderSq, cAttacks);
        }

        // Knights and bishops with 's' in between threat pieces on the other side
        Bitboard leapers = (unconstrained_attacks_bb(KING, s) & pieces(KNIGHT))
                         | (unconstrained_attacks_bb(ADVISOR, s) & pieces(BISHOP));
        while (leapers)
        {
            Square leaperSq = pop_lsb(leapers);
            Piece  leaper   = piece_on(leaperSq);

            Bitboard discovered = leaper_pass_bb(leaperSq, s) & occupied;

            assert(type_of(leaper) == KNIGHT ? popcount(discovered) <= 2
                                             : !more_than_one(discovered));
            while (discovered)
            {
                const Square threatenedSq = pop_lsb(discovered);
                const Piece  threatenedPc = piece_on(threatenedSq);
                add_dirty_threat(dts, !PutPiece, leaper, threatenedPc, leaperSq, threatenedSq);
            }
        }
    }
    else
        incomingThreats |= (rAttacks & pieces(ROOK)) | (cAttacks & pieces(CANNON));

    while (incomingThreats)
    {
        Square srcSq = pop_lsb(incomingThreats);
        Piece  srcPc = piece_on(srcSq);
        assert(srcSq != s);
        assert(srcPc != NO_PIECE);

        add_dirty_threat(dts, PutPiece, srcPc, pc, srcSq, s);
    }
}

#endif

Key Position::prefetch_key(Move m) const {
    Square from     = m.from_sq();
    Square to       = m.to_sq();
    Piece  pc       = piece_on(from);
    Piece  captured = piece_on(to);
    Key    k        = st->key ^ Zobrist::side;

    k ^= Zobrist::psq[captured][to] ^ Zobrist::psq[pc][to] ^ Zobrist::psq[pc][from];

    if (captured)
        return k;

    return adjust_key60<true>(k);
}

// Returns the exact key of the position after a move, matching do_move() + key() + undo_move().
Key Position::key_after(Move m) const {
    const Square from     = m.from_sq();
    const Square to       = m.to_sq();
    const Piece  pc       = piece_on(from);
    const Piece  captured = piece_on(to);
    Key          k = st->key ^ Zobrist::side ^ Zobrist::psq[captured][to] ^ Zobrist::psq[pc][to]
                   ^ Zobrist::psq[pc][from];

    Key foldMask = 0;
    if (!captured && st->repWindow >= 3)
        for (int i = 3; i <= st->repWindow; i += 2)
            if (stateInfos[(stateIdx - i) & (MAX_HIST - 1)].key == k)
            {
                foldMask = make_key(14) << 1;
                break;
            }

    if (captured)
        return k ^ foldMask;

    int r60 = st->rule60;
    if (r60 >= 13)
    {
        if ((st->check10[sideToMove] < 10 || !gives_check(m))
            && (st->check10[~sideToMove] <= 10 || !st->checkersBB))
            ++r60;

        if (r60 >= 14)
            k ^= make_key((r60 - 14) / 8) << 1;
    }

    return k ^ foldMask;
}


// Used to do a "null move": it flips
// the side to move without executing any move on the board.
void Position::do_null_move() {

    assert(!checkers());

    StateInfo* previousSt = st;
    stateIdx              = (stateIdx + 1) & (MAX_HIST - 1);
    st                    = &stateInfos[stateIdx];

    // Remaining fields are recomputed, invalidated or overwritten below.
    std::memcpy(st, previousSt, offsetof(StateInfo, move));
    st->move = Move::none();

    st->key ^= Zobrist::side;

    st->repWindow = 0;

    st->capturedPiece = NO_PIECE;

    sideToMove = ~sideToMove;

    clear_extra_bitboards();

    st->repetition = 0;

    assert(pos_is_ok());
}


// Must be used to undo a "null move"
void Position::undo_null_move() {

    assert(!checkers());

    stateIdx   = (stateIdx - 1) & (MAX_HIST - 1);
    st         = &stateInfos[stateIdx];
    sideToMove = ~sideToMove;
}


// Tests if the SEE (Static Exchange Evaluation)
// value of the move is greater or equal to the given threshold. We'll use an
// algorithm similar to alpha-beta pruning with a null window.
bool Position::see_ge(Move m, int threshold) const {

    assert(m.is_ok());

    Square from = m.from_sq(), to = m.to_sq();

    assert(piece_on(from) != NO_PIECE);

    int swap = PieceValue[piece_on(to)] - threshold;
    if (swap < 0)
        return false;

    swap = PieceValue[piece_on(from)] - swap;
    if (swap <= 0)
        return true;

    assert(color_of(piece_on(from)) == sideToMove);

#ifdef USE_AVX2
    using namespace Geometry;

    const RayBytes squares      = rayspace_permutation_for(to);
    const RayBytes pieces_v     = permute_board(squares, load_board(board));
    u64            occupied     = non_zero(pieces_v) & slots_without(from, squares);
    const u64      initOccupied = occupied;
    const RayBytes pbit         = convert_pieces_to_pbit(pieces_v);
    const u64      isBlack      = is_black_mask(pieces_v);

    const u64 occ_orth    = occupied & ORTH_MASK;
    const u64 first       = find_first(occ_orth);
    const u64 second      = find_first(occ_orth ^ first);
    const u64 diag1_empty = (~occupied) & DIAG1_MASK;

    const RayBytes inMask   = load_bytes(IncomingThreatsMask[to].data());
    const u64      staticIn = mask_test_bytes(occupied, pbit, inMask);
    const u64      isCannon = mask_test_pbit(occ_orth, pbit, PBIT_CANNON);
    const u64      isKing   = mask_test_pbit(occ_orth, pbit, PBIT_KING);

    u64 nonCannons = staticIn & non_cannon_reachable(first, diag1_empty);
    u64 cannons    = second & isCannon;

    // Flying general: if a king attacks `to` directly, include orthogonal king X-rays.
    const bool kingAttacks = (nonCannons & isKing) != 0;
    if (kingAttacks)
        nonCannons |= first & isKing;

    u64 attackers = nonCannons | cannons;

    // Fast exit when the opponent has no attackers to `to`.
    Color stm          = ~sideToMove;
    u64   stmAttackers = attackers & (stm == BLACK ? isBlack : ~isBlack);
    if (!stmAttackers)
        return true;

    // If the moved piece uncovers a check or is the screen of a checking cannon, the checker
    // isn't on `to`, hence capturing the moved piece is only possible with the king.
    if (((blockers_for_king(stm) & from) || (check_squares(BISHOP) & to))
        && (piece_on(to) || !aligned(from, to, king_square(stm))) && !(stmAttackers &= isKing))
        return true;

    // Ordered by ascending SEE value: PAWN(0), BISHOP(1), ADVISOR(2), CANNON(3), KNIGHT(4), ROOK(5), KING(6).
    static constexpr int SeeValues[8] = {
      PawnValue, BishopValue, AdvisorValue, CannonValue, KnightValue, RookValue, 0, 0};

    // Note: when kingAttacks is false, no king sits at ORTH1_MASK in `staticIn`, so
    // `ORTH1_MASK & ~rookOrFlyKing` always isolates pawn attackers in `stmAttackers`.
    const u64 isRook        = mask_test_pbit(occ_orth, pbit, PBIT_ROOK);
    const u64 rookOrFlyKing = kingAttacks ? (isRook | isKing) : isRook;
    const u64 allNonCannon  = staticIn | (kingAttacks ? isKing : 0ULL);

    #ifdef USE_AVX512ICL
    // Insert the variable masks in registers to avoid a 64-byte load stalling on scalar stores.
    __m512i pieceMasks = _mm512_setr_epi64(0, DIAG2_MASK, DIAG1_MASK, 0, KNIGHT_SLOTS, 0, -1, 0);
    pieceMasks         = _mm512_mask_set1_epi64(pieceMasks, 1 << 0, ORTH1_MASK & ~rookOrFlyKing);
    pieceMasks         = _mm512_mask_set1_epi64(pieceMasks, 1 << 3, isCannon);
    pieceMasks         = _mm512_mask_set1_epi64(pieceMasks, 1 << 5, isRook);
    #else
    const __m256i pmLo = _mm256_setr_epi64x(
      static_cast<long long>(ORTH1_MASK & ~rookOrFlyKing), static_cast<long long>(DIAG2_MASK),
      static_cast<long long>(DIAG1_MASK), static_cast<long long>(isCannon));
    const __m256i   pmHi = _mm256_setr_epi64x(static_cast<long long>(KNIGHT_SLOTS),
                                              static_cast<long long>(isRook), -1LL, 0LL);
    alignas(32) u64 maskArr[8];
    _mm256_store_si256(reinterpret_cast<__m256i*>(maskArr), pmLo);
    _mm256_store_si256(reinterpret_cast<__m256i*>(maskArr + 4), pmHi);
    #endif

    // Lazily project 128-bit pinners/blockers into rayspace only when a side has active pinners.
    u64 rayPinnersW = 0, rayPinnersB = 0;
    u64 rayBlockersW = 0, rayBlockersB = 0;
    u8  pinnerReady = 0;

    int res = 1;

    while (true)
    {
        // Don't allow pinned pieces to attack as long as there are
        // pinners on their original square.
        if (const Bitboard rawP = pinners(~stm))
        {
            u64&     rp   = stm == WHITE ? rayPinnersW : rayPinnersB;
            u64&     rb   = stm == WHITE ? rayBlockersW : rayBlockersB;
            const u8 flag = u8(1u << stm);
            if (!(pinnerReady & flag))
            {
                pinnerReady |= flag;
                if (const Bitboard p = rawP & (pieces() ^ from ^ to))
                {
                    const RayBytes sq   = rayspace_permutation_for(to);
                    const u64      proj = ray_bitboard_mask(sq, p) & initOccupied;
                    rp                  = int(_mm_popcnt_u64(proj)) == popcount(p) ? proj : ~0ULL;
                    rb                  = ray_bitboard_mask(sq, blockers_for_king(stm));
                }
            }

            if (rp & occupied)
            {
                stmAttackers &= ~rb;

                if (!stmAttackers)
                    break;
            }
        }

        res ^= 1;

        // Branchless least-valuable attacker selection across all 7 piece types.
    #ifdef USE_AVX512ICL
        const __m512i byType =
          _mm512_and_si512(pieceMasks, _mm512_set1_epi64(static_cast<long long>(stmAttackers)));
        const u8  hitMask = _mm512_test_epi64_mask(byType, byType);
        const int nextIdx = static_cast<int>(_tzcnt_u32(hitMask));

        if (nextIdx != 6 && (swap = SeeValues[nextIdx] - swap) < res)
            break;

        const u64 leastValuable = static_cast<u64>(
          _mm_cvtsi128_si64(_mm512_castsi512_si128(_mm512_maskz_compress_epi64(hitMask, byType))));
    #else
        const __m256i stmV    = _mm256_set1_epi64x(static_cast<long long>(stmAttackers));
        const __m256i zero    = _mm256_setzero_si256();
        const u32     z0      = static_cast<u32>(_mm256_movemask_pd(
          _mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_and_si256(pmLo, stmV), zero))));
        const u32     z1      = static_cast<u32>(_mm256_movemask_pd(
          _mm256_castsi256_pd(_mm256_cmpeq_epi64(_mm256_and_si256(pmHi, stmV), zero))));
        const int     nextIdx = static_cast<int>(_tzcnt_u32(~(z0 | (z1 << 4))));

        if (nextIdx != 6 && (swap = SeeValues[nextIdx] - swap) < res)
            break;

        const u64 leastValuable = stmAttackers & maskArr[nextIdx];
    #endif
        occupied ^= pop_min_sq_bit(leastValuable, to);

        const u64 oo = occupied & ORTH_MASK;
        const u64 f1 = find_first(oo);
        const u64 f2 = find_first(oo ^ f1);
        const u64 d1 = (~occupied) & DIAG1_MASK;
        attackers    = (allNonCannon & non_cannon_reachable(f1, d1)) | (f2 & isCannon);

        stm = ~stm;
        attackers &= occupied;
        stmAttackers = attackers & (stm == BLACK ? isBlack : ~isBlack);

        // If we "capture" with the king but the opponent still has attackers, reverse the result.
        if (nextIdx == 6)
            return stmAttackers ? res ^ 1 : res;

        if (!stmAttackers)
            break;
    }

    return bool(res);
#else
    Bitboard occupied  = pieces() ^ from ^ to;  // xoring to is important for pinned piece logic
    Color    stm       = sideToMove;
    Bitboard attackers = attackers_to(to, occupied);

    // Flying general
    bool kingAttacks = attackers & pieces(KING);
    if (kingAttacks)
        attackers |= attacks_bb(ROOK, to, occupied) & pieces(KING);

    Bitboard nonCannons = attackers & ~pieces(CANNON);
    Bitboard cannons    = attackers & pieces(CANNON);
    Bitboard stmAttackers, bb;
    int      res = 1;

    // If the moved piece uncovers a check or is the screen of a checking cannon, the checker
    // isn't on `to`, hence capturing the moved piece is only possible with the king.
    if (((blockers_for_king(~stm) & from) || (check_squares(BISHOP) & to))
        && (piece_on(to) || !aligned(from, to, king_square(~stm))))
        attackers &= pieces(stm) | pieces(KING);

    while (true)
    {
        stm = ~stm;
        attackers &= occupied;

        // If stm has no more attackers then give up: stm loses
        if (!(stmAttackers = attackers & pieces(stm)))
            break;

        // Don't allow pinned pieces to attack as long as there are
        // pinners on their original square.
        if (pinners(~stm) & occupied)
        {
            stmAttackers &= ~blockers_for_king(stm);

            if (!stmAttackers)
                break;
        }

        res ^= 1;

        // Locate and remove the next least valuable attacker, and add to the
        // bitboard 'attackers' any protential attackers when it is removed.
        if ((bb = stmAttackers & pieces(PAWN)))
        {
            if ((swap = PawnValue - swap) < res)
                break;
            occupied ^= least_significant_square_bb(bb);

            nonCannons |=
              attacks_bb(ROOK, to, occupied) & (kingAttacks ? pieces(KING, ROOK) : pieces(ROOK));
            cannons   = attacks_bb(CANNON, to, occupied) & pieces(CANNON);
            attackers = nonCannons | cannons;
        }

        else if ((bb = stmAttackers & pieces(BISHOP)))
        {
            if ((swap = BishopValue - swap) < res)
                break;
            occupied ^= least_significant_square_bb(bb);
        }

        else if ((bb = stmAttackers & pieces(ADVISOR)))
        {
            if ((swap = AdvisorValue - swap) < res)
                break;
            occupied ^= least_significant_square_bb(bb);

            nonCannons |= attacks_bb(KNIGHT_TO, to, occupied) & pieces(KNIGHT);
            attackers = nonCannons | cannons;
        }

        else if ((bb = stmAttackers & pieces(CANNON)))
        {
            if ((swap = CannonValue - swap) < res)
                break;
            occupied ^= least_significant_square_bb(bb);

            cannons   = attacks_bb(CANNON, to, occupied) & pieces(CANNON);
            attackers = nonCannons | cannons;
        }

        else if ((bb = stmAttackers & pieces(KNIGHT)))
        {
            if ((swap = KnightValue - swap) < res)
                break;
            occupied ^= least_significant_square_bb(bb);
        }

        else if ((bb = stmAttackers & pieces(ROOK)))
        {
            swap = RookValue - swap;
            occupied ^= least_significant_square_bb(bb);

            nonCannons |=
              attacks_bb(ROOK, to, occupied) & (kingAttacks ? pieces(KING, ROOK) : pieces(ROOK));
            cannons   = attacks_bb(CANNON, to, occupied) & pieces(CANNON);
            attackers = nonCannons | cannons;
        }

        else  // KING
        {
            // If we "capture" with the king but the opponent still has attackers,
            // reverse the result.
            occupied ^= stmAttackers;
            nonCannons |= attacks_bb(ROOK, to, occupied) & pieces(KING, ROOK);
            cannons   = attacks_bb(CANNON, to, occupied) & pieces(CANNON);
            attackers = (nonCannons | cannons) & occupied;
            return (attackers & ~pieces(stm)) ? res ^ 1 : res;
        }
    }

    return bool(res);
#endif
}


// A lighter version of do_move(), used in chasing detection
Piece Position::do_move(Move m, int& id) {

    assert(capture(m));

    Square from     = m.from_sq();
    Square to       = m.to_sq();
    Piece  captured = piece_on(to);

    // Update id board
    id            = idBoard[to];
    idBoard[to]   = idBoard[from];
    idBoard[from] = 0;

    // Update board and piece lists
    remove_piece(to);
    move_piece(from, to);

    sideToMove = ~sideToMove;

    return captured;
}


// A lighter version of undo_move(), used in chasing detection
void Position::undo_move(Move m, Piece captured, int id) {

    sideToMove = ~sideToMove;

    Square from = m.from_sq();
    Square to   = m.to_sq();

    // Put back id board
    idBoard[from] = idBoard[to];
    idBoard[to]   = id;

    move_piece(to, from);  // Put the piece back at the source square

    if (captured)
        put_piece(captured, to);  // Restore the captured piece
}


// Tests whether a move is legal for chase detection.
bool Position::chase_legal(Move m) const {

    assert(m.is_ok());

    Color    us       = sideToMove;
    Square   from     = m.from_sq();
    Square   to       = m.to_sq();
    Bitboard occupied = (pieces() ^ from) | to;

    assert(color_of(moved_piece(m)) == us);
    assert(piece_on(king_square(us)) == make_piece(us, KING));

    // If the moving piece is a king, check whether the destination
    // square is not under new attack after the move.
    if (type_of(piece_on(from)) == KING)
        return !(checkers_to(~us, to, occupied));

    // A non-king move is chase legal if the king is not under new attack after the move.
    return !(checkers_to(~us, king_square(us), occupied) & ~square_bb(to));
}


// Calculates the chase information for a given color.
u16 Position::chased(Color c) {

    u16 chase = 0;

    ensure_check_info();
    std::swap(c, sideToMove);

    // King and pawn can legally perpetual chase
    Bitboard attackers = pieces(sideToMove) ^ pieces(sideToMove, KING, PAWN);
    while (attackers)
    {
        Square    from         = pop_lsb(attackers);
        PieceType attackerType = type_of(piece_on(from));
        Bitboard  attacks      = attacks_bb(attackerType, from, pieces());

        // Restrict to pinners if pinned, otherwise exclude attacks on unpromoted pawns and checks
        if (blockers_for_king(sideToMove) & from)
            attacks &= pinners(~sideToMove) & ~pieces(KING);
        else
            attacks &= (pieces(~sideToMove) ^ pieces(~sideToMove, KING, PAWN))
                     | (pieces(~sideToMove, PAWN) & HalfBB[sideToMove]);

        while (attacks)
        {
            Square to = pop_lsb(attacks);
            Move   m  = Move(from, to);

            if (chase_legal(m))
            {
                // Attacks against stronger pieces
                if ((attackerType == KNIGHT || attackerType == CANNON)
                    && type_of(piece_on(to)) == ROOK)
                    chase |= (1 << idBoard[to]);
                else if ((attackerType == ADVISOR || attackerType == BISHOP)
                         && type_of(piece_on(to)) & 1)
                    chase |= (1 << idBoard[to]);
                // Attacks against potentially unprotected pieces
                else
                {
                    int      id;
                    bool     trueChase  = true;
                    Piece    captured   = do_move(m, id);
                    Bitboard recaptures = attackers_to(to) & pieces(sideToMove);
                    while (recaptures)
                    {
                        Square s = pop_lsb(recaptures);
                        if (chase_legal(Move(s, to)))
                        {
                            trueChase = false;
                            break;
                        }
                    }
                    undo_move(m, captured, id);

                    if (trueChase)
                    {
                        // Exclude mutual/symmetric attacks except pins
                        if (attackerType == type_of(piece_on(to)))
                        {
                            sideToMove = ~sideToMove;
                            if ((attackerType == KNIGHT && ((between_bb(from, to) ^ to) & pieces()))
                                || !chase_legal(Move(to, from)))
                                chase |= (1 << idBoard[to]);
                            sideToMove = ~sideToMove;
                        }
                        else
                            chase |= (1 << idBoard[to]);
                    }
                }
            }
        }
    }

    std::swap(c, sideToMove);

    return chase;
}


// Detects chases from state st - d to state st
Value Position::detect_chases(int d, int ply) {

    // Grant each piece on board a unique id for each side
    int whiteId = 0;
    int blackId = 0;
    for (Square s = SQ_A0; s <= SQ_I9; ++s)
        if (board[s] != NO_PIECE)
            idBoard[s] = color_of(board[s]) == WHITE ? whiteId++ : blackId++;

    Color us = sideToMove, them = ~us;

    // Rollback until we reached st - d
    u16 chase[COLOR_NB] = {0xFFFF, 0xFFFF};
    for (int i = 0; i < d; ++i)
    {
        if (st->checkersBB)
            return VALUE_DRAW;
        else if (!chase[~sideToMove])
        {
            if (!chase[sideToMove])
                break;
            undo_move(st->move, st->capturedPiece);
            st = &stateInfos[(stateIdx - i - 1) & (MAX_HIST - 1)];
        }
        else
        {
            u16 after = chased(~sideToMove);
            undo_move(st->move, st->capturedPiece);
            st = &stateInfos[(stateIdx - i - 1) & (MAX_HIST - 1)];
            // Take the exact diff to detect the chase
            chase[sideToMove] &= after & ~chased(sideToMove);
        }
    }

    return bool(chase[us]) ^ bool(chase[them]) ? chase[us] ? mated_in(ply) : mate_in(ply)
                                               : VALUE_DRAW;
}


// Whether the pieces stand as they did some plies ago. Asked to be sure when the keys say so,
// which is rare. All moves since then are reversible, so they are taken back on a copy of the
// board.
sf_never_inline bool Position::same_placement(int plies) const {

    assert(plies <= st->repWindow);

    auto past = board;

    for (int i = 0; i < plies; ++i)
    {
        const Move m = stateInfos[(stateIdx - i) & (MAX_HIST - 1)].move;

        assert(past[m.from_sq()] == NO_PIECE);

        past[m.from_sq()] = past[m.to_sq()];
        past[m.to_sq()]   = NO_PIECE;
    }

    return past == board;
}


// Tests whether the position may end the game by rule 60, insufficient material, draw repetition,
// perpetual check repetition or perpetual chase repetition that allows a player to claim a game result.
bool Position::rule_judge(Value& result, int ply) {

    const auto previous = [this](int d) -> const StateInfo& {
        return stateInfos[(stateIdx - d) & (MAX_HIST - 1)];
    };

    if (st->repetition)
    {
        int  cnt       = 0;
        bool checkThem = st->checkersBB && previous(2).checkersBB;
        bool checkUs   = previous(1).checkersBB && previous(3).checkersBB;

        for (int i = 4; i <= st->repWindow; i += 2)
        {
            const StateInfo* stp = &previous(i);
            checkThem &= bool(stp->checkersBB);

            // Return a score if a position repeats once earlier but strictly
            // after the root, or repeats twice before or at the root.
            if (stp->key == st->key && same_placement(i) && (++cnt == 2 || ply > i))
            {
                if (!checkThem && !checkUs)
                {
                    // Save the board which is going to be rolled back, so we don't need to do those moves again
                    std::byte saved[offsetof(Position, idBoard)];
                    std::memcpy(saved, (const void*) this, sizeof(saved));

                    // Chasing detection
                    result = detect_chases(i, ply);

                    std::memcpy((void*) this, saved, sizeof(saved));
                    st = &stateInfos[stateIdx];
                }
                else
                    // Checking detection
                    result = !checkUs ? mate_in(ply) : !checkThem ? mated_in(ply) : VALUE_DRAW;

                // 3 folds and 2 fold draws can be judged immediately
                if (result == VALUE_DRAW || cnt == 2)
                    return true;

                // 2 fold mates need further investigations
                if (st->repetition > 0)
                {
                    // Not exceeding rule 60 and have the same previous step
                    if (st->rule60 < 120 && previous(1).key == previous(i + 1).key
                        && !(previous(1).repetition && std::abs(previous(1).repetition) < i)
                        && previous(i).capturedPiece == NO_PIECE && previous(i).move == st->move)
                    {
                        // Even if we entering this loop again, it will not lead to a 3 fold repetition
                        int j = 2;
                        while (j < i && !previous(j).repetition)
                            ++j;
                        if (j == i)
                            return true;
                    }
                    // We know there can't be another fold
                    break;
                }
            }

            if (i + 1 <= st->repWindow)
                checkUs &= bool(previous(i + 1).checkersBB);
        }
    }

    // 60 move rule
    if (st->rule60 >= 120)
    {
        result = MoveList<ALL>(*this).size() ? VALUE_DRAW : mated_in(ply);
        return true;
    }

    // Draw by insufficient material
    if (count<PAWN>() == 0)
    {
        enum DrawLevel : int {
            NO_DRAW,      // There is no drawing situation exists
            DIRECT_DRAW,  // A draw can be directly yielded without any checks
            MATE_DRAW     // We need to check for mate before yielding a draw
        };

        int level = [&]() {
            // No cannons left on the board
            if (!major_material())
                return DIRECT_DRAW;

            // One cannon left on the board
            if (major_material() == CannonValue)
            {
                // See which side is holding this cannon, and this side must not possess any advisors
                Color cannonSide = major_material(WHITE) == CannonValue ? WHITE : BLACK;
                if (count<ADVISOR>(cannonSide) == 0)
                {
                    // No advisors left on the board
                    if (count<ADVISOR>(~cannonSide) == 0)
                        return DIRECT_DRAW;

                    // One advisor left on the board
                    if (count<ADVISOR>(~cannonSide) == 1)
                        return count<BISHOP>(cannonSide) == 0 ? DIRECT_DRAW : MATE_DRAW;

                    // Two advisors left on the board
                    if (count<BISHOP>(cannonSide) == 0)
                        return MATE_DRAW;
                }
            }

            // Two cannons left on the board, one for each side, and no advisors left on the board
            if (major_material(WHITE) == CannonValue && major_material(BLACK) == CannonValue
                && count<ADVISOR>() == 0)
                return count<BISHOP>() == 0 ? DIRECT_DRAW : MATE_DRAW;

            return NO_DRAW;
        }();

        if (level != NO_DRAW)
        {
            if (level == MATE_DRAW)
            {
                MoveList<ALL> moves(*this);
                if (moves.size() == 0)
                {
                    result = mated_in(ply);
                    return true;
                }
                for (const auto& move : moves)
                {
                    do_move(move);
                    bool mate = MoveList<ALL>(*this).size() == 0;
                    undo_move(move);
                    if (mate)
                        return false;
                }
            }
            result = VALUE_DRAW;
            return true;
        }
    }

    return false;
}


// Flips position with the white and black sides reversed. This
// is only useful for debugging e.g. for finding evaluation symmetry bugs.
std::optional<PositionSetError> Position::flip() {

    string            f, token;
    std::stringstream ss(fen());

    for (Rank r = RANK_9;; --r)  // Piece placement
    {
        std::getline(ss, token, r > RANK_0 ? '/' : ' ');
        f.insert(0, token + (f.empty() ? " " : "/"));

        if (r == RANK_0)
            break;
    }

    ss >> token;                        // Active color
    f += (token == "w" ? "B " : "W ");  // Will be lowercased later

    ss >> token;
    f += token + " ";

    std::transform(f.begin(), f.end(), f.begin(),
                   [](unsigned char c) { return char(islower(c) ? toupper(c) : tolower(c)); });

    ss >> token;
    f += token;

    std::getline(ss, token);  // Half and full moves
    f += token;

    return set(f);
}

void Position::copy_state_infos(const Position& other) {
    std::memcpy(stateInfos, other.stateInfos, sizeof(stateInfos));
    stateIdx = other.stateIdx;
    st       = &stateInfos[stateIdx];
}


// Performs some consistency checks for the position object
// and raise an assert if something wrong is detected.
// This is meant to be helpful when debugging.
bool Position::pos_is_ok() const {

    if ((sideToMove != WHITE && sideToMove != BLACK) || piece_on(king_square(WHITE)) != W_KING
        || piece_on(king_square(BLACK)) != B_KING)
        assert(0 && "pos_is_ok: Default");

    if (count<KING>(WHITE) != 1 || count<KING>(BLACK) != 1
        || checkers_to(sideToMove, king_square(~sideToMove)))
        assert(0 && "pos_is_ok: Kings");

    if ((pieces(WHITE, PAWN) & ~PawnBB[WHITE]) || (pieces(BLACK, PAWN) & ~PawnBB[BLACK])
        || count<PAWN>(WHITE) > 5 || count<PAWN>(BLACK) > 5)
        assert(0 && "pos_is_ok: Pawns");

    if ((pieces(WHITE) & pieces(BLACK)) || (pieces(WHITE) | pieces(BLACK)) != pieces()
        || popcount(pieces(WHITE)) > 16 || popcount(pieces(BLACK)) > 16)
        assert(0 && "pos_is_ok: Bitboards");

    for (PieceType p1 = ROOK; p1 <= KING; ++p1)
        for (PieceType p2 = PieceType(p1 + 1); p2 <= KING; ++p2)
            if (pieces(p1) & pieces(p2))
                assert(0 && "pos_is_ok: Bitboards");

    for (Piece pc : Pieces)
        if (pieceCount[pc] != popcount(pieces(color_of(pc), type_of(pc)))
            || pieceCount[pc] != std::count(board.begin(), board.end(), pc))
            assert(0 && "pos_is_ok: Pieces");

    return true;
}

}  // namespace Stockfish
