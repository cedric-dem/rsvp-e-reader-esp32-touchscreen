// Rules of chess and its computer player, without the display.
// A pawn that reaches the other side always becomes a queen.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>
#include <initializer_list>

struct Chess {
  static const int SIZE = 8, SQUARES = SIZE * SIZE;  // a square is row * SIZE + column, from the top left corner
  static const int MAX_MOVES = 218;                  // no position has more

  enum Kind { EMPTY, PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING };
  enum { HUMAN, COMPUTER };  // the human has the white pieces, at the bottom
  enum { LEFT, RIGHT };      // sides for castling

  struct Move {
    uint8_t from, to;
  };
  struct Moves {
    Move list[MAX_MOVES] = {};
    int count = 0;
  };

  int8_t cells[SQUARES] = {};  // kind of the piece, negative for the computer
  int player = HUMAN;          // the next one to play
  bool canCastle[2][2] = {{true, true}, {true, true}};  // false once the king or the rook has moved
  int passed = -1;      // square that a pawn has just jumped over, or -1
  int quietMoves = 0;   // since the last capture or pawn move

  constexpr Chess() {
    const Kind pieces[SIZE] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
    for (int column = 0; column < SIZE; column++) {
      cells[column] = -pieces[column];
      cells[SIZE + column] = -PAWN;
      cells[6 * SIZE + column] = PAWN;
      cells[7 * SIZE + column] = pieces[column];
    }
  }

  constexpr int kindAt(int square) const { return cells[square] < 0 ? -cells[square] : cells[square]; }
  constexpr bool belongsTo(int square, int owner) const { return owner == HUMAN ? cells[square] > 0 : cells[square] < 0; }

  // All the legal moves of the next player. If there is none, the game is over.
  constexpr Moves legalMoves() const {
    Moves moves;
    for (int from = 0; from < SQUARES; from++) {
      if (!belongsTo(from, player)) continue;
      const int kind = kindAt(from), row = from / SIZE, column = from % SIZE;
      if (kind == PAWN) {
        addPawnMoves(moves, from);
        continue;
      }
      for (int i = 0; i < 8; i++) {
        if ((kind == ROOK && i >= 4) || (kind == BISHOP && i < 4)) continue;
        const int *direction = kind == KNIGHT ? JUMPS[i] : DIRECTIONS[i];
        for (int y = row + direction[0], x = column + direction[1]; isInside(y, x); y += direction[0], x += direction[1]) {
          const int to = y * SIZE + x;
          if (belongsTo(to, player)) break;
          addMove(moves, from, to);
          if (cells[to] != EMPTY || kind == KNIGHT || kind == KING) break;
        }
      }
      if (kind == KING) addCastling(moves, from);
    }
    return moves;
  }

  // The move must be legal
  constexpr void play(Move move) {
    const int kind = kindAt(move.from), row = move.to / SIZE;
    quietMoves = kind == PAWN || cells[move.to] != EMPTY ? 0 : quietMoves + 1;
    if (kind == PAWN && move.to == passed) cells[move.from / SIZE * SIZE + move.to % SIZE] = EMPTY;  // "en passant"
    passed = kind == PAWN && distance(move.from, move.to) == 2 * SIZE ? (move.from + move.to) / 2 : -1;
    if (kind == KING && distance(move.from, move.to) == 2) {
      // Castling: the rook jumps to the other side of the king
      const int corner = move.to > move.from ? move.from + 3 : move.from - 4;
      cells[(move.from + move.to) / 2] = cells[corner];
      cells[corner] = EMPTY;
    }

    cells[move.to] = cells[move.from];
    cells[move.from] = EMPTY;
    if (kind == PAWN && (row == 0 || row == SIZE - 1)) cells[move.to] = player == HUMAN ? QUEEN : -QUEEN;

    if (kind == KING) canCastle[player][LEFT] = canCastle[player][RIGHT] = false;
    for (int owner : {HUMAN, COMPUTER}) {
      const int left = owner == HUMAN ? SQUARES - SIZE : 0, right = left + SIZE - 1;
      if (move.from == left || move.to == left) canCastle[owner][LEFT] = false;
      if (move.from == right || move.to == right) canCastle[owner][RIGHT] = false;
    }
    player = 1 - player;
  }

  // Is the king of the next player attacked?
  constexpr bool isCheck() const { return isKingAttacked(player); }

  // 50 moves of each player without progress, or not enough pieces left to win
  constexpr bool isDraw() const {
    if (quietMoves >= 100) return true;
    int minors = 0;
    for (int square = 0; square < SQUARES; square++) {
      const int kind = kindAt(square);
      if (kind == PAWN || kind == ROOK || kind == QUEEN) return false;
      if (kind == KNIGHT || kind == BISHOP) minors++;
    }
    return minors <= 1;
  }

  // An easy opponent: half of the time it takes the best piece it can, otherwise it plays at random.
  // There must be a legal move.
  constexpr Move chooseMove(uint32_t randomNumber) const {
    const int VALUES[] = {0, 1, 3, 3, 5, 9, 0};
    const Moves moves = legalMoves();
    Move chosen = moves.list[randomNumber / 2 % moves.count];
    if (randomNumber % 2 == 0) return chosen;
    int best = 0;
    for (int i = 0; i < moves.count; i++) {
      const int value = VALUES[kindAt(moves.list[i].to)];
      if (value <= best) continue;
      best = value;
      chosen = moves.list[i];
    }
    return chosen;
  }

  // Next square of a set (one bit for each square), column by column. side: -1 = to the left, 1 = to the right.
  // Goes back to the other end after the last one. The set must not be empty.
  static constexpr int nextSquare(uint64_t set, int square, int side) {
    do {
      const int position = (square % SIZE * SIZE + square / SIZE + side + SQUARES) % SQUARES;
      square = position % SIZE * SIZE + position / SIZE;
    } while (!(set >> square & 1));
    return square;
  }

private:
  // As rows and columns: first the 4 directions of the rook, then those of the bishop
  static constexpr int DIRECTIONS[8][2] = {{0, 1}, {1, 0}, {0, -1}, {-1, 0}, {1, 1}, {1, -1}, {-1, -1}, {-1, 1}};
  static constexpr int JUMPS[8][2] = {{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};

  static constexpr int distance(int a, int b) { return a < b ? b - a : a - b; }
  static constexpr bool isInside(int row, int column) { return row >= 0 && row < SIZE && column >= 0 && column < SIZE; }

  constexpr bool isAttacked(int square, int attacker) const {
    const int row = square / SIZE, column = square % SIZE;
    const int pawnRow = row + (attacker == HUMAN ? 1 : -1);
    for (int side : {-1, 1}) {
      if (isInside(pawnRow, column + side) && isPiece(pawnRow * SIZE + column + side, attacker, PAWN)) return true;
    }
    for (int i = 0; i < 8; i++) {
      const int jumpRow = row + JUMPS[i][0], jumpColumn = column + JUMPS[i][1];
      if (isInside(jumpRow, jumpColumn) && isPiece(jumpRow * SIZE + jumpColumn, attacker, KNIGHT)) return true;
      // The first piece in each direction
      int y = row + DIRECTIONS[i][0], x = column + DIRECTIONS[i][1], steps = 1;
      while (isInside(y, x) && cells[y * SIZE + x] == EMPTY) {
        y += DIRECTIONS[i][0];
        x += DIRECTIONS[i][1];
        steps++;
      }
      if (!isInside(y, x) || !belongsTo(y * SIZE + x, attacker)) continue;
      const int kind = kindAt(y * SIZE + x);
      if (kind == QUEEN || kind == (i < 4 ? ROOK : BISHOP) || (kind == KING && steps == 1)) return true;
    }
    return false;
  }

  constexpr bool isPiece(int square, int owner, int kind) const { return belongsTo(square, owner) && kindAt(square) == kind; }

  constexpr bool isKingAttacked(int owner) const {
    for (int square = 0; square < SQUARES; square++) {
      if (isPiece(square, owner, KING)) return isAttacked(square, 1 - owner);
    }
    return false;
  }

  // Unless it leaves the king attacked
  constexpr void addMove(Moves &moves, int from, int to) const {
    const Move move = {(uint8_t)from, (uint8_t)to};
    Chess next = *this;
    next.play(move);
    if (!next.isKingAttacked(player)) moves.list[moves.count++] = move;
  }

  constexpr void addPawnMoves(Moves &moves, int from) const {
    const int forward = player == HUMAN ? -SIZE : SIZE, column = from % SIZE;
    if (cells[from + forward] == EMPTY) {
      addMove(moves, from, from + forward);
      if (from / SIZE == (player == HUMAN ? 6 : 1) && cells[from + 2 * forward] == EMPTY) addMove(moves, from, from + 2 * forward);
    }
    for (int side : {-1, 1}) {
      if (column + side < 0 || column + side >= SIZE) continue;
      const int to = from + forward + side;
      if (belongsTo(to, 1 - player) || to == passed) addMove(moves, from, to);
    }
  }

  // The king and the rook have not moved, nothing is between them, and no square on the way of the king is attacked
  constexpr void addCastling(Moves &moves, int from) const {
    if (isAttacked(from, 1 - player)) return;
    for (int side : {LEFT, RIGHT}) {
      if (!canCastle[player][side]) continue;
      const int step = side == LEFT ? -1 : 1, corner = side == LEFT ? from - 4 : from + 3;
      bool isFree = true;
      for (int square = from + step; square != corner; square += step) isFree &= cells[square] == EMPTY;
      if (isFree && !isAttacked(from + step, 1 - player)) addMove(moves, from, from + 2 * step);
    }
  }
};
