// Rules of the game Paint Run, without the display: a drop of paint must cover the floor of a maze,
// while sponges try to catch it. A bucket stops the sponges for a moment.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct PaintRun {
  static const int SIZE = 13;  // cells on each side of the maze, with its walls
  static const int CELL = 12;  // in pixels
  // The crossings are the cells with two odd coordinates. The corridors between them are one cell long.
  static const int CROSSINGS = SIZE / 2;  // on each side
  static const int MAX_SPONGES = 3;
  static const int LIVES = 3;
  static const int TOUCH = 8;  // distance in pixels

  // Speeds are in 1/256 of a pixel for each step
  static const int CELL_LENGTH = CELL * 256;
  static const int STEP_MS = 10;
  static const int DROP_SPEED = 115;
  static const int SLOWEST = 75, FASTEST = 105, FASTER = 6;  // of the sponges, FASTER is added for each maze
  static const int STOP_STEPS = 400;                         // effect of a bucket

  enum Floor : uint8_t { WALL, CLEAN, BUCKET, PAINTED };
  enum Result { MOVED, CAUGHT, CLEARED };

  // Something that goes from the center of a cell to the next one
  struct Mover {
    int column = 0, row = 0;
    int dx = 0, dy = 0;  // (1, 0) = right, (0, 1) = down, (0, 0) = stopped
    int progress = 0;    // from 0 to CELL_LENGTH - 1, towards the next cell

    // Top left corner of its cell, in pixels
    constexpr int left() const { return column * CELL + dx * progress / 256; }
    constexpr int top() const { return row * CELL + dy * progress / 256; }
  };

  Floor cells[SIZE][SIZE] = {};
  int cleanCells = 0;  // left to paint
  Mover drop;
  Mover sponges[MAX_SPONGES];
  int wantedDx = 0, wantedDy = 0;  // direction to take as soon as possible
  int stopSteps = 0;               // left before the sponges move again
  int maze = 0;                    // number of mazes already painted
  int score = 0;                   // cells painted
  int lives = LIVES;

  // The same seed gives the same mazes
  constexpr PaintRun(uint32_t seed = 0) : randomState(seed) {
    buildMaze();
    goToStart();
  }

  constexpr int spongeCount() const { return maze == 0 ? MAX_SPONGES - 1 : MAX_SPONGES; }
  constexpr bool isOpen(int column, int row) const { return cells[row][column] != WALL; }

  constexpr void turn(int dx, int dy) {
    wantedDx = dx;
    wantedDy = dy;
    // A half-turn doesn't wait for the next cell
    if (drop.progress > 0 && dx == -drop.dx && dy == -drop.dy) {
      drop.column += drop.dx;
      drop.row += drop.dy;
      drop.dx = dx;
      drop.dy = dy;
      drop.progress = CELL_LENGTH - drop.progress;
    }
  }

  // After CAUGHT, goToStart() must be called, unless no life is left.
  // After CLEARED, a new maze is ready, with everyone at the start.
  constexpr Result step() {
    if (drop.progress == 0) steerDrop();
    if (move(drop, DROP_SPEED)) {
      paint();
      if (cleanCells == 0) {
        maze++;
        buildMaze();
        goToStart();
        return CLEARED;
      }
    }

    if (stopSteps > 0) {
      stopSteps--;
      return MOVED;  // the stopped sponges are harmless
    }
    const int speed = SLOWEST + FASTER * maze < FASTEST ? SLOWEST + FASTER * maze : FASTEST;
    for (int i = 0; i < spongeCount(); i++) {
      Mover &sponge = sponges[i];
      if (sponge.progress == 0 && sponge.dx == 0 && sponge.dy == 0) steerSponge(i);
      if (move(sponge, speed)) steerSponge(i);
      if (distance(sponge.left(), drop.left()) + distance(sponge.top(), drop.top()) < TOUCH) {
        lives--;
        return CAUGHT;
      }
    }
    return MOVED;
  }

  // The drop starts at the bottom, the sponges at the top. The paint stays.
  constexpr void goToStart() {
    drop = Mover();
    drop.column = SIZE / 2 - 1;
    drop.row = SIZE - 2;
    const int columns[MAX_SPONGES] = {1, SIZE - 2, SIZE / 2 + 1};
    for (int i = 0; i < MAX_SPONGES; i++) {
      sponges[i] = Mover();
      sponges[i].column = columns[i];
      sponges[i].row = 1;
    }
    wantedDx = wantedDy = 0;
    stopSteps = 0;
    paint();
  }

private:
  static constexpr int DIRECTIONS[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
  static constexpr int CHASES[MAX_SPONGES] = {75, 35, 55};  // percent of the turns towards the drop, the others are random

  uint32_t randomState;

  static constexpr int distance(int a, int b) { return a < b ? b - a : a - b; }

  // From 0 to count - 1
  constexpr int randomNumber(int count) {
    randomState = randomState * 1103515245u + 12345u;
    return (randomState >> 16) % count;
  }

  constexpr void paint() {
    Floor &cell = cells[drop.row][drop.column];
    if (cell == PAINTED) return;
    if (cell == BUCKET) stopSteps = STOP_STEPS;
    cell = PAINTED;
    cleanCells--;
    score++;
  }

  // Returns true when it reaches a new cell
  constexpr bool move(Mover &mover, int speed) {
    if (mover.dx == 0 && mover.dy == 0) return false;
    mover.progress += speed;
    if (mover.progress < CELL_LENGTH) return false;
    mover.progress = 0;
    mover.column += mover.dx;
    mover.row += mover.dy;
    return true;
  }

  constexpr void steerDrop() {
    if (isOpen(drop.column + wantedDx, drop.row + wantedDy)) {
      drop.dx = wantedDx;
      drop.dy = wantedDy;
    } else if (!isOpen(drop.column + drop.dx, drop.row + drop.dy)) {
      drop.dx = drop.dy = 0;
    }
  }

  // The sponges never make a half-turn, which is always possible as there are no dead ends
  constexpr void steerSponge(int index) {
    Mover &sponge = sponges[index];
    const bool chases = randomNumber(100) < CHASES[index];
    int bestDx = 0, bestDy = 0, best = 1000;
    for (const auto &direction : DIRECTIONS) {
      const int dx = direction[0], dy = direction[1];
      const bool halfTurn = (dx != 0 || dy != 0) && dx == -sponge.dx && dy == -sponge.dy;
      if (halfTurn || !isOpen(sponge.column + dx, sponge.row + dy)) continue;
      const int rank = chases ? distance(sponge.column + dx, drop.column) + distance(sponge.row + dy, drop.row) : randomNumber(100);
      if (rank < best) {
        best = rank;
        bestDx = dx;
        bestDy = dy;
      }
    }
    sponge.dx = bestDx;
    sponge.dy = bestDy;
  }

  // Opens the wall between a crossing and one of its neighbors, chosen at random among those that are
  // still walls ("visit" = false) or not visited yet ("visit" = true). Returns its direction, or -1 if there is none.
  constexpr int openWall(int column, int row, bool visit) {
    int choices[4] = {}, count = 0;
    for (int i = 0; i < 4; i++) {
      const int nextColumn = column + 2 * DIRECTIONS[i][0], nextRow = row + 2 * DIRECTIONS[i][1];
      if (nextColumn < 0 || nextColumn >= SIZE || nextRow < 0 || nextRow >= SIZE) continue;
      const bool possible = visit ? !isOpen(nextColumn, nextRow) : !isOpen(column + DIRECTIONS[i][0], row + DIRECTIONS[i][1]);
      if (possible) choices[count++] = i;
    }
    if (count == 0) return -1;
    const int chosen = choices[randomNumber(count)];
    cells[row + DIRECTIONS[chosen][1]][column + DIRECTIONS[chosen][0]] = CLEAN;
    return chosen;
  }

  constexpr void buildMaze() {
    for (auto &row : cells) {
      for (Floor &cell : row) cell = WALL;
    }

    // Digs from crossing to crossing, and goes back when there is nowhere to go
    int path[CROSSINGS * CROSSINGS] = {}, length = 1;  // directions taken; the first one is not used
    int column = 1, row = 1;
    cells[row][column] = CLEAN;
    while (length > 0) {
      const int direction = openWall(column, row, true);
      if (direction >= 0) {
        column += 2 * DIRECTIONS[direction][0];
        row += 2 * DIRECTIONS[direction][1];
        cells[row][column] = CLEAN;
        path[length++] = direction;
      } else if (--length > 0) {
        column -= 2 * DIRECTIONS[path[length]][0];
        row -= 2 * DIRECTIONS[path[length]][1];
      }
    }

    // Opens the dead ends, so that there is always a way to escape
    for (row = 1; row < SIZE; row += 2) {
      for (column = 1; column < SIZE; column += 2) {
        int exits = 0;
        for (const auto &direction : DIRECTIONS) exits += isOpen(column + direction[0], row + direction[1]);
        if (exits == 1) openWall(column, row, false);
      }
    }

    cells[SIZE - 2][1] = cells[SIZE - 2][SIZE - 2] = BUCKET;
    cleanCells = 0;
    for (const auto &line : cells) {
      for (Floor cell : line) cleanCells += cell != WALL;
    }
  }
};
