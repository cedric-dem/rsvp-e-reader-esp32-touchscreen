// Rules of the game Flappy Bird, without the display.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct FlappyBird {
  // Sizes in pixels, positions from the top left corner of the board
  static const int SIZE = 156;  // each side of the board
  static const int BIRD = 12, BIRD_LEFT = 30;
  static const int PIPES = 2, PIPE_WIDTH = 22, PIPE_DISTANCE = 90;  // between the left sides of two pipes
  static_assert(PIPES * PIPE_DISTANCE - PIPE_WIDTH >= SIZE);        // a pipe comes back outside of the board
  static const int GAP = 58, GAP_MARGIN = 12;                       // free space in a pipe, and least height above and below it
  static const int GAP_POSITIONS = SIZE - GAP - 2 * GAP_MARGIN + 1;

  // Movements for each step, in 1/256 of a pixel. The bird is slow, as a swipe takes longer than a tap:
  // it goes up by 28 pixels, and is back at the same height after 0.9 s.
  static const int UNIT = 256;
  static const int STEP_MS = 10;
  static const int GRAVITY = 7, FLAP = 320, MAX_FALL = 512;
  static const int SLOWEST = 115, FASTEST = 190, FASTER = 3;  // speed of the pipes, FASTER is added for each point

  enum Result { MOVED, SCORED, DIED };

  struct Pipe {
    int x;       // left side, in 1/UNIT
    int gapTop;  // in pixels
  };

  Pipe pipes[PIPES] = {};
  int y = (SIZE - BIRD) / 2 * UNIT;  // top of the bird, in 1/UNIT
  int speed = 0;                     // of the bird, in 1/UNIT per step, positive when it falls
  int score = 0;

  // The first gap is in the middle. "position" is the one of the second gap, from 0 to GAP_POSITIONS - 1.
  constexpr FlappyBird(int position = 0) {
    pipes[0] = {SIZE * UNIT, (SIZE - GAP) / 2};
    pipes[1] = {(SIZE + PIPE_DISTANCE) * UNIT, GAP_MARGIN + position};
  }

  constexpr int birdTop() const { return y / UNIT; }

  constexpr void flap() { speed = -FLAP; }

  // "position" is the one of the next gap, only used if a pipe leaves the board
  constexpr Result step(int position) {
    speed = speed + GRAVITY < MAX_FALL ? speed + GRAVITY : MAX_FALL;
    y += speed;
    if (y < 0) {  // the top of the board stops the bird, but is not dangerous
      y = 0;
      speed = 0;
    }
    if (y >= (SIZE - BIRD) * UNIT) {
      y = (SIZE - BIRD) * UNIT;
      return DIED;
    }

    const int pipeSpeed = SLOWEST + FASTER * score < FASTEST ? SLOWEST + FASTER * score : FASTEST;
    Result result = MOVED;
    for (Pipe &pipe : pipes) {
      const int passed = (BIRD_LEFT - PIPE_WIDTH) * UNIT;  // position of a pipe just behind the bird
      const bool wasAhead = pipe.x > passed;
      pipe.x -= pipeSpeed;
      if (touchesBird(pipe)) return DIED;
      if (wasAhead && pipe.x <= passed) {
        score++;
        result = SCORED;
      }
      if (pipe.x <= -PIPE_WIDTH * UNIT) {
        pipe.x += PIPES * PIPE_DISTANCE * UNIT;
        pipe.gapTop = GAP_MARGIN + position;
      }
    }
    return result;
  }

private:
  constexpr bool touchesBird(const Pipe &pipe) const {
    if (pipe.x >= (BIRD_LEFT + BIRD) * UNIT || pipe.x + PIPE_WIDTH * UNIT <= BIRD_LEFT * UNIT) return false;
    return y < pipe.gapTop * UNIT || y + BIRD * UNIT > (pipe.gapTop + GAP) * UNIT;
  }
};
