// golf_test.exe: checks the rules, bots, table layout and animation. No SDL or Vulkan.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "golf_defines.h"
#define app_log_error(...) printf(__VA_ARGS__)
#include "golf_types.h"
#include "golf_types_math.h"
#include "golf_game.h"
#include "golf_table.h"
#include "golf_anim.h"
#include "golf_input.h"
#include "golf_control.h"

#include "golf_game.cpp"
#include "golf_bot.cpp"
#include "golf_table.cpp"
#include "golf_anim.cpp"
#include "golf_control.cpp"

global u32 checks_run;
global u32 checks_failed;

#define CHECK(condition) check((condition), #condition, __FILE__, __LINE__)

internal bool8
check(bool8 passed, const char *condition, const char *file, int line) {
  checks_run++;
  if (!passed) {
    checks_failed++;
    if (checks_failed <= 20) // one broken rule can fail millions of times
      printf("%s(%d): FAILED %s\n", file, line, condition);
  }
  return passed;
}

// for checks inside the game loops, so the count stays meaningful
#define EXPECT(condition) ((condition) ? true : check(false, #condition, __FILE__, __LINE__))

//
// Scoring
//

#define SCORE(a, b, c, d, e, f, g, h) score_of(a, b, c, d, e, f, g, h)

internal s32
score_of(s32 a, s32 b, s32 c, s32 d, s32 e, s32 f, s32 g, s32 h) {
  s32 values[HAND_SIZE] = { a, b, c, d, e, f, g, h };
  return golf_score_values(values);
}

internal void
test_scoring() {
  // The six "Shaving Off Strokes" diagrams from the manual. The cards the manual
  // does not show are filled with ones that match nothing, and subtracted.

  // Matching Two-cards: a column of 6s
  CHECK(SCORE(1, 6, 2, 3,
              4, 6, 5, 7) == (1 + 2 + 3) + (4 + 5 + 7) + 0);
  // Matching Four-cards: 7s in two columns, -10
  CHECK(SCORE(7, 1, 7, 2,
              7, 3, 7, 4) == (1 + 2) + (3 + 4) - 10);
  // Matching Six-cards: 11s in three columns, -15
  CHECK(SCORE(11, 11, 1, 11,
              11, 11, 2, 11) == 1 + 2 - 15);
  // Matching Eight-cards: 3s in all four columns, -20
  CHECK(SCORE(3, 3, 3, 3,
              3, 3, 3, 3) == -20);
  // Hole-in-One Exception: a column of -5s still counts -10
  CHECK(SCORE(1, 2, -5, 3,
              4, 6, -5, 7) == (1 + 2 + 3) + (4 + 6 + 7) - 10);
  // Four Hole-in-One Bonus: two columns of -5s, -30
  CHECK(SCORE(1, -5, 2, -5,
              3, -5, 4, -5) == (1 + 2) + (3 + 4) - 30);

  // no columns match, rows do not count
  CHECK(SCORE(12, 12, 12, 12,
              0, 0, 0, 0) == 48);
  // two different pairs earn no bonus
  CHECK(SCORE(4, 9, 1, 2,
              4, 9, 3, 5) == 11);
  // two bonuses at once
  CHECK(SCORE(4, 9, 4, 9,
              4, 9, 4, 9) == -20);
  // unmatched Hole-in-Ones just count
  CHECK(SCORE(-5, -5, -5, -5,
              0, 1, 2, 3) == -14);
}

//
// Rules
//

internal Golf_Game
new_game(u32 players, u64 seed, u32 holes, Game_Events *events) {
  Golf_Game game = {};
  for (u32 i = 0; i < players; i++) {
    game_add_seat(&game, SEAT_BOT, "Bot");
  }
  game_start(&game, seed, holes, events);
  return game;
}

// every card of the deck is in exactly one place
internal bool8
cards_conserved(const Golf_Game *game) {
  u8 seen[DECK_SIZE] = {};
  u32 total = 0;

  for (u32 i = 0; i < MAX_SEATS; i++) {
    if (game->seats[i].kind == SEAT_EMPTY)
      continue;
    for (u32 c = 0; c < HAND_SIZE; c++) {
      if (seen[game->seats[i].cards[c]]++)
        return false;
      total++;
    }
  }
  for (u32 i = 0; i < game->draw_count; i++, total++) {
    if (seen[game->draw_pile[i]]++)
      return false;
  }
  for (u32 i = 0; i < game->discard_count; i++, total++) {
    if (seen[game->discard_pile[i]]++)
      return false;
  }
  if (game->stage == STAGE_SELECT_CARD && game->round != ROUND_HOLE_OVER) {
    if (seen[game->drawn_card]++)
      return false;
    total++;
  }

  return total == DECK_SIZE;
}

internal bool8
apply(Golf_Game *game, u8 kind, u8 card, Game_Events *events) {
  Move move = { kind, card, game->active_seat };
  return game_apply(game, move, events);
}

internal bool8
flip(Golf_Game *game, u8 seat, u8 card, Game_Events *events) {
  Move move = { MOVE_FLIP, card, seat };
  return game_apply(game, move, events);
}

internal void
tee_off(Golf_Game *game, Game_Events *events) {
  for (u8 i = 0; i < MAX_SEATS; i++) {
    flip(game, i, 0, events);
    flip(game, i, 1, events);
  }
}

// whose move to take next: anyone still teeing off, or the active seat
internal u8
pick_mover(const Golf_Game *game, u64 *rng) {
  if (game->round != ROUND_FLIP)
    return game->active_seat;

  Move moves[MAX_LEGAL_MOVES];
  u8 waiting[MAX_SEATS];
  u32 count = 0;
  for (u8 i = 0; i < MAX_SEATS; i++) {
    if (game_legal_moves(game, i, moves))
      waiting[count++] = i;
  }
  return count ? waiting[pcg32_bounded(rng, count)] : game->active_seat;
}

internal u32
count_events(const Game_Events *events, u8 kind) {
  u32 count = 0;
  for (u32 i = 0; i < events->count; i++) {
    if (events->events[i].kind == kind)
      count++;
  }
  return count;
}

internal void
test_setup() {
  u32 values[MAX_CARD_VALUE - MIN_CARD_VALUE + 1] = {};
  for (u32 i = 0; i < DECK_SIZE; i++) {
    values[golf_card_value((u8)i) - MIN_CARD_VALUE]++;
  }
  CHECK(values[0] == 4);
  for (s32 v = 0; v <= MAX_CARD_VALUE; v++) {
    CHECK(values[v - MIN_CARD_VALUE] == 8);
  }

  Golf_Game empty = {};
  Move moves[MAX_LEGAL_MOVES];
  CHECK(game_legal_moves(&empty, 0, moves) == 0);
  CHECK(!game_is_over(&empty));

  Game_Events events;
  Golf_Game one = {};
  game_add_seat(&one, SEAT_LOCAL, "Alone");
  CHECK(!game_start(&one, 1, 9, &events));

  Golf_Game full = {};
  for (u32 i = 0; i < MAX_SEATS; i++) {
    CHECK(game_add_seat(&full, SEAT_BOT, "A name much too long to fit in the thirty two bytes") == (s32)i);
  }
  CHECK(game_add_seat(&full, SEAT_BOT, "Seventh") == -1);
  CHECK(strlen(full.seats[0].name) == MAX_NAME_SIZE - 1);
  CHECK(!game_start(&full, 1, 0, &events));
  CHECK(!game_start(&full, 1, MAX_HOLES + 1, &events));

  Golf_Game game = new_game(4, 1234, 9, &events);
  CHECK(game.draw_count == DECK_SIZE - 4 * HAND_SIZE - 1);
  CHECK(game.discard_count == 1);
  CHECK(game.round == ROUND_FLIP && game.stage == STAGE_FLIP_CARD);
  CHECK(game.active_seat == 0);
  CHECK(cards_conserved(&game));
  CHECK(count_events(&events, EVENT_DEAL) == 1);

  // the same seed deals the same cards
  Golf_Game again = new_game(4, 1234, 9, &events);
  Golf_Game other = new_game(4, 1235, 9, &events);
  CHECK(memcmp(&game, &again, sizeof(game)) == 0);
  CHECK(memcmp(&game, &other, sizeof(game)) != 0);
}

internal void
test_turns() {
  Game_Events events;
  Golf_Game game = new_game(3, 7, 2, &events);

  // teeing off: everyone at once, two cards each and nothing else
  Move moves[MAX_LEGAL_MOVES];
  for (u8 i = 0; i < 3; i++) {
    CHECK(game_legal_moves(&game, i, moves) == HAND_SIZE);
  }
  CHECK(game_legal_moves(&game, 3, moves) == 0);
  CHECK(game_legal_moves(&game, 200, moves) == 0);
  CHECK(!apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(flip(&game, 2, 2, &events));
  CHECK(flip(&game, 0, 2, &events));
  CHECK(!flip(&game, 0, 2, &events));
  CHECK(flip(&game, 0, 6, &events));
  CHECK(!flip(&game, 0, 7, &events)); // two is the limit
  CHECK(flip(&game, 1, 0, &events));
  CHECK(flip(&game, 2, 3, &events));
  CHECK(game.round == ROUND_FLIP);
  CHECK(count_events(&events, EVENT_NEXT_TURN) == 0);
  CHECK(flip(&game, 1, 1, &events)); // the last one to tee off starts play
  CHECK(count_events(&events, EVENT_NEXT_TURN) == 1);
  CHECK(game.round == ROUND_REGULAR && game.stage == STAGE_SELECT_PILE);
  CHECK(game.active_seat == 0);

  // after that only the active seat can move
  Move wrong_seat = { MOVE_DRAW_DECK, 0, 1 };
  Golf_Game before = game;
  CHECK(!game_apply(&game, wrong_seat, &events));
  CHECK(events.count == 0);
  CHECK(memcmp(&game, &before, sizeof(game)) == 0);

  // a card from the discard pile has to be used
  u8 top = game.discard_pile[game.discard_count - 1];
  CHECK(apply(&game, MOVE_TAKE_DISCARD, 0, &events));
  CHECK(!apply(&game, MOVE_DISCARD_DRAWN, 0, &events));
  CHECK(apply(&game, MOVE_REPLACE, 3, &events));
  CHECK(game.seats[0].cards[3] == top);
  CHECK(seat_is_face_up(&game.seats[0], 3));
  CHECK(game.active_seat == 1);

  // a card from the deck can be thrown away, then one is turned over
  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  u8 drawn = game.drawn_card;
  CHECK(apply(&game, MOVE_DISCARD_DRAWN, 0, &events));
  CHECK(game.discard_pile[game.discard_count - 1] == drawn);
  CHECK(game.active_seat == 1);
  CHECK(!apply(&game, MOVE_SKIP, 0, &events)); // far more than one card face down
  CHECK(apply(&game, MOVE_FLIP, 7, &events));
  CHECK(game.active_seat == 2);
  CHECK(cards_conserved(&game));
}

internal void
test_putting_out() {
  Game_Events events;
  Golf_Game game = new_game(3, 99, 2, &events);
  tee_off(&game, &events);

  // seat 0 has one card left face down
  game.seats[0].face_up = 0x7F;
  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(apply(&game, MOVE_DISCARD_DRAWN, 0, &events));
  CHECK(apply(&game, MOVE_SKIP, 0, &events));
  CHECK(game.round == ROUND_REGULAR && game.active_seat == 1);

  // seat 1 replaces its last card and puts out
  game.seats[1].face_up = 0x7F;
  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(apply(&game, MOVE_REPLACE, 7, &events));
  CHECK(game.round == ROUND_FINAL && game.last_turns == 2);
  CHECK(count_events(&events, EVENT_FINAL_ROUND) == 1);
  CHECK(game.active_seat == 2);

  // the other two get one turn each, and nothing is revealed until both have had it
  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(apply(&game, MOVE_DISCARD_DRAWN, 0, &events));
  CHECK(apply(&game, MOVE_FLIP, 4, &events));
  CHECK(game.round == ROUND_FINAL && game.active_seat == 0);
  CHECK(seat_face_down_count(&game.seats[2]) == HAND_SIZE - 3);

  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(apply(&game, MOVE_REPLACE, 0, &events));
  CHECK(game.round == ROUND_HOLE_OVER);
  CHECK(count_events(&events, EVENT_HOLE_SCORED) == 3);
  CHECK(count_events(&events, EVENT_GAME_OVER) == 0);
  for (u32 i = 0; i < 3; i++) {
    CHECK(game.seats[i].face_up == 0xFF);
    CHECK(game.seats[i].total == golf_score_hand(game.seats[i].cards));
    CHECK(game.seats[i].hole_scores[0] == game.seats[i].total);
  }
  CHECK(cards_conserved(&game));

  Move moves[MAX_LEGAL_MOVES];
  CHECK(game_legal_moves(&game, game.active_seat, moves) == 0);

  // the next hole starts one seat along
  CHECK(!game_is_over(&game));
  CHECK(game_next_hole(&game, &events));
  CHECK(game.hole == 1 && game.starting_seat == 1 && game.active_seat == 1);
  CHECK(game.round == ROUND_FLIP && game.seats[1].face_up == 0);
  CHECK(!game_next_hole(&game, &events));
}

internal void
test_reshuffle() {
  Game_Events events;
  Golf_Game game = new_game(2, 5, 1, &events);
  tee_off(&game, &events);

  // move the whole draw pile onto the discard pile, under its top card
  u8 top = game.discard_pile[0];
  u32 moved = game.draw_count;
  for (u32 i = 0; i < moved; i++) {
    game.discard_pile[i] = game.draw_pile[i];
  }
  game.discard_pile[moved] = top;
  game.discard_count = (u8)(moved + 1);
  game.draw_count = 0;

  CHECK(apply(&game, MOVE_DRAW_DECK, 0, &events));
  CHECK(count_events(&events, EVENT_RESHUFFLE) == 1);
  CHECK(game.discard_count == 1 && game.discard_pile[0] == top);
  CHECK(game.draw_count == moved - 1);
  CHECK(cards_conserved(&game));
}

internal void
test_winners() {
  Golf_Game game = {};
  for (u32 i = 0; i < 4; i++) {
    game_add_seat(&game, SEAT_BOT, "Bot");
  }
  game.seats[0].total = 12;
  game.seats[1].total = -3;
  game.seats[2].total = 12;
  game.seats[3].total = 40;
  CHECK(game_winners(&game) == 0x2);
  game.seats[3].total = -3;
  CHECK(game_winners(&game) == 0xA);
}

// six players who have barely turned anything over is the most one move can reveal
internal void
test_most_events() {
  Game_Events events;
  Golf_Game game = new_game(6, 11, 1, &events);
  tee_off(&game, &events);

  game.seats[0].face_up = 0x7F;
  apply(&game, MOVE_DRAW_DECK, 0, &events);
  apply(&game, MOVE_REPLACE, 7, &events);
  while (game.round == ROUND_FINAL) {
    apply(&game, MOVE_DRAW_DECK, 0, &events);
    apply(&game, MOVE_REPLACE, 0, &events); // already face up, so nothing new is turned over
  }

  CHECK(game.round == ROUND_HOLE_OVER);
  CHECK(count_events(&events, EVENT_FLIP) == 5 * 6);
  CHECK(events.count == 2 + 30 + 6 + 1); // replace, discard, flips, scores, game over
}

//
// Bot choices
//

// a card of this value, the copy'th of the eight
internal u8
card_of(s32 value, u32 copy) {
  if (value == HOLE_IN_ONE)
    return (u8)(13 * 8 + copy);
  return (u8)(value * 8 + copy);
}

// seat 0 to move, holding a deck card, with these cards in hand
internal Golf_Game
bot_position(const s32 hand[HAND_SIZE], u8 face_up, const s32 next_hand[HAND_SIZE], u8 next_face_up, s32 drawn) {
  Game_Events events;
  Golf_Game game = new_game(2, 1, 1, &events);
  tee_off(&game, &events);
  apply(&game, MOVE_DRAW_DECK, 0, &events);

  for (u32 i = 0; i < HAND_SIZE; i++) {
    game.seats[0].cards[i] = card_of(hand[i], i);
    game.seats[1].cards[i] = card_of(next_hand[i], i);
  }
  game.seats[0].face_up = face_up;
  game.seats[1].face_up = next_face_up;
  game.drawn_card = card_of(drawn, 7);

  return game;
}

internal void
test_bot_choices() {
  u64 rng = 1;
  s32 nothing[HAND_SIZE] = { 1, 1, 1, 1, 2, 2, 2, 2 };

  // completes a column
  s32 hand[HAND_SIZE] = { 9, 12, 3, 4, 5, 6, 7, 8 };
  Golf_Game game = bot_position(hand, 0x03, nothing, 0, 9);
  Move move = bot_choose_move(&game, 0, &rng);
  CHECK(move.kind == MOVE_REPLACE && move.card == 4);

  // swaps out the highest card
  game = bot_position(hand, 0x03, nothing, 0, 2);
  move = bot_choose_move(&game, 0, &rng);
  CHECK(move.kind == MOVE_REPLACE && move.card == 1);

  // throws away a bad card
  game = bot_position(hand, 0x03, nothing, 0, 11);
  move = bot_choose_move(&game, 0, &rng);
  CHECK(move.kind == MOVE_DISCARD_DRAWN);

  // but not one that completes a column for the next player
  s32 next[HAND_SIZE] = { 9, 1, 1, 1, 2, 2, 2, 2 };
  game = bot_position(hand, 0x00, next, 0x01, 9);
  move = bot_choose_move(&game, 0, &rng);
  CHECK(move.kind == MOVE_REPLACE);
}

//
// Whole games
//

struct Game_Stats {
  u64 moves;
  u64 holes;
  u64 reshuffles;
  u64 skips;
  u32 longest_hole;
  u32 most_events;
  s64 total_score;
  u64 scores;
};

// Plays one game to the end. Seats in bot_mask play with the bot, the rest at random.
internal bool8
play_game(u64 seed, u32 players, u32 holes, u32 bot_mask, Game_Stats *stats) {
  Game_Events events;
  Golf_Game game = new_game(players, seed, holes, &events);
  u64 rng = seed * 31 + 1;
  u32 hole_moves = 0;

  while (!game_is_over(&game)) {
    if (game.round == ROUND_HOLE_OVER) {
      if (!EXPECT(game_next_hole(&game, &events)))
        return false;
      hole_moves = 0;
    }

    u8 seat = pick_mover(&game, &rng);
    Move moves[MAX_LEGAL_MOVES];
    u32 count = game_legal_moves(&game, seat, moves);
    if (!EXPECT(count > 0))
      return false;

    Move move;
    if ((bot_mask >> seat) & 1)
      move = bot_choose_move(&game, seat, &rng);
    else
      move = moves[pcg32_bounded(&rng, count)];

    if (!EXPECT(game_apply(&game, move, &events)))
      return false;
    if (!EXPECT(cards_conserved(&game)))
      return false;

    stats->moves++;
    stats->skips += move.kind == MOVE_SKIP;
    stats->reshuffles += count_events(&events, EVENT_RESHUFFLE);
    if (events.count > stats->most_events)
      stats->most_events = events.count;

    hole_moves++;
    if (hole_moves > stats->longest_hole)
      stats->longest_hole = hole_moves;
    if (!EXPECT(hole_moves < 5000)) // a stuck hole
      return false;

    if (game.round == ROUND_HOLE_OVER) {
      stats->holes++;
      for (u32 i = 0; i < players; i++) {
        stats->total_score += game.seats[i].hole_scores[game.hole];
        stats->scores++;
      }
    }
  }

  return EXPECT(game.hole + 1u == holes) && EXPECT(game_winners(&game) != 0);
}

// swapping cards a bot cannot see must not change what it does
internal void
test_bots_do_not_peek() {
  u64 compared = 0;

  for (u32 g = 0; g < 200; g++) {
    Game_Events events;
    Golf_Game game = new_game(2 + g % 5, g + 500, 1, &events);
    u64 rng = g;
    u64 shuffle_rng = g * 7 + 3;

    while (game.round != ROUND_HOLE_OVER) {
      // shuffle the face down cards and the draw pile among themselves
      Golf_Game blind = game;
      u8 *hidden[DECK_SIZE];
      u32 hidden_count = 0;
      for (u32 i = 0; i < MAX_SEATS; i++) {
        if (blind.seats[i].kind == SEAT_EMPTY)
          continue;
        for (u32 c = 0; c < HAND_SIZE; c++) {
          if (!seat_is_face_up(&blind.seats[i], c))
            hidden[hidden_count++] = &blind.seats[i].cards[c];
        }
      }
      for (u32 i = 0; i < blind.draw_count; i++) {
        hidden[hidden_count++] = &blind.draw_pile[i];
      }
      for (u32 i = hidden_count; i > 1; i--) {
        u32 j = pcg32_bounded(&shuffle_rng, i);
        u8 temp = *hidden[i - 1];
        *hidden[i - 1] = *hidden[j];
        *hidden[j] = temp;
      }

      u8 seat = pick_mover(&game, &shuffle_rng);
      u64 blind_rng = rng;
      Move move = bot_choose_move(&game, seat, &rng);
      Move blind_move = bot_choose_move(&blind, seat, &blind_rng);
      compared++;
      if (!EXPECT(memcmp(&move, &blind_move, sizeof(move)) == 0 && rng == blind_rng))
        return;

      if (!EXPECT(game_apply(&game, move, &events)))
        return;
    }
  }

  CHECK(compared > 1000);
}

internal void
test_games() {
  Game_Stats random_stats = {};
  for (u32 g = 0; g < 1000; g++) {
    if (!play_game(g + 1, 2 + g % 5, 1 + g % 3, 0, &random_stats))
      break;
  }

  Game_Stats bot_stats = {};
  for (u32 g = 0; g < 10000; g++) {
    if (!play_game(g + 1, 2 + g % 5, DEFAULT_HOLES, 0x3F, &bot_stats))
      break;
  }
  CHECK(bot_stats.holes == 10000 * DEFAULT_HOLES);

  // a bot should comfortably beat random play
  u32 bot_wins = 0;
  u32 games = 500;
  Game_Stats versus_stats = {};
  for (u32 g = 0; g < games; g++) {
    Game_Events events;
    Golf_Game game = new_game(2, g + 9000, DEFAULT_HOLES, &events);
    u64 rng = g;
    while (!game_is_over(&game)) {
      if (game.round == ROUND_HOLE_OVER)
        game_next_hole(&game, &events);
      u8 seat = pick_mover(&game, &rng);
      Move moves[MAX_LEGAL_MOVES];
      u32 count = game_legal_moves(&game, seat, moves);
      Move move = seat == 0 ? bot_choose_move(&game, seat, &rng) : moves[pcg32_bounded(&rng, count)];
      game_apply(&game, move, &events);
      versus_stats.moves++;
    }
    bot_wins += game_winners(&game) == 1u;
  }
  CHECK(bot_wins > games * 9 / 10);

  printf("bot games: %llu holes, %llu moves, %llu skips, %llu reshuffles\n",
         bot_stats.holes, bot_stats.moves, bot_stats.skips, bot_stats.reshuffles);
  printf("  longest hole %u moves, most events in a move %u, mean hole score %.1f\n",
         bot_stats.longest_hole, bot_stats.most_events, (double)bot_stats.total_score / (double)bot_stats.scores);
  printf("random games: mean hole score %.1f, %llu reshuffles, most events in a move %u\n",
         (double)random_stats.total_score / (double)random_stats.scores, random_stats.reshuffles, random_stats.most_events);
  printf("bot beat a random player in %u of %u games\n", bot_wins, games);
}

//
// Table layout
//

// do two cards lying flat overlap when seen from above?
internal bool8
cards_overlap(const Table_Card *a, const Table_Card *b) {
  const Table_Card *cards[2] = { a, b };
  Vector3 corners[2][4];
  for (u32 n = 0; n < 2; n++) {
    for (u32 i = 0; i < 4; i++) {
      Vector3 offset = { (i & 1 ? 0.5f : -0.5f) * CARD_WIDTH, 0, (i & 2 ? 0.5f : -0.5f) * CARD_HEIGHT };
      corners[n][i] = cards[n]->position + table_rotate(offset, cards[n]->yaw);
    }
  }

  // rectangles are apart if some side of either one separates them
  for (u32 n = 0; n < 2; n++) {
    for (u32 side = 0; side < 2; side++) {
      Vector3 axis = table_rotate(side ? Vector3{ 1, 0, 0 } : Vector3{ 0, 0, 1 }, cards[n]->yaw);
      float32 low[2] = { 1e9f, 1e9f }, high[2] = { -1e9f, -1e9f };
      for (u32 m = 0; m < 2; m++) {
        for (u32 i = 0; i < 4; i++) {
          float32 d = dot_product(corners[m][i], axis);
          if (d < low[m]) low[m] = d;
          if (d > high[m]) high[m] = d;
        }
      }
      if (high[0] < low[1] || high[1] < low[0])
        return false;
    }
  }
  return true;
}

internal void
test_table() {
  Table_Layout layout;

  for (u32 players = MIN_PLAYERS; players <= MAX_SEATS; players++) {
    Golf_Game game = {};
    for (u32 i = 0; i < players; i++) {
      game_add_seat(&game, SEAT_BOT, "Bot");
    }
    Game_Events events;
    game_start(&game, players, 1, &events);

    // teeing off: the viewer can flip any of its cards, nothing else is lit
    table_build_layout(&game, 0, &layout);
    CHECK(layout.count == players * HAND_SIZE + 2);
    for (u32 i = 0; i < layout.count; i++) {
      const Table_Card *card = &layout.cards[i];
      EXPECT(card->highlight == (card->id < HAND_SIZE));
      if (card->roll != 0)
        EXPECT(card->face == 0); // a face down card must not carry its value
    }

    // nothing on the table overlaps
    for (u32 a = 0; a < layout.count; a++) {
      for (u32 b = a + 1; b < layout.count; b++) {
        EXPECT(!cards_overlap(&layout.cards[a], &layout.cards[b]));
      }
    }

    // every hand is on screen, whatever the window shape and whoever is looking
    float32 aspects[] = { 0.5f, 1.0f, 1.5f, 2.4f };
    for (u32 a = 0; a < ARRAY_COUNT(aspects); a++) {
      for (u32 viewer = 0; viewer < players; viewer++) {
        Table_Camera camera = table_camera(&layout, layout.seat_yaw[viewer], aspects[a]);
        float32 widest = 0;
        for (u32 i = 0; i < players * HAND_SIZE; i++) {
          Vector4 clip = transform_point(camera.view_projection, layout.cards[i].position);
          EXPECT(clip.w > 0);
          float32 x = fabsf(clip.x / clip.w), y = fabsf(clip.y / clip.w);
          EXPECT(x < 1 && y < 1);
          if (x > widest) widest = x;
          if (y > widest) widest = y;
        }
        CHECK(widest > 0.6f); // and not lost in the distance
      }
    }

    // the viewer's own hand is at the bottom of the screen
    Table_Camera camera = table_camera(&layout, layout.seat_yaw[1], 1.5f);
    Vector4 own = transform_point(camera.view_projection, layout.cards[HAND_SIZE].position);
    CHECK(own.y / own.w > 0.1f); // positive is the lower half, though the HUD keeps the very bottom free
  }

  // a drawn card is held up, and taking it from the deck lets it be discarded
  Golf_Game game = {};
  game_add_seat(&game, SEAT_BOT, "a");
  game_add_seat(&game, SEAT_BOT, "b");
  Game_Events events;
  game_start(&game, 7, 1, &events);
  for (u8 seat = 0; seat < 2; seat++) {
    CHECK(game_apply(&game, { MOVE_FLIP, 0, seat }, &events));
    CHECK(game_apply(&game, { MOVE_FLIP, 1, seat }, &events));
  }
  CHECK(game_apply(&game, { MOVE_DRAW_DECK, 0, game.active_seat }, &events));
  table_build_layout(&game, game.active_seat, &layout);
  CHECK(layout.count == 2 * HAND_SIZE + 3);
  for (u32 i = 0; i < layout.count; i++) {
    if (layout.cards[i].id == TABLE_DISCARD_PILE_ID)
      CHECK(layout.cards[i].highlight);
    if (layout.cards[i].id == TABLE_DRAW_PILE_ID)
      CHECK(!layout.cards[i].highlight);
    if (layout.cards[i].id == TABLE_HELD_CARD_ID)
      CHECK(layout.cards[i].position.y > 0.5f && layout.cards[i].roll == 0);
  }

  // the Hole-in-One is the last picture in the atlas
  Table_Card card = {};
  table_set_face(&card, DECK_SIZE - 1);
  CHECK(card.face == 13);
}

// whether something that looks like this card is where it was
internal bool8
layout_shows(const Table_Layout *layout, const Table_Card *card) {
  for (u32 i = 0; i < layout->count; i++) {
    const Table_Card *other = &layout->cards[i];
    // the picture of a face down card is against the table, it may already be the new one
    bool8 face_down = fabsf(card->roll - PI) < 0.001f;
    if (!other->hidden && (face_down || other->face == card->face) &&
        fabsf(other->position.x - card->position.x) < 0.001f &&
        fabsf(other->position.z - card->position.z) < 0.001f &&
        fabsf(remainderf(other->yaw - card->yaw, 2 * PI)) < 0.001f &&
        fabsf(other->roll - card->roll) < 0.001f)
      return true;
  }
  return false;
}

// every move of some bot games: the animation starts on the old table and ends on the new one
internal void
test_anim() {
  Anim anim;
  Table_Layout before, after, shown;
  u64 bot_rng = 3;
  u32 most_tracks = 0;
  float32 longest = 0;
  bool8 saw_reshuffle = false;

  for (u32 players = MIN_PLAYERS; players <= MAX_SEATS; players++) {
    Golf_Game game = {};
    for (u32 i = 0; i < players; i++) {
      game_add_seat(&game, SEAT_BOT, "Bot");
    }
    Game_Events events;
    game_start(&game, players, 3, &events);

    for (u32 step = 0; step < 2000 && !game_is_over(&game); step++) {
      u8 viewer = game.active_seat;
      if (game.round == ROUND_FLIP) {
        Move moves[MAX_LEGAL_MOVES];
        while (!game_legal_moves(&game, viewer, moves))
          viewer = game_next_seat(&game, viewer);
      }
      table_build_layout(&game, viewer, &before);

      bool8 dealt = game.round == ROUND_HOLE_OVER;
      if (dealt)
        game_next_hole(&game, &events);
      else
        game_apply(&game, bot_choose_move(&game, viewer, &bot_rng), &events);
      for (u32 i = 0; i < events.count; i++) {
        saw_reshuffle |= events.events[i].kind == EVENT_RESHUFFLE;
      }

      table_build_layout(&game, game.active_seat, &after);
      anim_queue(&anim, &before, &after, &events, viewer, game.active_seat);
      if (anim.count > most_tracks) most_tracks = anim.count;
      if (anim.end > longest) longest = anim.end;

      // at the start the table looks the way it did, so nothing jumps or gives itself away
      shown = after;
      anim_apply(&anim, &shown);
      if (!dealt && anim_busy(&anim)) {
        for (u32 i = 0; i < before.count; i++) {
          EXPECT(layout_shows(&shown, &before.cards[i]));
        }
        CHECK(fabsf(remainderf(anim_camera_yaw(&anim, 0) - before.seat_yaw[viewer], 2 * PI)) < 0.001f);
      }

      while (anim_busy(&anim)) {
        shown = after;
        anim_apply(&anim, &shown);
        for (u32 i = 0; i < shown.count; i++) {
          EXPECT(shown.cards[i].position.y > 0);
          EXPECT(!shown.cards[i].highlight);
        }
        anim_advance(&anim, 1.0f / 60);
      }

      shown = after;
      anim_apply(&anim, &shown);
      EXPECT(memcmp(&shown, &after, sizeof(shown)) == 0);
    }
    CHECK(game_is_over(&game));
  }

  printf("animation: longest move %.2f s, most tracks %u%s\n", longest, most_tracks, saw_reshuffle ? "" : ", no reshuffle");

  // a reshuffle is rare in a real game, so stage one
  Golf_Game game = {};
  game_add_seat(&game, SEAT_BOT, "a");
  game_add_seat(&game, SEAT_BOT, "b");
  Game_Events events;
  game_start(&game, 11, 1, &events);
  for (u8 seat = 0; seat < 2; seat++) {
    game_apply(&game, { MOVE_FLIP, 0, seat }, &events);
    game_apply(&game, { MOVE_FLIP, 1, seat }, &events);
  }
  while (game.draw_count > 0) {
    game.discard_pile[game.discard_count++] = game.draw_pile[--game.draw_count];
  }
  table_build_layout(&game, game.active_seat, &before);
  CHECK(game_apply(&game, { MOVE_DRAW_DECK, 0, game.active_seat }, &events));
  CHECK(events.count == 2 && events.events[0].kind == EVENT_RESHUFFLE);
  table_build_layout(&game, game.active_seat, &after);
  anim_queue(&anim, &before, &after, &events, game.active_seat, game.active_seat);
  CHECK(fabsf(anim.end - (ANIM_SHUFFLE_TIME + ANIM_DRAW_TIME)) < 0.001f);
  shown = after;
  anim_apply(&anim, &shown);
  CHECK(table_find_card(&shown, TABLE_FLYING_CARD_ID) != NULL);
}


//
// Input: what can be pointed at, and what pointing at it does
//

// the screen position of the middle of a card's top face, in clip space
internal Vector2
screen_point(const Table_Camera *camera, const Table_Card *card) {
  Vector3 top = card->position;
  top.y += card->thickness / 2.0f;
  Vector4 clip = transform_point(camera->view_projection, top);
  return { clip.x / clip.w, clip.y / clip.w };
}

internal void
test_control() {
  Table_Layout layout;

  // clicking the middle of any lit card picks it, and nothing else does
  for (u32 players = MIN_PLAYERS; players <= MAX_SEATS; players++) {
    Golf_Game game = {};
    for (u32 i = 0; i < players; i++) {
      game_add_seat(&game, SEAT_BOT, "Bot");
    }
    Game_Events events;
    game_start(&game, players, 1, &events);

    float32 aspects[] = { 0.6f, 1.5f, 2.2f };
    for (u32 a = 0; a < ARRAY_COUNT(aspects); a++) {
      for (u8 viewer = 0; viewer < players; viewer++) {
        table_build_layout(&game, viewer, &layout);
        Table_Camera camera = table_camera(&layout, layout.seat_yaw[viewer], aspects[a]);

        u32 picked = 0;
        for (u32 i = 0; i < layout.count; i++) {
          Vector2 at = screen_point(&camera, &layout.cards[i]);
          s32 id = table_pick(&layout, &camera, at.x, at.y);
          if (layout.cards[i].highlight) {
            EXPECT(id == layout.cards[i].id);
            picked++;
          } else {
            EXPECT(id != layout.cards[i].id); // only lit cards can be picked
          }
        }
        CHECK(picked == HAND_SIZE);
        CHECK(table_pick(&layout, &camera, 0.99f, -0.99f) == -1); // the corner of the window
      }
    }
  }

  // holding a point just inside and outside the edge of a card
  {
    Golf_Game game = {};
    game_add_seat(&game, SEAT_BOT, "a");
    game_add_seat(&game, SEAT_BOT, "b");
    Game_Events events;
    game_start(&game, 5, 1, &events);
    table_build_layout(&game, 0, &layout);
    Table_Camera camera = table_camera(&layout, layout.seat_yaw[0], 1.5f);

    Table_Card *card = table_find_card(&layout, TABLE_CARD_ID(0, 5));
    Vector3 inside = card->position + table_rotate({ CARD_WIDTH * 0.45f, 0, CARD_HEIGHT * 0.45f }, card->yaw);
    Vector3 outside = card->position + table_rotate({ CARD_WIDTH * 0.62f, 0, 0 }, card->yaw); // in the gap
    inside.y += card->thickness / 2.0f;
    outside.y += card->thickness / 2.0f;
    Vector4 a = transform_point(camera.view_projection, inside);
    Vector4 b = transform_point(camera.view_projection, outside);
    CHECK(table_pick(&layout, &camera, a.x / a.w, a.y / a.w) == TABLE_CARD_ID(0, 5));
    CHECK(table_pick(&layout, &camera, b.x / b.w, b.y / b.w) == -1);
  }

  // The lit cards are the targets, every target has a legal move and each move has a target.
  // A "human" plays whole games through the control layer against bots.
  u32 moves_made = 0, skips = 0, navigations = 0, games_done = 0;
  for (u32 g = 0; g < 300; g++) {
    u32 players = 2 + g % 5;
    Game_Events events;
    Golf_Game game = {};
    game_add_seat(&game, SEAT_LOCAL, "You");
    for (u32 i = 1; i < players; i++) {
      game_add_seat(&game, SEAT_BOT, "Bot");
    }
    game_start(&game, g + 77, 1 + g % 3, &events);

    u64 rng = g + 5;
    s32 focus = TARGET_NONE;
    u32 guard = 0;

    while (!game_is_over(&game) && guard++ < 5000) {
      if (game.round == ROUND_HOLE_OVER) {
        game_next_hole(&game, &events);
        continue;
      }

      u32 mask = control_targets(&game, 0);

      // the table shows exactly the targets the seat can act on
      table_build_layout(&game, 0, &layout);
      for (u32 i = 0; i < layout.count; i++) {
        s32 target = control_target_of_card(layout.cards[i].id, 0);
        if (target >= 0)
          EXPECT(layout.cards[i].highlight == (bool8)((mask >> target) & 1));
        else
          EXPECT(!layout.cards[i].highlight);
      }

      // prompts always say something, and never overrun
      char prompt[160];
      for (u32 device = 0; device < INPUT_TYPE_COUNT; device++) {
        control_prompt(&game, 0, device, prompt, sizeof(prompt));
        EXPECT(prompt[0] != 0);
        char small[6];
        control_prompt(&game, 0, device, small, sizeof(small));
        EXPECT(strlen(small) < sizeof(small));
      }

      if (mask) {
        // the focus lands on something lit, and every lit target can be reached from it
        focus = control_default_focus(mask);
        EXPECT(focus >= 0 && ((mask >> focus) & 1));

        u32 reached = 1u << focus;
        for (u32 pass = 0; pass < TARGET_COUNT; pass++) {
          for (s32 target = 0; target < TARGET_COUNT; target++) {
            if (!((reached >> target) & 1))
              continue;
            for (u32 dir = 0; dir < 4; dir++) {
              s32 next = control_navigate(mask, target, dir);
              EXPECT(next >= 0 && ((mask >> next) & 1));
              reached |= 1u << next;
              navigations++;
            }
          }
        }
        EXPECT(reached == mask);

        // from a target that is not lit the focus recovers
        for (s32 target = 0; target < TARGET_COUNT; target++) {
          if (!((mask >> target) & 1))
            EXPECT(control_navigate(mask, target, FOCUS_LEFT) == control_default_focus(mask));
        }

        // every lit target is a legal move, every unlit one is not
        for (s32 target = 0; target < TARGET_COUNT; target++) {
          Move move;
          bool8 has_move = control_move_for_target(&game, 0, target, &move);
          EXPECT(has_move == (bool8)((mask >> target) & 1));
          if (has_move)
            EXPECT(game_move_is_legal(&game, move) && move.seat == 0);
        }

        // choose a random lit target, now and then the skip instead
        Move move;
        if (control_skip_move(&game, 0, &move) && pcg32_bounded(&rng, 2)) {
          skips++;
        } else {
          u32 lit[TARGET_COUNT];
          u32 lit_count = 0;
          for (u32 t = 0; t < TARGET_COUNT; t++) {
            if ((mask >> t) & 1)
              lit[lit_count++] = t;
          }
          EXPECT(control_move_for_target(&game, 0, (s32)lit[pcg32_bounded(&rng, lit_count)], &move));
        }
        EXPECT(game_apply(&game, move, &events));
        moves_made++;
        continue;
      }

      // nothing to do: the bots go
      u8 seat = pick_mover(&game, &rng);
      Move moves[MAX_LEGAL_MOVES];
      if (seat == 0 || !game_legal_moves(&game, seat, moves)) {
        // the human is done teeing off and the bots have too
        EXPECT(game.round != ROUND_FLIP);
        break;
      }
      EXPECT(game_apply(&game, bot_choose_move(&game, seat, &rng), &events));
    }
    games_done += game_is_over(&game);
  }
  CHECK(games_done == 300);

  // the grid, by hand
  u32 all_cards = (1u << HAND_SIZE) - 1;
  CHECK(control_navigate(all_cards, 0, FOCUS_RIGHT) == 1);
  CHECK(control_navigate(all_cards, 0, FOCUS_DOWN) == 4);
  CHECK(control_navigate(all_cards, 5, FOCUS_UP) == 1);
  CHECK(control_navigate(all_cards, 0, FOCUS_LEFT) == 0);  // the edge stays put
  CHECK(control_navigate(all_cards, 3, FOCUS_RIGHT) == 3);
  CHECK(control_navigate(all_cards, 7, FOCUS_DOWN) == 7);
  u32 piles = (1u << TARGET_DRAW_PILE) | (1u << TARGET_DISCARD_PILE);
  CHECK(control_default_focus(piles) == TARGET_DRAW_PILE);
  CHECK(control_navigate(piles, TARGET_DRAW_PILE, FOCUS_RIGHT) == TARGET_DISCARD_PILE);
  CHECK(control_navigate(piles, TARGET_DISCARD_PILE, FOCUS_LEFT) == TARGET_DRAW_PILE);
  CHECK(control_navigate(piles | all_cards, 1, FOCUS_UP) == TARGET_DRAW_PILE);
  CHECK(control_navigate(piles | all_cards, 3, FOCUS_UP) == TARGET_DISCARD_PILE);
  CHECK(control_navigate(piles | all_cards, TARGET_DRAW_PILE, FOCUS_DOWN) == 0 ||
        control_navigate(piles | all_cards, TARGET_DRAW_PILE, FOCUS_DOWN) == 1);
  // a hand with only two cards left to flip: the arrows jump the gap
  u32 two = (1u << 0) | (1u << 7);
  CHECK(control_navigate(two, 0, FOCUS_RIGHT) == 7);
  CHECK(control_navigate(two, 7, FOCUS_LEFT) == 0);
  CHECK(control_default_focus(0) == TARGET_NONE);
  CHECK(control_navigate(0, 3, FOCUS_UP) == TARGET_NONE);

  // card ids as seen by each seat
  CHECK(control_target_of_card(TABLE_CARD_ID(2, 6), 2) == 6);
  CHECK(control_target_of_card(TABLE_CARD_ID(2, 6), 1) == TARGET_NONE);
  CHECK(control_target_of_card(TABLE_DRAW_PILE_ID, 4) == TARGET_DRAW_PILE);
  CHECK(control_target_of_card(TABLE_DISCARD_PILE_ID, 4) == TARGET_DISCARD_PILE);
  CHECK(control_target_of_card(TABLE_HELD_CARD_ID, 0) == TARGET_NONE);

  printf("input: %u human moves, %u skips, %u focus moves checked\n", moves_made, skips, navigations);
}

int main() {
  test_scoring();
  test_setup();
  test_turns();
  test_putting_out();
  test_reshuffle();
  test_winners();
  test_most_events();
  test_bot_choices();
  test_bots_do_not_peek();
  test_games();
  test_table();
  test_anim();
  test_control();

  printf("%u checks, %u failed\n", checks_run, checks_failed);
  return checks_failed ? 1 : 0;
}
