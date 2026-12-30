// Rules of the game Pinball, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <math.h>

struct Pinball {
  // Sizes in pixels, positions from the top left corner of the table
  static const int SIZE = 156;  // each side of the table
  static const int BALL = 4;    // radius
  static const int BALLS = 3;
  static const int STEP_MS = 5;

  static const int CORNER = 30;                                             // cut in the two top corners
  static const int SLOPE_TOP = 108, SLOPE_BOTTOM = 130, SLOPE_WIDTH = 42;   // solid parts that lead to the levers

  // The levers, given for the left one: the right one is its reflection
  static const int LEVER_X = 44, LEVER_Y = 135, LEVER_LENGTH = 25, LEVER_RADIUS = 3;
  static constexpr float LEVER_LOW = 0.44f, LEVER_HIGH = -0.52f;  // angles in radians, positive = downwards
  static constexpr float LEVER_SPEED = 8;                         // radians per second
  static const int HOLD_STEPS = 50;                               // a lever stays up for a while, as a swipe is not very precise

  static constexpr float GRAVITY = 160;     // pixels per second, each second
  static constexpr float MAX_SPEED = 300;   // of the ball, in pixels per second
  static constexpr float KICK = 170;        // speed given by a bumper
  static constexpr float WALL_BOUNCE = 0.5f, LEVER_BOUNCE = 0.35f;  // part of the speed kept

  struct Bumper {
    int x, y, radius, points;
  };
  static const int BUMPERS = 5;
  static constexpr Bumper BUMPER[BUMPERS] = {{50, 52, 11, 10}, {106, 52, 11, 10}, {78, 84, 10, 10}, {20, 86, 6, 5}, {136, 86, 6, 5}};

  // The lamps light up when the ball goes over them. They all go out together, for a bonus.
  static const int LAMPS = 3, LAMP_Y = 20, LAMP_RADIUS = 5;
  static constexpr int LAMP_X[LAMPS] = {54, 78, 102};
  static const int LAMP_POINTS = 20, BONUS = 100;

  enum Side { LEFT, RIGHT };
  enum Result { MOVED, LOST_BALL };

  struct Lever {
    float angle = LEVER_LOW;
    float speed = 0;    // radians per second
    int holdSteps = 0;  // left before it goes down
  };

  float x = 0, y = 0;    // center of the ball
  float vx = 0, vy = 0;  // in pixels per second
  Lever levers[2];
  bool lamps[LAMPS] = {};
  int score = 0;
  int balls = BALLS;

  constexpr Pinball() { resetBall(); }

  // Puts the ball at the top, in the middle
  constexpr void resetBall() {
    x = SIZE / 2;
    y = BALL + 1;
    vx = vy = 0;
  }

  // The speed must not be 0, or the ball could bounce on the middle bumper forever
  constexpr void launch(int sideSpeed) { vx = sideSpeed; }

  constexpr void flip(Side side) { levers[side].holdSteps = HOLD_STEPS; }

  // End of a lever
  constexpr float leverEndX(Side side) const {
    const float end = LEVER_X + LEVER_LENGTH * __builtin_cosf(levers[side].angle);
    return side == LEFT ? end : SIZE - end;
  }
  constexpr float leverEndY(Side side) const { return LEVER_Y + LEVER_LENGTH * __builtin_sinf(levers[side].angle); }

  // After LOST_BALL, resetBall() must be called, unless no ball is left
  constexpr Result step() {
    const float SECONDS = STEP_MS / 1000.0f;
    for (Lever &lever : levers) moveLever(lever);

    vy += GRAVITY * SECONDS;
    const float speed = __builtin_sqrtf(vx * vx + vy * vy);
    if (speed > MAX_SPEED) {
      vx *= MAX_SPEED / speed;
      vy *= MAX_SPEED / speed;
    }
    x += vx * SECONDS;
    y += vy * SECONDS;

    touchWalls();
    for (const Bumper &bumper : BUMPER) touchBumper(bumper);
    touchLever(LEFT);
    touchLever(RIGHT);
    lightLamps();

    if (y < SIZE - BALL) return MOVED;
    y = SIZE - BALL;
    balls--;
    return LOST_BALL;
  }

private:
  constexpr void moveLever(Lever &lever) {
    const float SECONDS = STEP_MS / 1000.0f;
    const float target = lever.holdSteps > 0 ? LEVER_HIGH : LEVER_LOW;
    if (lever.holdSteps > 0) lever.holdSteps--;
    lever.speed = lever.angle > target ? -LEVER_SPEED : lever.angle < target ? LEVER_SPEED : 0;
    const float left = target - lever.angle, move = lever.speed * SECONDS;
    if (left * left <= move * move) {
      lever.angle = target;
      lever.speed = 0;
    } else {
      lever.angle += move;
    }
  }

  // Moves the ball out of an obstacle, whose closest point is given, and makes it bounce.
  // "surfaceVx" and "surfaceVy" are the speed of the obstacle at this point. Returns false if the ball doesn't touch it.
  constexpr bool bounce(float pointX, float pointY, float radius, float kept, float surfaceVx = 0, float surfaceVy = 0) {
    float normalX = x - pointX, normalY = y - pointY;
    const float squared = normalX * normalX + normalY * normalY, least = BALL + radius;
    if (squared >= least * least || squared == 0) return false;
    const float distance = __builtin_sqrtf(squared);
    normalX /= distance;
    normalY /= distance;
    x = pointX + normalX * least;
    y = pointY + normalY * least;
    const float approach = (vx - surfaceVx) * normalX + (vy - surfaceVy) * normalY;
    if (approach < 0) {
      vx -= (1 + kept) * approach * normalX;
      vy -= (1 + kept) * approach * normalY;
    }
    return true;
  }

  // Position of the closest point of a segment: 0 = its start, 1 = its end
  constexpr float closest(float x1, float y1, float x2, float y2) const {
    const float dx = x2 - x1, dy = y2 - y1;
    const float position = ((x - x1) * dx + (y - y1) * dy) / (dx * dx + dy * dy);
    return position < 0 ? 0 : position > 1 ? 1 : position;
  }

  constexpr void touchWall(float x1, float y1, float x2, float y2) {
    const float position = closest(x1, y1, x2, y2);
    bounce(x1 + (x2 - x1) * position, y1 + (y2 - y1) * position, 0, WALL_BOUNCE);
  }

  constexpr void touchWalls() {
    if (x < SIZE / 2) {
      touchWall(0, CORNER, CORNER, 0);
      touchWall(0, SLOPE_TOP, SLOPE_WIDTH, SLOPE_BOTTOM);
      touchWall(SLOPE_WIDTH, SLOPE_BOTTOM, SLOPE_WIDTH, SIZE);
    } else {
      touchWall(SIZE, CORNER, SIZE - CORNER, 0);
      touchWall(SIZE, SLOPE_TOP, SIZE - SLOPE_WIDTH, SLOPE_BOTTOM);
      touchWall(SIZE - SLOPE_WIDTH, SLOPE_BOTTOM, SIZE - SLOPE_WIDTH, SIZE);
    }
    if (x < BALL) {
      x = BALL;
      if (vx < 0) vx *= -WALL_BOUNCE;
    }
    if (x > SIZE - BALL) {
      x = SIZE - BALL;
      if (vx > 0) vx *= -WALL_BOUNCE;
    }
    if (y < BALL) {
      y = BALL;
      if (vy < 0) vy *= -WALL_BOUNCE;
    }
  }

  constexpr void touchBumper(const Bumper &bumper) {
    if (!bounce(bumper.x, bumper.y, bumper.radius, WALL_BOUNCE)) return;
    score += bumper.points;
    // Always leaves at the same speed or faster
    const float normalX = (x - bumper.x) / (BALL + bumper.radius), normalY = (y - bumper.y) / (BALL + bumper.radius);
    const float missing = KICK - (vx * normalX + vy * normalY);
    if (missing > 0) {
      vx += missing * normalX;
      vy += missing * normalY;
    }
  }

  constexpr void touchLever(Side side) {
    // Far above the levers, no need for the slow calculations
    if (y < LEVER_Y - LEVER_LENGTH) return;
    const float startX = side == LEFT ? LEVER_X : SIZE - LEVER_X, startY = LEVER_Y;
    const float endX = leverEndX(side), endY = leverEndY(side);
    const float position = closest(startX, startY, endX, endY);
    const float armX = (endX - startX) * position, armY = (endY - startY) * position;
    const float turn = side == LEFT ? levers[side].speed : -levers[side].speed;
    bounce(startX + armX, startY + armY, LEVER_RADIUS, LEVER_BOUNCE, -armY * turn, armX * turn);
  }

  constexpr void lightLamps() {
    bool allLit = true;
    for (int i = 0; i < LAMPS; i++) {
      const float dx = x - LAMP_X[i], dy = y - LAMP_Y;
      if (!lamps[i] && dx * dx + dy * dy < (BALL + LAMP_RADIUS) * (BALL + LAMP_RADIUS)) {
        lamps[i] = true;
        score += LAMP_POINTS;
      }
      allLit &= lamps[i];
    }
    if (!allLit) return;
    score += BONUS;
    for (bool &lamp : lamps) lamp = false;
  }
};
