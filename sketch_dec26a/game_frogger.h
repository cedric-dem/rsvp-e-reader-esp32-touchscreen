// Rules of the game Mole Rush, without the display: a mole goes as far as possible
// through an endless garden full of lawnmowers.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct MoleRush {
  static const int COLUMNS = 9, ROWS = 9;  // on the screen
  static const int CELL = 17;              // in pixels
  static const int SIZE = COLUMNS * CELL;
  static const int MOLE = 13;    // drawn size
  static const int MARGIN = 3;   // on each side of the mole in its cell, for the collisions
  static const int LIVES = 3;
  static const int UNIT = 256;   // speeds and positions are in 1/256 of a pixel
  static const int STEP_MS = 10;
  static const int FASTEST = 150;  // percent: the new mowers are 1% faster every 2 rows, up to this speed

  // The garden scrolls when the mole goes above this row, so it can only go back by this number of rows
  static const int FRONT = 3;
  static const int MAX_DANGERS = FRONT;  // rows with mowers in a row: a safe one always stays within reach

  // The mowers of a row have the same size and speed. A row without mowers is safe.
  struct Lane {
    int count = 0, length = 0, distance = 0;  // in pixels, distance between the left sides of two mowers
    int speed = 0;                            // for each step, negative = to the left
    int offset = 0;                           // of the mowers, from 0 to loop() - 1 pixel

    constexpr int loop() const { return count * distance; }  // a mower comes back after this distance

    // Left side of a mower, in pixels. It can be partly or fully outside of the board.
    constexpr int mowerLeft(int i) const { return (offset / UNIT + i * distance) % loop() - length; }
  };

  enum Result { MOVED, HIT };

  Lane lanes[ROWS] = {};  // from the bottom to the top of the screen
  int column = COLUMNS / 2, row = FRONT;
  int score = 0;  // rows travelled
  int lives = LIVES;

  // The same seed gives the same garden
  constexpr MoleRush(uint32_t seed = 0) : randomState(seed) {
    for (int i = FRONT + 1; i < ROWS; i++) lanes[i] = newLane();
  }

  // (1, 0) = right, (0, 1) = down. Returns false at the edge of the board.
  constexpr bool hop(int dx, int dy) {
    if (column + dx < 0 || column + dx >= COLUMNS || row - dy < 0) return false;
    column += dx;
    row -= dy;
    if (row > FRONT) {
      row = FRONT;
      score++;
      for (int i = 0; i < ROWS - 1; i++) lanes[i] = lanes[i + 1];
      lanes[ROWS - 1] = newLane();
    }
    return true;
  }

  // After HIT, goToSafety() must be called, unless no life is left
  constexpr Result step() {
    for (Lane &lane : lanes) {
      if (lane.count == 0) continue;
      const int loop = lane.loop() * UNIT;
      lane.offset = (lane.offset + lane.speed + loop) % loop;
    }
    if (!isHit()) return MOVED;
    lives--;
    return HIT;
  }

  // To the last safe row
  constexpr void goToSafety() {
    column = COLUMNS / 2;
    row = FRONT;
    while (row > 0 && lanes[row].count > 0) row--;
  }

  constexpr bool isHit() const {
    const Lane &lane = lanes[row];
    const int left = column * CELL + MARGIN, right = (column + 1) * CELL - MARGIN;
    for (int i = 0; i < lane.count; i++) {
      const int mower = lane.mowerLeft(i);
      if (mower < right && mower + lane.length > left) return true;
    }
    return false;
  }

private:
  uint32_t randomState;
  int dangers = 0;  // rows with mowers since the last safe one

  // From 0 to count - 1
  constexpr int randomNumber(int count) {
    randomState = randomState * 1103515245u + 12345u;
    return (randomState >> 16) % count;
  }

  constexpr Lane newLane() {
    Lane lane;
    if (dangers == MAX_DANGERS || randomNumber(5) == 0) {
      dangers = 0;
      return lane;
    }
    dangers++;
    lane.length = 18 + randomNumber(27);
    lane.distance = lane.length + 50 + randomNumber(20);
    // Enough mowers for each one to be outside of the board when it comes back on the other side
    while (lane.loop() < SIZE + lane.length) lane.count++;
    const int percent = 100 + score / 2 < FASTEST ? 100 + score / 2 : FASTEST;
    lane.speed = (45 + randomNumber(50)) * percent / 100;
    if (randomNumber(2) == 0) lane.speed = -lane.speed;
    lane.offset = randomNumber(lane.loop()) * UNIT;
    return lane;
  }
};
