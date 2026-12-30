// Rules of the game Starfall, without the display: a cannon that fires on its own protects the ground from meteors.
// A big meteor breaks into two small ones. A star gives a wider shot to the cannon that catches it.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Starfall {
  // Sizes in pixels, positions from the top left corner of the board
  static const int SIZE = 156;  // each side of the board
  static const int COLUMNS = 6, COLUMN_WIDTH = SIZE / COLUMNS;  // everything falls in the middle of a column
  static const int GROUND = SIZE - 4;
  static const int CANNON_WIDTH = 18, CANNON_HEIGHT = 12, CANNON_TOP = GROUND - CANNON_HEIGHT;
  static const int SHOT_WIDTH = 2, SHOT_HEIGHT = 6;
  static const int LIVES = 3;

  // Speeds are in 1/256 of a pixel for each step
  static const int UNIT = 256;
  static const int STEP_MS = 10;
  static const int CANNON_SPEED = 4 * UNIT, SHOT_SPEED = 2 * UNIT, SLIDE_SPEED = 100;  // SLIDE_SPEED = to change column after a break
  static const int SHOT_STEPS = 30;       // between two shots
  static const int WIDE_STEPS = 800;      // effect of a star
  static const int METEORS_PER_LEVEL = 10;

  enum Kind : uint8_t { NONE, SMALL, BIG, STAR };
  static constexpr int RADIUS[] = {0, 5, 9, 5};
  static constexpr int POINTS[] = {0, 2, 3, 5};  // when destroyed, or caught for a star

  enum Result { MOVED, LANDED };

  struct Falling {
    Kind kind = NONE;
    int column = 0;
    int x = 0, y = 0;  // center, in 1/UNIT
    int speed = 0;
    int hits = 0;      // left before it is destroyed
  };
  struct Shot {
    bool active = false;
    int x = 0, y = 0;  // center of its top side, in pixels for x and in 1/UNIT for y
  };

  static const int MAX_FALLING = 20, MAX_SHOTS = 12;
  Falling falling[MAX_FALLING];
  Shot shots[MAX_SHOTS];
  int column = COLUMNS / 2;           // the cannon slides to this column
  int x = columnCenter(column) * UNIT;  // center of the cannon, in 1/UNIT
  int wideSteps = 0;                  // left before the end of the wide shot
  int meteors = 0;                    // sent since the start
  int score = 0;
  int lives = LIVES;

  constexpr Starfall(uint32_t seed = 0) : randomState(seed) {}

  static constexpr int columnCenter(int column) { return column * COLUMN_WIDTH + COLUMN_WIDTH / 2; }
  constexpr int cannonX() const { return x / UNIT; }

  // -1 = left, 1 = right. Several swipes add up.
  constexpr void moveCannon(int side) { column = clamp(column + side, 0, COLUMNS - 1); }

  // After LANDED, clearSky() must be called, unless no life is left
  constexpr Result step() {
    x += clamp(columnCenter(column) * UNIT - x, -CANNON_SPEED, CANNON_SPEED);
    if (wideSteps > 0) wideSteps--;
    if (--stepsToShot <= 0) {
      stepsToShot = SHOT_STEPS;
      fire(cannonX());
      if (wideSteps > 0) {
        fire(cannonX() - COLUMN_WIDTH);
        fire(cannonX() + COLUMN_WIDTH);
      }
    }
    if (--stepsToFall <= 0) {
      stepsToFall = clamp(210 - 12 * level(), 100, 210);
      sendNext();
    }

    for (Shot &shot : shots) {
      if (!shot.active) continue;
      shot.y -= SHOT_SPEED;
      if (shot.y < 0) shot.active = false;
      else touchMeteors(shot);
    }

    for (Falling &object : falling) {
      if (object.kind == NONE) continue;
      object.y += object.speed;
      object.x += clamp(columnCenter(object.column) * UNIT - object.x, -SLIDE_SPEED, SLIDE_SPEED);
      const int bottom = object.y / UNIT + RADIUS[object.kind];
      if (object.kind == STAR) {
        const int distance = object.x / UNIT - cannonX(), reach = CANNON_WIDTH / 2 + RADIUS[STAR];
        if (bottom >= CANNON_TOP && distance > -reach && distance < reach) {
          score += POINTS[STAR];
          wideSteps = WIDE_STEPS;
          object.kind = NONE;
        } else if (bottom >= GROUND) {
          object.kind = NONE;
        }
      } else if (bottom >= GROUND) {
        lives--;
        return LANDED;
      }
    }
    return MOVED;
  }

  constexpr void clearSky() {
    for (Falling &object : falling) object.kind = NONE;
    for (Shot &shot : shots) shot.active = false;
    stepsToFall = 50;
  }

private:
  uint32_t randomState;
  int stepsToShot = 0, stepsToFall = 50;

  static constexpr int clamp(int value, int low, int high) {
    return value < low ? low : value > high ? high : value;
  }

  constexpr int level() const { return meteors / METEORS_PER_LEVEL; }

  // From 0 to count - 1
  constexpr int randomNumber(int count) {
    randomState = randomState * 1103515245u + 12345u;
    return (randomState >> 16) % count;
  }

  constexpr void fire(int shotX) {
    if (shotX < 0 || shotX >= SIZE) return;
    for (Shot &shot : shots) {
      if (shot.active) continue;
      shot.active = true;
      shot.x = shotX;
      shot.y = (CANNON_TOP - SHOT_HEIGHT) * UNIT;
      return;
    }
  }

  // Nothing happens if there are too many objects
  constexpr void add(Kind kind, int newColumn, int newX, int newY, int speed) {
    for (Falling &object : falling) {
      if (object.kind != NONE) continue;
      object.kind = kind;
      object.column = newColumn;
      object.x = newX;
      object.y = newY;
      object.speed = speed;
      object.hits = kind == BIG ? 2 : 1;
      return;
    }
  }

  // Sends a meteor, or sometimes a star, from above the board
  constexpr void sendNext() {
    const int chance = randomNumber(100), newColumn = randomNumber(COLUMNS);
    const Kind kind = chance < 10 ? STAR : chance < 45 ? BIG : SMALL;
    const int speed = 50 + randomNumber(25) + clamp(4 * level(), 0, 40);
    add(kind, newColumn, columnCenter(newColumn) * UNIT, -RADIUS[kind] * UNIT, speed);
    if (kind != STAR) meteors++;
  }

  // The shots go through the stars
  constexpr void touchMeteors(Shot &shot) {
    for (Falling &object : falling) {
      if (object.kind != SMALL && object.kind != BIG) continue;
      const int dx = object.x / UNIT - shot.x, dy = object.y / UNIT - (shot.y / UNIT + SHOT_HEIGHT / 2);
      const int reachX = RADIUS[object.kind] + SHOT_WIDTH / 2, reachY = RADIUS[object.kind] + SHOT_HEIGHT / 2;
      if (dx <= -reachX || dx >= reachX || dy <= -reachY || dy >= reachY) continue;
      shot.active = false;
      if (--object.hits > 0) return;
      score += POINTS[object.kind];
      const Falling broken = object;
      object.kind = NONE;
      if (broken.kind == BIG) {
        // To the columns on each side, or to its own column at the edge of the board
        for (int side : SIDES) add(SMALL, clamp(broken.column + side, 0, COLUMNS - 1), broken.x, broken.y, broken.speed);
      }
      return;
    }
  }
  static constexpr int SIDES[2] = {-1, 1};
};
