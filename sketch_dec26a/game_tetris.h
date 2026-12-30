// Rules of the game Stone Drop, without the display: blocks of stones fall, and a full row breaks.
// The stones above it then fall one by one into the holes, which can fill other rows.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>
#include <initializer_list>

struct StoneDrop {
  static const int COLUMNS = 8, ROWS = 13;
  static const int BOX = 4;  // a block fits in a square of this size
  static const int BLOCKS = 7;
  static const int SLOWEST_MS = 800, FASTEST_MS = 250, FASTER_MS = 50;  // time to fall by one row, FASTER_MS is removed at each level
  static const int DROP_MS = 25;                                        // same, during a fast descent
  static const int ROWS_PER_LEVEL = 8;

  // One bit for each cell of the box, from the top left one (1) to the bottom right one (32768)
  static constexpr int SHAPES[BLOCKS] = {
    0b0000000011110000,  // I (line)
    0b0000000001100110,  // O (square)
    0b0000000011100100,  // T
    0b0000000001101100,  // S
    0b0000000011000110,  // Z
    0b0000000011100010,  // J
    0b0000000011101000,  // L
  };
  static constexpr int CHANCES[BLOCKS] = {14, 14, 14, 14, 14, 15, 15};  // percent

  enum Result { MOVED, LANDED, BREAKING, LOST };

  uint8_t cells[ROWS][COLUMNS] = {};  // 0 = empty, otherwise the kind of block + 1
  int kind = 0, shape = 0;            // of the falling block
  int column = 0, row = 0;            // of its box, which can be partly outside of the board
  int nextKind = 0;
  bool dropping = false;
  int brokenRows = 0;
  int chain = 0;  // number of times that rows broke since the block landed
  int score = 0;

  constexpr StoneDrop(uint32_t seed = 0) : randomState(seed) {
    nextKind = randomKind();
    startBlock();
  }

  static constexpr bool hasStone(int shape, int x, int y) { return shape >> (y * BOX + x) & 1; }

  constexpr int fallMs() const {
    if (dropping) return DROP_MS;
    const int ms = SLOWEST_MS - FASTER_MS * (brokenRows / ROWS_PER_LEVEL);
    return ms > FASTEST_MS ? ms : FASTEST_MS;
  }

  // -1 = left, 1 = right. Returns false if something is in the way.
  constexpr bool moveBlock(int side) {
    if (!fits(shape, column + side, row)) return false;
    column += side;
    return true;
  }

  // A quarter turn clockwise. Near a wall or a stone, the block can move by one or two columns to have enough room.
  constexpr bool rotate() {
    if (kind == SQUARE) return false;
    // The line turns in the whole box, the others in the 3 x 3 cells at its top right
    const int size = kind == LINE ? BOX : BOX - 1, left = BOX - size;
    int turned = 0;
    for (int y = 0; y < size; y++) {
      for (int x = 0; x < size; x++) {
        if (hasStone(shape, left + x, y)) turned |= 1 << (x * BOX + left + size - 1 - y);
      }
    }
    // Or down by one row, at the top of the board
    for (int down : {0, 1}) {
      for (int shift : {0, -1, 1, -2, 2}) {
        if (!fits(turned, column + shift, row + down)) continue;
        shape = turned;
        column += shift;
        row += down;
        return true;
      }
    }
    return false;
  }

  // Fast descent, until the block lands
  constexpr void drop() { dropping = true; }

  // Row of the box if the block fell straight down
  constexpr int landingRow() const {
    int landing = row;
    while (fits(shape, column, landing + 1)) landing++;
    return landing;
  }

  // Moves the block down by one row. After BREAKING, breakRows() must be called until it returns another result.
  constexpr Result fall() {
    if (fits(shape, column, row + 1)) {
      row++;
      return MOVED;
    }
    for (int y = 0; y < BOX; y++) {
      for (int x = 0; x < BOX; x++) {
        if (hasStone(shape, x, y)) cells[row + y][column + x] = kind + 1;
      }
    }
    dropping = false;
    shape = 0;
    chain = 0;
    return finishTurn();
  }

  constexpr bool isFull(int y) const {
    for (uint8_t cell : cells[y]) {
      if (cell == 0) return false;
    }
    return true;
  }

  // Removes the full rows, then lets the stones above them fall into the holes
  constexpr Result breakRows() {
    int count = 0, lowest = 0;
    for (int y = 0; y < ROWS; y++) {
      if (!isFull(y)) continue;
      for (uint8_t &cell : cells[y]) cell = 0;
      count++;
      lowest = y;
    }
    chain++;
    brokenRows += count;
    score += 10 * count * count * chain;
    for (int x = 0; x < COLUMNS; x++) {
      // Down to the first stone under the broken rows
      int free = lowest;
      while (free + 1 < ROWS && cells[free + 1][x] == 0) free++;
      for (int y = free; y >= 0; y--) {
        if (cells[y][x] == 0) continue;
        const uint8_t stone = cells[y][x];
        cells[y][x] = 0;
        cells[free--][x] = stone;
      }
    }
    return finishTurn();
  }

private:
  static const int LINE = 0, SQUARE = 1;  // positions in SHAPES

  uint32_t randomState;

  constexpr int randomKind() {
    randomState = randomState * 1103515245u + 12345u;
    int chance = (randomState >> 16) % 100, result = 0;
    while (chance >= CHANCES[result]) chance -= CHANCES[result++];
    return result;
  }

  constexpr bool fits(int newShape, int newColumn, int newRow) const {
    for (int y = 0; y < BOX; y++) {
      for (int x = 0; x < BOX; x++) {
        if (!hasStone(newShape, x, y)) continue;
        const int cellColumn = newColumn + x, cellRow = newRow + y;
        if (cellColumn < 0 || cellColumn >= COLUMNS || cellRow < 0 || cellRow >= ROWS || cells[cellRow][cellColumn] != 0) return false;
      }
    }
    return true;
  }

  // The next block starts at the top, in the middle. Returns false if there is no room for it.
  constexpr bool startBlock() {
    kind = nextKind;
    nextKind = randomKind();
    shape = SHAPES[kind];
    column = (COLUMNS - BOX) / 2;
    row = (shape & 0b1111) != 0 ? 0 : -1;  // the first row of the box can be empty
    return fits(shape, column, row);
  }

  constexpr Result finishTurn() {
    for (int y = 0; y < ROWS; y++) {
      if (isFull(y)) return BREAKING;
    }
    return startBlock() ? LANDED : LOST;
  }
};
