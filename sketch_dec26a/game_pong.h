// Rules of the game Rally and its computer player, without the display.
// Each player has a paddle, and a fence behind it. A missed ball breaks a block of the fence and bounces back;
// it must go through a gap to score.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Rally {
  // Sizes in pixels, positions from the top left corner of the board
  static const int SIZE = 156;  // each side of the board
  static const int BLOCKS = 6, BLOCK_WIDTH = SIZE / BLOCKS, BLOCK_HEIGHT = 6;  // the fences are against the edges
  static const int BALL = 6;
  static const int PADDLE_WIDTH = 32, PADDLE_HEIGHT = 5, PADDLE_MAX = SIZE - PADDLE_WIDTH;
  static const int PADDLE_SWIPE = PADDLE_MAX / 4;            // distance of one swipe
  static constexpr int PADDLE_TOP[2] = {SIZE - 19, 14};      // of each player
  static const int POINTS_TO_WIN = 3;

  enum { HUMAN, COMPUTER };  // the human is at the bottom
  enum Result { MOVED, POINT };

  // The ball moves by one pixel per step, counted in 1/256 of a pixel.
  // Its direction depends on the part of the paddle it touches, from left to right.
  static const int UNIT = 256;
  static const int DIRECTIONS = 6;
  static constexpr int DIRECTION[DIRECTIONS][2] = {{-196, 165}, {-128, 222}, {-54, 250}, {54, 250}, {128, 222}, {196, 165}};
  static const int SLOWEST = 85, FASTEST = 150, FASTER = 5;  // steps per second, FASTER is added each time a paddle touches the ball
  static const int HUMAN_SPEED = 3 * UNIT, COMPUTER_SPEED = 190;  // of the paddles, for each step
  static const int COMPUTER_ERROR = 25;                           // pixels: it aims at the ball, more or less this distance

  bool fences[2][BLOCKS] = {};
  int points[2] = {0, 0};
  int paddles[2] = {0, 0};      // left sides, in 1/UNIT
  int target = 0;               // left side that the paddle of the human slides to, in pixels
  int x = 0, y = 0;             // top left corner of the ball, in 1/UNIT
  int dx = 0, dy = 0;           // movement of the ball in one step, in 1/UNIT
  int touches = 0;              // by the paddles, since the start of the round

  constexpr Rally(uint32_t seed = 0) : randomState(seed) { startRound(); }

  constexpr int paddleLeft(int player) const { return paddles[player] / UNIT; }
  constexpr int ballLeft() const { return x / UNIT; }
  constexpr int ballTop() const { return y / UNIT; }
  constexpr bool hasWon(int player) const { return points[player] == POINTS_TO_WIN; }
  constexpr bool isOver() const { return hasWon(HUMAN) || hasWon(COMPUTER); }
  constexpr int stepsPerSecond() const { return clamp(SLOWEST + FASTER * touches, SLOWEST, FASTEST); }

  // Repairs the fences and puts the ball in the middle, towards each player in turn
  constexpr void startRound() {
    for (auto &fence : fences) {
      for (bool &block : fence) block = true;
    }
    target = PADDLE_MAX / 2;
    paddles[HUMAN] = paddles[COMPUTER] = target * UNIT;
    x = y = (SIZE - BALL) / 2 * UNIT;
    const int *direction = DIRECTION[1 + randomNumber(DIRECTIONS - 2)];
    dx = direction[0];
    dy = (points[HUMAN] + points[COMPUTER]) % 2 == 0 ? -direction[1] : direction[1];
    touches = 0;
    chooseError();
  }

  // -1 = left, 1 = right. Several swipes add up.
  constexpr void movePaddle(int side) { target = clamp(target + side * PADDLE_SWIPE, 0, PADDLE_MAX); }

  // After POINT, startRound() must be called, unless the game is over
  constexpr Result step() {
    slide(HUMAN, target, HUMAN_SPEED);
    // The computer goes back to the middle when the ball goes away
    slide(COMPUTER, dy < 0 ? ballLeft() + BALL / 2 - PADDLE_WIDTH / 2 + error : PADDLE_MAX / 2, COMPUTER_SPEED);

    x += dx;
    const int MAX_X = (SIZE - BALL) * UNIT;
    if (x < 0 || x > MAX_X) {
      x = clamp(x, 0, MAX_X);
      dx = -dx;
    }
    const int lastY = y;
    y += dy;

    const int defender = dy > 0 ? HUMAN : COMPUTER;
    if (touchesPaddle(defender)) {
      const int middle = ballLeft() + BALL / 2 - paddleLeft(defender);
      const int *direction = DIRECTION[clamp(middle * DIRECTIONS / PADDLE_WIDTH, 0, DIRECTIONS - 1)];
      dx = direction[0];
      dy = defender == HUMAN ? -direction[1] : direction[1];
      touches++;
      if (defender == HUMAN) chooseError();
      return MOVED;
    }

    // The front of the fence, for the top left corner of the ball
    const int front = (defender == HUMAN ? SIZE - BLOCK_HEIGHT - BALL : BLOCK_HEIGHT) * UNIT;
    const bool reachesFence = defender == HUMAN ? lastY < front && y >= front : lastY > front && y <= front;
    bool &block = fences[defender][(ballLeft() + BALL / 2) / BLOCK_WIDTH];
    if (reachesFence && block) {
      block = false;
      y = front;
      dy = -dy;
      if (defender == COMPUTER) chooseError();
      return MOVED;
    }
    if (y > 0 && y < (SIZE - BALL) * UNIT) return MOVED;
    y = clamp(y, 0, (SIZE - BALL) * UNIT);
    points[1 - defender]++;
    return POINT;
  }

private:
  uint32_t randomState;
  int error = 0;  // of the computer, in pixels

  static constexpr int clamp(int value, int low, int high) {
    return value < low ? low : value > high ? high : value;
  }

  // From 0 to count - 1
  constexpr int randomNumber(int count) {
    randomState = randomState * 1103515245u + 12345u;
    return (randomState >> 16) % count;
  }

  constexpr void chooseError() { error = randomNumber(2 * COMPUTER_ERROR + 1) - COMPUTER_ERROR; }

  constexpr void slide(int player, int left, int speed) {
    paddles[player] += clamp(clamp(left, 0, PADDLE_MAX) * UNIT - paddles[player], -speed, speed);
  }

  constexpr bool touchesPaddle(int player) const {
    const int top = PADDLE_TOP[player] * UNIT, left = paddles[player];
    return y + BALL * UNIT > top && y < top + PADDLE_HEIGHT * UNIT && x + BALL * UNIT > left && x < left + PADDLE_WIDTH * UNIT;
  }
};
