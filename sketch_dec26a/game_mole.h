// Rules of the game Mole Rush, without the display: a mole crosses a garden full of lawnmowers,
// takes the snack on the other side and brings it back to its burrow.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct MoleRush {
  static const int COLUMNS = 9, ROWS = 9;  // row 0 = the snack, last row = the burrow
  static const int CELL = 17;              // in pixels
  static const int SIZE = COLUMNS * CELL;
  static const int MOLE = 13;    // drawn size
  static const int MARGIN = 3;   // on each side of the mole in its cell, for the collisions
  static const int LIVES = 3;
  static const int UNIT = 256;   // speeds and positions are in 1/256 of a pixel
  static const int STEP_MS = 10;
  static const int FASTER = 6, FASTEST = 160;  // percent: added to the speed for each snack, and maximum

  // The mowers of a row have the same size and speed. A row without mowers is safe.
  struct Lane {
    int count, length, distance;  // in pixels, distance between the left sides of two mowers
    int speed;                    // for each step, negative = to the left
    constexpr int loop() const { return count * distance; }  // a mower comes back after this distance
  };
  static constexpr Lane LANES[ROWS] = {
    {}, {2, 30, 94, -97}, {3, 18, 66, 72}, {2, 44, 104, -56}, {}, {3, 18, 78, 92}, {3, 30, 90, -67}, {3, 18, 62, 51}, {}};

  enum Result { MOVED, SCORED, HIT };

  int offsets[ROWS] = {};  // of the mowers, from 0 to loop() - 1 pixel
  int column = COLUMNS / 2, row = ROWS - 1;
  int snack = 0;  // column
  bool carrying = false;
  int score = 0;
  int lives = LIVES;

  constexpr MoleRush(int snackColumn = 0) : snack(snackColumn) {}

  // Left side of a mower, in pixels. It can be partly or fully outside of the board.
  constexpr int mowerLeft(int lane, int i) const {
    const Lane &mowers = LANES[lane];
    return (offsets[lane] / UNIT + i * mowers.distance) % mowers.loop() - mowers.length;
  }

  // (1, 0) = right, (0, 1) = down. Returns false at the edge of the board.
  constexpr bool hop(int dx, int dy) {
    if (column + dx < 0 || column + dx >= COLUMNS || row + dy < 0 || row + dy >= ROWS) return false;
    column += dx;
    row += dy;
    return true;
  }

  // "nextSnack" is the column of the next snack, only used after SCORED.
  // After HIT, goHome() must be called, unless no life is left.
  constexpr Result step(int nextSnack) {
    const int faster = 100 + FASTER * score;
    const int percent = faster < FASTEST ? faster : FASTEST;
    for (int lane = 0; lane < ROWS; lane++) {
      if (LANES[lane].count == 0) continue;
      const int loop = LANES[lane].loop() * UNIT;
      offsets[lane] = (offsets[lane] + LANES[lane].speed * percent / 100 + loop) % loop;
    }
    if (isHit()) {
      lives--;
      return HIT;
    }
    if (row == 0 && column == snack) carrying = true;
    if (row == ROWS - 1 && carrying) {
      carrying = false;
      snack = nextSnack;
      score++;
      return SCORED;
    }
    return MOVED;
  }

  // The snack goes back to its place
  constexpr void goHome() {
    column = COLUMNS / 2;
    row = ROWS - 1;
    carrying = false;
  }

  constexpr bool isHit() const {
    const int left = column * CELL + MARGIN, right = (column + 1) * CELL - MARGIN;
    for (int i = 0; i < LANES[row].count; i++) {
      const int mower = mowerLeft(row, i);
      if (mower < right && mower + LANES[row].length > left) return true;
    }
    return false;
  }

  // A mower must be outside of the board when it comes back on the other side
  static constexpr bool lanesAreValid() {
    for (const Lane &lane : LANES) {
      if (lane.count > 0 && lane.loop() < SIZE + lane.length) return false;
    }
    return true;
  }
};
static_assert(MoleRush::lanesAreValid());
