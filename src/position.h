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

#ifndef POSITION_H_INCLUDED
#define POSITION_H_INCLUDED

#include <array>
#include <cassert>
#include <cstring>
#include <iosfwd>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>

#include "attacks.h"
#include "bitboard.h"
#include "misc.h"
#include "nnue/features/k6h4.h"
#include "types.h"

namespace Stockfish {

struct SharedHistories;

// StateInfo struct stores information needed to restore a Position object to
// its previous state when we retract a move. Whenever a move is made on the
// board (by calling Position::do_move), a StateInfo object must be passed.

struct alignas(64) StateInfo {

    // Copied when making a move
    Key   pawnKey;
    Key   minorPieceKey;
    Key   nonPawnKey[COLOR_NB];
    Value majorMaterial[COLOR_NB];
    i16   check10[COLOR_NB];
    int   rule60;
    u16   repWindow;

    // Recomputed by every move, but fits in the first cache line
    Piece capturedPiece;

    // Not copied when making a move (will be recomputed anyhow). A null move keeps the key.
    alignas(64) Key key;
    Bitboard checkersBB;
    Move     move;  // The move that led here, set to Move::none() by a null move
    Bitboard blockersForKing[COLOR_NB];
    Bitboard pinners[COLOR_NB];
    alignas(64) Bitboard checkSquares[PIECE_TYPE_NB];
    Bitboard threats[PIECE_TYPE_NB];
};

static_assert(sizeof(StateInfo) == 448 && offsetof(StateInfo, key) == 64);

// This error should be used whenever a position is suspected to be unsupported
// by the engine. In particular positions that may cause hard errors like segmentation fault.
struct PositionSetError: std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Position class stores information regarding the board representation as
// pieces, side to move, hash keys, etc. Important methods are
// do_move() and undo_move(), used by the search to update node info when
// traversing the search tree.
class Position {
   public:
#ifdef USE_AVX2
    using BoardArray = std::array<Piece, 128>;
#else
    using BoardArray = std::array<Piece, SQUARE_NB>;
#endif

    Position()                           = default;
    Position(const Position&)            = delete;
    Position& operator=(const Position&) = delete;

    // FEN string input/output
    std::optional<PositionSetError> set(const std::string& fenStr);
    std::optional<PositionSetError> set(const Position& pos);
    std::string                     fen() const;

    // Position representation
    Bitboard pieces() const;  // All pieces
    template<typename... PieceTypes>
    Bitboard pieces(PieceTypes... pts) const;
    Bitboard pieces(Color c) const;
    template<typename... PieceTypes>
    Bitboard          pieces(Color c, PieceTypes... pts) const;
    Piece             piece_on(Square s) const;
    const BoardArray& piece_array() const;
#ifdef USE_AVX512ICL
    Bitboard add_threats(Bitboard attackers, DirtyThreats& dts) const;
#endif
    bool empty(Square s) const;
    template<PieceType Pt>
    int count(Color c) const;
    template<PieceType Pt>
    int    count() const;
    Square king_square(Color c) const;
    u64    mid_encoding(Color c) const;

    // Checking
    Bitboard checkers() const;
    Bitboard blockers_for_king(Color c) const;
    Bitboard check_squares(PieceType pt) const;
    void     ensure_check_info() const;
    Bitboard pinners(Color c) const;

    // Attacks to/from a given square
    Bitboard attackers_to(Square s) const;
    Bitboard attackers_to(Square s, Bitboard occupied) const;
    template<Color c>
    void     update_blockers() const;
    Bitboard checkers_to(Color c, Square s) const;
    Bitboard checkers_to(Color c, Square s, Bitboard occupied) const;
    Bitboard xattacks_by(PieceType pt, Color c, Bitboard occupied) const;
    Bitboard threats_by(PieceType pt) const;

    // Properties of moves
    bool  legal(Move m) const;
    bool  capture(Move m) const;
    bool  gives_check(Move m) const;
    Piece moved_piece(Move m) const;
    Piece captured_piece() const;

    // Doing and undoing moves
    void do_move(Move m);
    void
    do_move(Move m, bool givesCheck, Dirties& dirties, const SharedHistories* worker = nullptr);
    void undo_move(Move m);
    void do_null_move();
    void undo_null_move();

    // Static Exchange Evaluation
    bool see_ge(Move m, int threshold = 0) const;

    // Accessing hash keys
    Key key() const;
    Key prefetch_key(Move m) const;
    Key key_after(Move m) const;
    Key pawn_key() const;
    Key minor_piece_key() const;
    Key defender_piece_key() const;
    Key non_pawn_key(Color c) const;

    // Other properties of the position
    Color side_to_move() const;
    int   game_ply() const;
    bool  rule_judge(Value& result, int ply = 0);
    int   rule60_count() const;
    u16   chased(Color c);
    Value major_material(Color c) const;
    Value major_material() const;
    int   rep_window() const;

    // Position consistency check, for debugging
    bool                            pos_is_ok() const;
    std::optional<PositionSetError> flip();

    void copy_state_infos(const Position& other);

    void put_piece(Piece pc, Square s);
    void remove_piece(Square s);

   private:
    // Initialization helpers (used while setting up a position)
    void set_state() const;
    void clear_extra_bitboards() const;
    void compute_check_info() const;
    void compute_threats() const;
    bool gives_special_check(Move m) const;
    bool same_placement(int plies) const;

    // Other helpers
#ifndef USE_AVX2
    template<bool PutPiece, bool ComputeRay = true>
    void update_piece_threats(Piece pc, Square s, DirtyThreats* const dts, Bitboard line = 0) const;
#endif
    void move_piece(Square from, Square to, DirtyThreats* const dts = nullptr);
    void capture_piece(Square from, Square to, DirtyThreats* const dts);

    Piece do_move(Move m, int& id);
    void  undo_move(Move m, Piece captured, int id = 0);
    Value detect_chases(int d, int ply = 0);
    bool  chase_legal(Move m) const;
    template<bool AfterMove = false>
    Key adjust_key60(Key k) const;

    // Data members
#ifdef USE_AVX2
    alignas(64) BoardArray board;
#else
    BoardArray board;
#endif
    std::array<Bitboard, PIECE_TYPE_NB> byTypeBB;
    std::array<Bitboard, COLOR_NB>      byColorBB;

    int   pieceCount[PIECE_NB];
    u64   midEncoding[COLOR_NB];
    int   gamePly;
    Color sideToMove;

    // Bloom filter for fast repetition filtering
    BloomFilter filter;

    // Board for chasing detection
    int idBoard[SQUARE_NB];

    Dirties    scratchDirties;
    u16        stateIdx;
    StateInfo* st;
    StateInfo  stateInfos[MAX_HIST];
};

std::ostream& operator<<(std::ostream& os, const Position& pos);

inline Color Position::side_to_move() const { return sideToMove; }

inline Piece Position::piece_on(Square s) const {
    assert(is_ok(s));
    return board[s];
}

inline const Position::BoardArray& Position::piece_array() const { return board; }

inline bool Position::empty(Square s) const { return piece_on(s) == NO_PIECE; }

inline Piece Position::moved_piece(Move m) const { return piece_on(m.from_sq()); }

inline Bitboard Position::pieces() const { return byTypeBB[ALL_PIECES]; }

template<typename... PieceTypes>
inline Bitboard Position::pieces(PieceTypes... pts) const {
    return (byTypeBB[pts] | ...);
}

inline Bitboard Position::pieces(Color c) const { return byColorBB[c]; }

template<typename... PieceTypes>
inline Bitboard Position::pieces(Color c, PieceTypes... pts) const {
    return pieces(c) & pieces(pts...);
}

template<PieceType Pt>
inline int Position::count(Color c) const {
    return pieceCount[make_piece(c, Pt)];
}

template<PieceType Pt>
inline int Position::count() const {
    return count<Pt>(WHITE) + count<Pt>(BLACK);
}

// White's king is always in the low 64 bits (0..63), Black's in the high bits (64..89).
inline Square Position::king_square(Color c) const {
    const u64 king = c == WHITE ? u64(pieces(KING)) : u64(pieces(KING) >> 64);
    return Square(64 * c + lsb(king));
}

inline u64 Position::mid_encoding(Color c) const { return midEncoding[c]; }

inline Bitboard Position::attackers_to(Square s) const { return attackers_to(s, pieces()); }

inline Bitboard Position::checkers_to(Color c, Square s) const {
    return checkers_to(c, s, pieces());
}

// Includes X-ray attacks through the king of color ~c.
sf_always_inline Bitboard Position::xattacks_by(PieceType pt, Color c, Bitboard occupied) const {

    Bitboard threats   = 0;
    Bitboard attackers = pieces(c, pt);
    if (pt == PAWN)
        return Attacks::pawn_attacks_bb(c, attackers);
    while (attackers)
    {
        Square s = pop_lsb(attackers);
        if (pt == KING)
            threats |=
              Attacks::attacks_bb(KING, s) | (Attacks::attacks_bb(ROOK, s, occupied) & file_bb(s));
        else
            threats |= Attacks::attacks_bb(pt, s, occupied);
    }
    return threats;
}

inline Bitboard Position::threats_by(PieceType pt) const {
    if (!st->threats[ALL_PIECES])
        compute_threats();
    return st->threats[pt];
}

inline Bitboard Position::checkers() const { return st->checkersBB; }

// Blockers, pinners and check squares are computed on demand like the threats, since most nodes
// return before they look at a move. generate() and legal() see to it, so they are there for every
// move that has been generated or tested. A rook on the king's square always attacks something:
// an empty set of squares means that they have not been computed yet.
inline void Position::ensure_check_info() const {
    if (!st->checkSquares[ROOK])
        compute_check_info();
}

inline void Position::clear_extra_bitboards() const {
    st->checkSquares[ROOK]  = 0;
    st->threats[ALL_PIECES] = 0;
}

inline Bitboard Position::blockers_for_king(Color c) const {
    assert(st->checkSquares[ROOK]);
    return st->blockersForKing[c];
}

inline Bitboard Position::pinners(Color c) const {
    assert(st->checkSquares[ROOK]);
    return st->pinners[c];
}

inline Bitboard Position::check_squares(PieceType pt) const {
    assert(st->checkSquares[ROOK]);
    return st->checkSquares[pt];
}

inline Key Position::key() const { return adjust_key60(st->key); }

template<bool AfterMove>
inline Key Position::adjust_key60(Key k) const {
    return (st->rule60 < (14 - AfterMove) ? k
                                          : k ^ make_key((st->rule60 - (14 - AfterMove)) / 8) << 1)
         ^ (filter[k] ? make_key(14) << 1 : 0);
}

inline Key Position::pawn_key() const { return st->pawnKey ^ sideToMove; }

inline Key Position::minor_piece_key() const { return st->minorPieceKey ^ sideToMove; }

inline Key Position::non_pawn_key(Color c) const { return st->nonPawnKey[c] ^ sideToMove; }

inline Value Position::major_material(Color c) const { return st->majorMaterial[c]; }

inline int Position::rep_window() const { return st->repWindow; }

inline Value Position::major_material() const {
    return major_material(WHITE) + major_material(BLACK);
}

inline int Position::game_ply() const { return gamePly; }

inline int Position::rule60_count() const { return st->rule60; }

inline bool Position::capture(Move m) const {
    assert(m.is_ok());
    return !empty(m.to_sq());
}

inline Piece Position::captured_piece() const { return st->capturedPiece; }

// Tests whether a legal move gives check
inline bool Position::gives_check(Move m) const {

    assert(m.is_ok());
    assert(color_of(moved_piece(m)) == sideToMove);

    const auto test = [](const Bitboard& b, Square s) {
        return bool((u64(b >> (int(s) & 64)) >> (int(s) & 63)) & 1);
    };

    const Square    from      = m.from_sq();
    const PieceType pt        = type_of(moved_piece(m));
    const bool      isBlocker = test(blockers_for_king(~sideToMove), from);
    const bool      facesKing = test(check_squares(ROOK), from);

    // Most moves neither uncover an attack nor move a cannon facing the enemy king.
    if (!(isBlocker | (facesKing & (pt == CANNON))))
        return test(check_squares(pt), m.to_sq());

    return gives_special_check(m);
}

inline void Position::put_piece(Piece pc, Square s) {

    board[s] = pc;
    byTypeBB[ALL_PIECES] |= byTypeBB[type_of(pc)] |= s;
    byColorBB[color_of(pc)] |= s;
    pieceCount[pc]++;
    pieceCount[make_piece(color_of(pc), ALL_PIECES)]++;
    midEncoding[color_of(pc)] += Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][s];
}

inline void Position::remove_piece(Square s) {

    Piece pc = board[s];

    byTypeBB[ALL_PIECES] ^= s;
    byTypeBB[type_of(pc)] ^= s;
    byColorBB[color_of(pc)] ^= s;
    board[s] = NO_PIECE;
    pieceCount[pc]--;
    pieceCount[make_piece(color_of(pc), ALL_PIECES)]--;
    midEncoding[color_of(pc)] -= Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][s];
}

#ifdef USE_AVX2
void update_piece_threats_on_move(
  Position::BoardArray& board, Piece pc, Square from, Square to, DirtyThreats* const dts);
void update_piece_threats_on_capture(Position::BoardArray& board,
                                     Piece                 pc,
                                     Piece                 captured,
                                     Square                from,
                                     Square                to,
                                     DirtyThreats* const   dts);
#endif

inline void Position::move_piece(Square from, Square to, DirtyThreats* const dts) {

    Piece    pc     = board[from];
    Bitboard fromTo = from | to;

#ifndef USE_AVX2
    const Bitboard line = dts ? Attacks::line_bb(from, to) : Bitboard(0);

    if (dts)
        update_piece_threats<false>(pc, from, dts, line);
#endif

    byTypeBB[ALL_PIECES] ^= fromTo;
    byTypeBB[type_of(pc)] ^= fromTo;
    byColorBB[color_of(pc)] ^= fromTo;
    midEncoding[color_of(pc)] -= Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][from];
    midEncoding[color_of(pc)] += Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][to];

#ifdef USE_AVX2
    if (dts)
        return update_piece_threats_on_move(board, pc, from, to, dts);
#endif

    board[from] = NO_PIECE;
    board[to]   = pc;

#ifndef USE_AVX2
    if (dts)
        update_piece_threats<true>(pc, to, dts, line);
#endif
}

inline void Position::capture_piece(Square from, Square to, DirtyThreats* const dts) {

    Piece pc       = board[from];
    Piece captured = board[to];

#ifdef USE_AVX2
    Bitboard fromTo = from | to;

    byTypeBB[ALL_PIECES] ^= from;
    byTypeBB[type_of(captured)] ^= to;
    byColorBB[color_of(captured)] ^= to;
    byTypeBB[type_of(pc)] ^= fromTo;
    byColorBB[color_of(pc)] ^= fromTo;

    pieceCount[captured]--;
    pieceCount[make_piece(color_of(captured), ALL_PIECES)]--;

    midEncoding[color_of(captured)] -= Eval::NNUE::Features::K6H4::MidMirrorEncoding[captured][to];
    midEncoding[color_of(pc)] -= Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][from];
    midEncoding[color_of(pc)] += Eval::NNUE::Features::K6H4::MidMirrorEncoding[pc][to];

    update_piece_threats_on_capture(board, pc, captured, from, to, dts);
#else
    update_piece_threats<false>(pc, from, dts);
    remove_piece(from);
    remove_piece(to);
    update_piece_threats<false, false>(captured, to, dts);
    put_piece(pc, to);
    update_piece_threats<true, false>(pc, to, dts);
#endif
}

inline void Position::do_move(Move m) {
    new (&scratchDirties.dirtyThreats) DirtyThreats;
    do_move(m, gives_check(m), scratchDirties);
}

inline std::optional<PositionSetError> Position::set(const Position& pos) {

    auto err = set(pos.fen());

    // Special cares for bloom filter
    std::memcpy(&filter, &pos.filter, sizeof(BloomFilter));

    return err;
}

}  // namespace Stockfish

#endif  // #ifndef POSITION_H_INCLUDED
