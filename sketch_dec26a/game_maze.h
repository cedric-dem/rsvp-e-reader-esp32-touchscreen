// Rules of the game Maze and its generator, without the display: go from the left side to the right side.
// There is exactly one path between two cells, as the maze is dug without ever joining two parts already dug.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Maze {
  static const int LEVELS = 4;
  static constexpr int SIZES[LEVELS] = {7, 11, 14, 22};  // cells on each side
  static const int MAX_SIZE = 22;

  enum Direction { RIGHT, DOWN, LEFT, UP, NOWHERE };
  enum Result { MOVED, STOPPED, SOLVED };

  int size;
  uint8_t exits[MAX_SIZE][MAX_SIZE] = {};  // one bit for each open direction
  bool visited[MAX_SIZE][MAX_SIZE] = {};   // by the player
  int startRow, endRow;  // in the first and the last column
  int column = 0, row;   // of the player
  int direction = NOWHERE;

  // The same seed gives the same maze
  constexpr Maze(int level = 0, uint32_t seed = 0)
      : size(SIZES[level]), startRow(0), endRow(0), row(0), randomState(seed) {
    dig();
    startRow = row = randomNumber(size);
    endRow = randomNumber(size);
    visited[row][column] = true;
  }

  constexpr bool isOpen(int x, int y, int side) const { return exits[y][x] >> side & 1; }
  constexpr bool isSolved() const { return column == size - 1 && row == endRow; }

  // Starts to run. Returns false if there is a wall.
  constexpr bool run(int side) {
    if (!isOpen(column, row, side)) return false;
    direction = side;
    return true;
  }

  // Moves by one cell. The player follows the corridor and its turns, up to the next choice, dead end, or the end.
  constexpr Result step() {
    column += DX[direction];
    row += DY[direction];
    visited[row][column] = true;
    const int back = opposite(direction);
    direction = NOWHERE;
    if (isSolved()) return SOLVED;
    int choices = 0, next = NOWHERE;
    for (int side = 0; side < 4; side++) {
      if (side == back || !isOpen(column, row, side)) continue;
      choices++;
      next = side;
    }
    if (choices != 1) return STOPPED;
    direction = next;
    return MOVED;
  }

private:
  static constexpr int DX[4] = {1, 0, -1, 0}, DY[4] = {0, 1, 0, -1};

  uint32_t randomState;

  static constexpr int opposite(int side) { return (side + 2) % 4; }

  // From 0 to count - 1
  constexpr int randomNumber(int count) {
    randomState = randomState * 1103515245u + 12345u;
    return (randomState >> 16) % count;
  }

  // Digs at random towards cells that are still closed, and goes back when there is none around
  constexpr void dig() {
    uint8_t path[MAX_SIZE * MAX_SIZE] = {};  // directions taken
    int length = 0, x = randomNumber(size), y = randomNumber(size);
    while (true) {
      int choices[4] = {}, count = 0;
      for (int side = 0; side < 4; side++) {
        const int nextX = x + DX[side], nextY = y + DY[side];
        if (nextX >= 0 && nextX < size && nextY >= 0 && nextY < size && exits[nextY][nextX] == 0) choices[count++] = side;
      }
      if (count > 0) {
        const int side = choices[randomNumber(count)];
        exits[y][x] |= 1 << side;
        x += DX[side];
        y += DY[side];
        exits[y][x] |= 1 << opposite(side);
        path[length++] = side;
      } else if (length > 0) {
        const int side = path[--length];
        x -= DX[side];
        y -= DY[side];
      } else {
        return;
      }
    }
  }
};
