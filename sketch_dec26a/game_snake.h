// Rules of the game Snake, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct SnakeGame {
  static const int SIZE = 13;  // cells on each side of the board
  static const int CELLS = SIZE * SIZE;
  static const int START_LENGTH = 3;

  enum Result { MOVED, ATE, DIED };

  uint8_t body[CELLS] = {};  // cells (row * SIZE + column) from the head to the tail
  int length = 0;
  int dx = 1, dy = 0;  // direction: (1, 0) = right, (0, 1) = down
  int food = -1;       // cell, or -1 if there is none

  // The snake starts in the middle, towards the right
  constexpr SnakeGame() {
    for (; length < START_LENGTH; length++) body[length] = CELLS / 2 - length;
  }

  constexpr int score() const { return length - START_LENGTH; }
  constexpr bool hasWon() const { return length == CELLS; }  // no room left

  // Returns false if this changes nothing: same direction, or half-turn
  constexpr bool turn(int newDx, int newDy) {
    if (newDx == dx && newDy == dy) return false;
    // Compared with the body rather than the direction, which can change twice before a move
    if (body[0] + newDy * SIZE + newDx == body[1]) return false;
    dx = newDx;
    dy = newDy;
    return true;
  }

  // Moves by one cell. After ATE, new food must be placed.
  constexpr Result move() {
    const int column = body[0] % SIZE + dx, row = body[0] / SIZE + dy;
    if (column < 0 || column >= SIZE || row < 0 || row >= SIZE) return DIED;
    const int head = row * SIZE + column;
    const bool eats = head == food;
    // The end of the tail moves away at the same time, unless the snake grows
    for (int i = 0; i < length - (eats ? 0 : 1); i++) {
      if (body[i] == head) return DIED;
    }
    if (eats) {
      length++;
      food = -1;
    }
    for (int i = length - 1; i > 0; i--) body[i] = body[i - 1];
    body[0] = head;
    return eats ? ATE : MOVED;
  }

  // "position" counts the free cells, from 0 to CELLS - length - 1
  constexpr void placeFood(int position) {
    food = -1;
    for (int cell = 0; cell < CELLS; cell++) {
      bool isFree = true;
      for (int i = 0; i < length; i++) isFree &= body[i] != cell;
      if (isFree && position-- == 0) {
        food = cell;
        return;
      }
    }
  }
};
