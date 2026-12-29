// Rules of the game 2048, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Game2048 {
  static const int SIZE = 4;
  static const int WINNING_TILE = 11;  // 2^11 = 2048

  uint8_t cells[SIZE][SIZE] = {};  // [row][column]: 0 = empty, 1 = "2", 2 = "4", 3 = "8"...
  uint32_t score = 0;

  // Slides all the tiles in a direction: (1, 0) = right, (0, 1) = down.
  // Returns false if nothing has moved.
  constexpr bool move(int dx, int dy) {
    bool moved = false;
    for (int line = 0; line < SIZE; line++) {
      int count = 0;          // tiles already placed in this line
      bool canMerge = false;  // whether the last one can still be merged: only once per move
      for (int i = 0; i < SIZE; i++) {
        uint8_t &from = cell(line, i, dx, dy);
        const uint8_t tile = from;
        if (tile == 0) continue;
        from = 0;
        if (canMerge && cell(line, count - 1, dx, dy) == tile) {
          cell(line, count - 1, dx, dy) = tile + 1;
          score += (uint32_t)1 << (tile + 1);
          canMerge = false;
          moved = true;
        } else {
          cell(line, count, dx, dy) = tile;
          if (count != i) moved = true;
          count++;
          canMerge = true;
        }
      }
    }
    return moved;
  }

  constexpr bool canMove() const {
    for (int row = 0; row < SIZE; row++) {
      for (int column = 0; column < SIZE; column++) {
        const uint8_t tile = cells[row][column];
        if (tile == 0) return true;
        if (column + 1 < SIZE && cells[row][column + 1] == tile) return true;
        if (row + 1 < SIZE && cells[row + 1][column] == tile) return true;
      }
    }
    return false;
  }

  constexpr bool hasWon() const {
    for (const auto &row : cells) {
      for (uint8_t tile : row) {
        if (tile >= WINNING_TILE) return true;
      }
    }
    return false;
  }

  constexpr int emptyCount() const {
    int count = 0;
    for (const auto &row : cells) {
      for (uint8_t tile : row) count += tile == 0;
    }
    return count;
  }

  // Puts a tile in an empty cell; "position" is from 0 to emptyCount() - 1
  constexpr void addTile(int position, uint8_t tile) {
    for (auto &row : cells) {
      for (uint8_t &current : row) {
        if (current == 0 && position-- == 0) {
          current = tile;
          return;
        }
      }
    }
  }

private:
  // Cell number "i" of a line, counted from the side that the tiles move to
  constexpr uint8_t &cell(int line, int i, int dx, int dy) {
    const int position = dx + dy > 0 ? SIZE - 1 - i : i;
    return dx != 0 ? cells[line][position] : cells[position][line];
  }
};
