#ifndef GOLF_GAME_H
#define GOLF_GAME_H

/*
The rules of the game. Plain data and plain functions, with no SDL, Vulkan or
Steam calls, so bots, the network host and the tests all share it.

A card is its index in the deck (0 to 107). A hand is 2 rows of 4:

  0 1 2 3
  4 5 6 7
*/

#define MAX_SEATS       6
#define MIN_PLAYERS     2
#define HAND_SIZE       8
#define HAND_COLUMNS    4
#define TEE_OFF_CARDS   2
#define DECK_SIZE     108
#define MAX_HOLES      20
#define DEFAULT_HOLES   9
#define MAX_NAME_SIZE  32

#define HOLE_IN_ONE   (-5)
#define MIN_CARD_VALUE HOLE_IN_ONE
#define MAX_CARD_VALUE 12

// 2 moves per card at most, plus the two piles
#define MAX_LEGAL_MOVES (HAND_SIZE + 2)
// the last move of a 6 player hole reveals about 30 cards
#define MAX_GAME_EVENTS 64

enum Seat_Kind {
  SEAT_EMPTY,
  SEAT_LOCAL,
  SEAT_REMOTE,
  SEAT_BOT,
};

enum Round_Type {
  ROUND_FLIP,    // everyone turns over two cards, all at the same time
  ROUND_REGULAR,
  ROUND_FINAL,   // someone put out, everyone else gets one more turn
  ROUND_HOLE_OVER,
};

enum Turn_Stage {
  STAGE_SELECT_PILE, // draw from the deck or take the top discard
  STAGE_SELECT_CARD, // replace a card, or discard what came from the deck
  STAGE_FLIP_CARD,   // turn a card over
};

enum Move_Kind {
  MOVE_DRAW_DECK,
  MOVE_TAKE_DISCARD,
  MOVE_REPLACE,
  MOVE_DISCARD_DRAWN,
  MOVE_FLIP,
  MOVE_SKIP,
};

enum Event_Kind {
  EVENT_DEAL,
  EVENT_FLIP,        // seat, card = position, value
  EVENT_DRAW,        // seat, card = Draw_Source, value
  EVENT_REPLACE,     // seat, card = position, value of the card now there
  EVENT_DISCARD,     // seat, value of the new top discard
  EVENT_RESHUFFLE,
  EVENT_NEXT_TURN,   // seat
  EVENT_FINAL_ROUND, // seat that put out
  EVENT_HOLE_SCORED, // seat, value = score for the hole
  EVENT_GAME_OVER,
};

enum Draw_Source {
  DRAW_FROM_DECK,
  DRAW_FROM_DISCARD,
};

struct Move {
  u8 kind;
  u8 card; // position in the hand, for MOVE_REPLACE and MOVE_FLIP
  u8 seat;
};

struct Game_Event {
  u8 kind;
  u8 seat;
  u8 card;
  s8 value;
};

struct Game_Events {
  u32 count;
  Game_Event events[MAX_GAME_EVENTS];
};

struct Seat {
  u8 kind;
  char name[MAX_NAME_SIZE];
  u64 steam_id;

  u8 cards[HAND_SIZE];
  u8 face_up; // bit per position

  s16 hole_scores[MAX_HOLES];
  s32 total;
};

// All zeros is an empty game.
struct Golf_Game {
  Seat seats[MAX_SEATS];

  u8 draw_pile[DECK_SIZE];    // the top card is the last one
  u8 discard_pile[DECK_SIZE];
  u8 draw_count;
  u8 discard_count;

  u8 active_seat;   // whose turn it is, unused while teeing off
  u8 starting_seat;
  u8 round;
  u8 stage;

  u8 drawn_card;      // held by the active player during STAGE_SELECT_CARD
  u8 drawn_from_deck;
  u8 last_turns;      // players still to take their last turn

  u8 hole;            // counted from 0
  u8 holes_total;

  u64 rng_state;
};

static_assert(sizeof(Move) == 3, "Move is sent over the network");
static_assert(sizeof(Game_Event) == 4, "Game_Event is sent over the network");
static_assert(sizeof(Golf_Game) < 2048, "Golf_Game should stay small");

#endif // GOLF_GAME_H
