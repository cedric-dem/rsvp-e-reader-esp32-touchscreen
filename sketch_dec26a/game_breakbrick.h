// Rules of the game Break-brick, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct BreakBrick {
  // Sizes in pixels, positions from the top left corner of the board
  static const int SIZE = 156;  // each side of the board
  static const int COLUMNS = 6, ROWS = 5;
  static const int BRICK_WIDTH = SIZE / COLUMNS, BRICK_HEIGHT = 10;
  static const int BRICKS_TOP = 14;  // free space above the bricks
  static const int BALL = 6;
  static const int PADDLE_WIDTH = 36, PADDLE_HEIGHT = 5, PADDLE_TOP = SIZE - 10;
  static const int PADDLE_MAX = SIZE - PADDLE_WIDTH;
  static const int PADDLE_SWIPE = PADDLE_MAX / 4;  // distance of one swipe
  static const int PADDLE_SPEED = 3;               // pixels per step
  static const int LIVES = 3;

  enum Result { MOVED, LOST_BALL, CLEARED };

  // The ball moves by one pixel per step, counted in 1/256 of a pixel.
  // Its direction depends on the part of the paddle it touches, from left to right.
  static const int UNIT = 256;
  static const int DIRECTIONS = 6;
  static constexpr int DIRECTION[DIRECTIONS][2] = {{-196, -165}, {-128, -222}, {-54, -250}, {54, -250}, {128, -222}, {196, -165}};

  bool bricks[ROWS][COLUMNS] = {};
  int bricksLeft = 0;
  int wall = 0;  // number of walls already destroyed
  int score = 0;
  int lives = LIVES;
  int paddle = 0, paddleTarget = 0;  // left side; the paddle slides to its target
  int x = 0, y = 0;                  // top left corner of the ball, in 1/UNIT
  int dx = 0, dy = 0;                // movement of the ball in one step, in 1/UNIT

  constexpr BreakBrick() {
    buildWall();
    resetBall();
  }

  constexpr int ballLeft() const { return x / UNIT; }
  constexpr int ballTop() const { return y / UNIT; }

  constexpr void buildWall() {
    for (auto &row : bricks) {
      for (bool &brick : row) brick = true;
    }
    bricksLeft = ROWS * COLUMNS;
  }

  // Puts the ball on the paddle, in the middle
  constexpr void resetBall() {
    paddle = paddleTarget = PADDLE_MAX / 2;
    x = (SIZE - BALL) / 2 * UNIT;
    y = (PADDLE_TOP - BALL) * UNIT;
    dx = dy = 0;
  }

  // Throws the ball up: -1 = to the left, 1 = to the right
  constexpr void launch(int side) {
    const int *direction = DIRECTION[side < 0 ? 1 : DIRECTIONS - 2];
    dx = direction[0];
    dy = direction[1];
  }

  // -1 = left, 1 = right. Several swipes add up.
  constexpr void movePaddle(int side) {
    paddleTarget = clamp(paddleTarget + side * PADDLE_SWIPE, 0, PADDLE_MAX);
  }

  // After LOST_BALL or CLEARED, the ball is back on the paddle and must be launched again, unless no life is left
  constexpr Result step() {
    paddle += clamp(paddleTarget - paddle, -PADDLE_SPEED, PADDLE_SPEED);

    // One axis at a time, to know which side of a brick is touched
    const int MAX_X = (SIZE - BALL) * UNIT;
    x += dx;
    if (x < 0 || x > MAX_X) {
      x = clamp(x, 0, MAX_X);
      dx = -dx;
    } else if (breakBricks()) {
      x -= dx;
      dx = -dx;
    }
    y += dy;
    if (y < 0) {
      y = 0;
      dy = -dy;
    } else if (breakBricks()) {
      y -= dy;
      dy = -dy;
    }

    if (bricksLeft == 0) {
      wall++;
      buildWall();
      resetBall();
      return CLEARED;
    }
    if (dy > 0 && touchesPaddle()) {
      const int middle = ballLeft() + BALL / 2 - paddle;
      const int *direction = DIRECTION[clamp(middle * DIRECTIONS / PADDLE_WIDTH, 0, DIRECTIONS - 1)];
      dx = direction[0];
      dy = direction[1];
      y = (PADDLE_TOP - BALL) * UNIT;
    }
    if (y >= (SIZE - BALL) * UNIT) {
      if (--lives > 0) resetBall();
      return LOST_BALL;
    }
    return MOVED;
  }

private:
  static constexpr int clamp(int value, int low, int high) {
    return value < low ? low : value > high ? high : value;
  }

  constexpr bool touchesPaddle() const {
    return y + BALL * UNIT > PADDLE_TOP * UNIT && y < (PADDLE_TOP + PADDLE_HEIGHT) * UNIT &&
           x + BALL * UNIT > paddle * UNIT && x < (paddle + PADDLE_WIDTH) * UNIT;
  }

  // Removes the bricks under the ball. Returns false if there is none.
  constexpr bool breakBricks() {
    bool touched = false;
    for (int row = 0; row < ROWS; row++) {
      const int top = (BRICKS_TOP + row * BRICK_HEIGHT) * UNIT;
      if (y + BALL * UNIT <= top || y >= top + BRICK_HEIGHT * UNIT) continue;
      for (int column = 0; column < COLUMNS; column++) {
        const int left = column * BRICK_WIDTH * UNIT;
        if (!bricks[row][column] || x + BALL * UNIT <= left || x >= left + BRICK_WIDTH * UNIT) continue;
        bricks[row][column] = false;
        bricksLeft--;
        score++;
        touched = true;
      }
    }
    return touched;
  }
};
