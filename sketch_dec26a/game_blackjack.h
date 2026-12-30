// Rules of blackjack, without the display. The chips are only points.
// One deck, shuffled before each hand. The dealer stops at 17, a blackjack pays 3 for 2. No split, no insurance.
// "constexpr" allows the compiler to test them.
#pragma once

#include <stdint.h>

struct Blackjack {
  static const int RANKS = 13, SUITS = 4, CARDS = RANKS * SUITS;  // a card is suit * RANKS + rank, rank 0 = ace
  static const int START_CHIPS = 100, BET_STEP = 10, MAX_BET = 100;
  static const int BEST_TOTAL = 21, DEALER_STOP = 17;

  struct Hand {
    uint8_t cards[12] = {};  // a hand cannot be longer with one deck
    int count = 0;

    constexpr void add(int card) { cards[count++] = card; }

    // An ace counts for 11 if possible, otherwise for 1
    constexpr int total() const {
      int sum = 0;
      bool hasAce = false;
      for (int i = 0; i < count; i++) {
        const int rank = cards[i] % RANKS;
        sum += rank < 10 ? rank + 1 : 10;
        hasAce |= rank == 0;
      }
      return hasAce && sum + 10 <= BEST_TOTAL ? sum + 10 : sum;
    }
    constexpr bool isBlackjack() const { return count == 2 && total() == BEST_TOTAL; }
    constexpr bool isBust() const { return total() > BEST_TOTAL; }
  };

  enum State { BETTING, PLAYING, DEALER_TURN, FINISHED };
  enum Result { LOST, DRAW, WON, WON_BLACKJACK };

  State state = BETTING;
  Result result = DRAW;  // once FINISHED
  Hand player, dealer;   // the second card of the dealer is hidden while the player plays
  int chips;             // without the bet, once the cards are dealt
  int bet = BET_STEP;

  constexpr Blackjack(int startChips = START_CHIPS) : chips(startChips) { limitBet(); }

  constexpr bool isBroke() const { return state == FINISHED && chips == 0; }
  constexpr bool canDouble() const { return state == PLAYING && player.count == 2 && chips >= bet; }

  // -1 = less, 1 = more
  constexpr void changeBet(int side) {
    bet += side * BET_STEP;
    limitBet();
  }

  // The same seed gives the same cards
  constexpr void deal(uint32_t seed) {
    shuffle(seed);
    player = dealer = Hand();
    chips -= bet;
    for (int i = 0; i < 2; i++) {
      player.add(deck[next++]);
      dealer.add(deck[next++]);
    }
    state = player.isBlackjack() || dealer.isBlackjack() ? DEALER_TURN : PLAYING;
  }

  constexpr void takeCard() {
    player.add(deck[next++]);
    if (player.total() >= BEST_TOTAL) state = DEALER_TURN;
  }

  constexpr void stand() { state = DEALER_TURN; }

  // Twice the bet, for one more card only
  constexpr void doubleBet() {
    chips -= bet;
    bet *= 2;
    doubled = true;
    player.add(deck[next++]);
    state = DEALER_TURN;
  }

  // Draws a card for the dealer, or finishes the hand. To call while the state is DEALER_TURN.
  constexpr void playDealer() {
    const bool decided = player.isBust() || player.isBlackjack() || dealer.isBlackjack();
    if (!decided && dealer.total() < DEALER_STOP) {
      dealer.add(deck[next++]);
      return;
    }
    result = findResult();
    if (result == DRAW) chips += bet;
    else if (result == WON) chips += 2 * bet;
    else if (result == WON_BLACKJACK) chips += 2 * bet + bet / 2;
    state = FINISHED;
  }

  // Back to the choice of the bet, which stays the same if there are enough chips
  constexpr void nextHand() {
    if (doubled) bet /= 2;
    doubled = false;
    player = dealer = Hand();
    state = BETTING;
    limitBet();
  }

private:
  uint8_t deck[CARDS] = {};
  int next = 0;
  bool doubled = false;

  // The last chips can be bet even if they are fewer than a step
  constexpr void limitBet() {
    const int most = chips < MAX_BET ? chips : MAX_BET;
    if (bet < BET_STEP) bet = BET_STEP;
    if (bet > most) bet = most;
  }

  constexpr void shuffle(uint32_t seed) {
    for (int i = 0; i < CARDS; i++) deck[i] = i;
    for (int i = CARDS - 1; i > 0; i--) {
      seed = seed * 1103515245u + 12345u;
      const int other = (seed >> 16) % (i + 1);
      const uint8_t card = deck[i];
      deck[i] = deck[other];
      deck[other] = card;
    }
    next = 0;
  }

  constexpr Result findResult() const {
    if (player.isBust()) return LOST;
    if (player.isBlackjack()) return dealer.isBlackjack() ? DRAW : WON_BLACKJACK;
    if (dealer.isBlackjack()) return LOST;
    if (dealer.isBust() || player.total() > dealer.total()) return WON;
    return player.total() == dealer.total() ? DRAW : LOST;
  }
};
