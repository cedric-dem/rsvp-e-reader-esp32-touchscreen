// Rules of the game Connect 4 and its computer player, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Connect4 {
  static const int COLUMNS = 7, ROWS = 6;
  static const int HUMAN = 0, COMPUTER = 1;
  static const int DEPTH = 6;  // moves that the computer looks ahead: higher = stronger and slower

  // The discs of each player, 1 bit per cell. Each column takes ROWS + 1 bits, from the bottom to the top:
  // the last one is always 0, so that lines cannot continue in the next column.
  uint64_t discs[2] = {};
  int count = 0;       // discs on the board
  int player = HUMAN;  // the next one to play

  constexpr Connect4(int firstPlayer = HUMAN) : player(firstPlayer) {}

  static constexpr uint64_t cellBit(int column, int row) { return (uint64_t)1 << (column * (ROWS + 1) + row); }

  constexpr bool canPlay(int column) const { return !((discs[0] | discs[1]) & cellBit(column, ROWS - 1)); }

  // Row where a disc would land, from 0 (bottom) to ROWS - 1. The column must not be full.
  constexpr int landingRow(int column) const {
    int row = 0;
    while ((discs[0] | discs[1]) & cellBit(column, row)) row++;
    return row;
  }

  constexpr void play(int column) {
    const uint64_t all = discs[0] | discs[1];
    discs[player] |= (all + cellBit(column, 0)) & (cellBit(column, 0) * FULL_COLUMN);  // the addition finds the first empty cell
    player = 1 - player;
    count++;
  }

  // Cells that are part of a line of 4 or more; 0 if there is none
  constexpr uint64_t winningCells(int who) const {
    uint64_t result = 0;
    for (int step : STEPS) {
      const uint64_t pairs = discs[who] & (discs[who] >> step);
      const uint64_t starts = pairs & (pairs >> 2 * step);
      result |= starts | starts << step | starts << 2 * step | starts << 3 * step;
    }
    return result;
  }

  constexpr bool hasWon(int who) const { return winningCells(who) != 0; }
  constexpr bool isFull() const { return count == COLUMNS * ROWS; }

  // Best column for the next player. "number" is random, to choose between equivalent moves.
  constexpr int chooseColumn(uint32_t number) const {
    int best = -INFINITE, tied[COLUMNS] = {}, tiedCount = 0;
    for (int column : ORDER) {
      if (!canPlay(column)) continue;
      Connect4 next = *this;
      next.play(column);
      const int value = next.hasWon(player) ? VICTORY - count : -next.search(DEPTH - 1, -INFINITE, 1 - best);
      if (value > best) {
        best = value;
        tiedCount = 0;
      }
      if (value == best) tied[tiedCount++] = column;
    }
    return tied[number % tiedCount];
  }

private:
  static const int VICTORY = 1000, INFINITE = 10000;
  static constexpr uint64_t FULL_COLUMN = (1 << ROWS) - 1;
  static constexpr uint64_t BOTTOM = 0x40810204081;  // the lowest cell of each column
  static constexpr uint64_t BOARD = BOTTOM * FULL_COLUMN;
  static constexpr int STEPS[4] = {1, ROWS, ROWS + 1, ROWS + 2};  // vertical, diagonal, horizontal, other diagonal
  static constexpr int ORDER[COLUMNS] = {3, 2, 4, 1, 5, 0, 6};    // the best columns are often in the middle

  // Empty cells that would complete a line of 4
  constexpr uint64_t threats(int who) const {
    const uint64_t own = discs[who];
    uint64_t result = 0;
    for (int step : STEPS) {
      const uint64_t after = own << step & own << 2 * step, before = own >> step & own >> 2 * step;
      result |= after & (own << 3 * step | own >> step);
      result |= before & (own >> 3 * step | own << step);
    }
    return result & BOARD & ~(discs[0] | discs[1]);
  }

  // Value of the position for the next player: positive if it is good (negamax with alpha-beta pruning)
  constexpr int search(int depth, int alpha, int beta) const {
    if (isFull()) return 0;
    const uint64_t playable = ((discs[0] | discs[1]) + BOTTOM) & BOARD;
    const uint64_t own = threats(player);
    if (own & playable) return VICTORY - count;  // the sooner, the better
    if (depth == 0) {
      const uint64_t middle = cellBit(COLUMNS / 2, 0) * FULL_COLUMN;
      return 4 * (__builtin_popcountll(own) - __builtin_popcountll(threats(1 - player)))
             + __builtin_popcountll(discs[player] & middle) - __builtin_popcountll(discs[1 - player] & middle);
    }
    int best = -INFINITE;
    for (int column : ORDER) {
      if (!canPlay(column)) continue;
      Connect4 next = *this;
      next.play(column);
      const int value = -next.search(depth - 1, -beta, -alpha);
      if (value > best) best = value;
      if (best > alpha) alpha = best;
      if (alpha >= beta) break;
    }
    return best;
  }
};
