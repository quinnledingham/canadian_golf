//
// Bots. Ported from the 0.1 heuristic.
//
// A bot only looks at what a player at the table could see: face up cards, the
// card it drew and the top discard. It never reads a face down card.
//

#define BOT_LOW_CARD        6  // take a discard under this even without a pair
#define BOT_HIGH_CARD       8  // throw away a deck card over this
#define BOT_GOOD_SCORE     15  // happy to put out at or under this
#define BOT_WORST_UNKNOWN   5  // highest card worth placing on a face down one
#define BOT_BLOCK_LIMIT     9  // highest card worth keeping to deny the next player

struct Bot_Hand {
  s32 value[HAND_SIZE]; // only meaningful where face up
  bool8 up[HAND_SIZE];
  u32 face_down;
};

internal Bot_Hand
bot_look_at(const Seat *seat) {
  Bot_Hand hand = {};
  for (u32 i = 0; i < HAND_SIZE; i++) {
    hand.up[i] = seat_is_face_up(seat, i);
    if (hand.up[i])
      hand.value[i] = golf_card_value(seat->cards[i]);
    else
      hand.face_down++;
  }
  return hand;
}

inline u32
bot_partner(u32 position) {
  return (position + HAND_COLUMNS) % HAND_SIZE;
}

internal bool8
bot_is_paired(const Bot_Hand *hand, u32 position) {
  u32 partner = bot_partner(position);
  return hand->up[position] && hand->up[partner] && hand->value[position] == hand->value[partner];
}

// the score of the face up cards alone
internal s32
bot_visible_score(const Bot_Hand *hand) {
  s32 score = 0;
  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (hand->up[i] && (!bot_is_paired(hand, i) || hand->value[i] == HOLE_IN_ONE))
      score += hand->value[i];
  }
  return score;
}

// where a card of this value completes a pair, or -1
internal s32
bot_pair_position(const Bot_Hand *hand, s32 value) {
  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (hand->up[i] && hand->value[i] == value && !bot_is_paired(hand, i))
      return (s32)bot_partner(i);
  }
  return -1;
}

// would leaving this value on the discard pile let the next player make a pair?
internal bool8
bot_helps_next_player(const Golf_Game *game, s32 value) {
  Bot_Hand next = bot_look_at(&game->seats[game_next_seat(game, game->active_seat)]);
  return bot_pair_position(&next, value) >= 0;
}

/*
The highest face up card worth swapping for this value, or -1. Among equals,
prefer one whose discard does not help the next player.
*/
internal s32
bot_high_position(const Golf_Game *game, const Bot_Hand *hand, s32 value) {
  s32 best = -1;
  bool8 best_helps = false;

  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (!hand->up[i] || bot_is_paired(hand, i))
      continue;

    s32 old = hand->value[i];
    // middling cards are only swapped out for a zero or a Hole-in-One
    if (old <= value || (old <= 4 && value > 0))
      continue;

    bool8 helps = bot_helps_next_player(game, old);
    if (best < 0 || old > hand->value[best] || (old == hand->value[best] && best_helps && !helps)) {
      best = (s32)i;
      best_helps = helps;
    }
  }

  return best;
}

internal u32
bot_random_face_down(const Bot_Hand *hand, u64 *rng) {
  u32 pick = pcg32_bounded(rng, hand->face_down);
  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (!hand->up[i] && pick-- == 0)
      return i;
  }
  return 0;
}

// would filling this face down card put the bot out with a bad hand?
internal bool8
bot_ends_badly(const Golf_Game *game, const Bot_Hand *hand, u32 position, s32 value) {
  if (game->round != ROUND_REGULAR || hand->face_down != 1 || hand->up[position])
    return false;

  Bot_Hand after = *hand;
  after.up[position] = true;
  after.value[position] = value;
  return bot_visible_score(&after) > BOT_GOOD_SCORE;
}

// where to put the drawn card, or -1 to discard it
internal s32
bot_place_card(const Golf_Game *game, const Bot_Hand *hand, s32 value, u64 *rng) {
  bool8 from_deck = game->drawn_from_deck;

  s32 pair = bot_pair_position(hand, value);
  if (pair >= 0 && !bot_ends_badly(game, hand, (u32)pair, value))
    return pair;

  s32 high = bot_high_position(game, hand, value);
  s32 down = -1;
  if (hand->face_down > 0) {
    u32 position = bot_random_face_down(hand, rng);
    if (!bot_ends_badly(game, hand, position, value))
      down = (s32)position;
  }

  bool8 blocking = from_deck && value <= BOT_BLOCK_LIMIT && bot_helps_next_player(game, value);

  if (from_deck && value > BOT_HIGH_CARD && !blocking)
    return -1;
  if (high >= 0)
    return high;
  if (down >= 0 && (value <= BOT_WORST_UNKNOWN || (blocking && hand->face_down > 1)))
    return down;
  if (from_deck)
    return -1;

  // a discard has to go somewhere
  if (down >= 0)
    return down;
  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (hand->up[i] && !bot_is_paired(hand, i))
      return (s32)i;
  }
  return 0;
}

internal bool8
bot_wants_discard(const Golf_Game *game, const Bot_Hand *hand) {
  s32 value = golf_card_value(game->discard_pile[game->discard_count - 1]);

  s32 pair = bot_pair_position(hand, value);
  if (pair >= 0 && !bot_ends_badly(game, hand, (u32)pair, value))
    return true;

  if (value >= BOT_LOW_CARD)
    return false;

  // only if there is somewhere good to put it
  return bot_high_position(game, hand, value) >= 0
      || hand->face_down > 1
      || (hand->face_down == 1 && bot_visible_score(hand) + value <= BOT_GOOD_SCORE);
}

// The move for a seat, which must have at least one legal move.
// rng belongs to the bot, so bots never disturb the game's shuffles.
internal Move
bot_choose_move(const Golf_Game *game, u8 seat, u64 *rng) {
  Bot_Hand hand = bot_look_at(&game->seats[seat]);

  if (game->round == ROUND_FLIP)
    return { MOVE_FLIP, (u8)bot_random_face_down(&hand, rng), seat };

  switch (game->stage) {
    case STAGE_SELECT_PILE: {
      if (game->discard_count > 0 && bot_wants_discard(game, &hand))
        return { MOVE_TAKE_DISCARD, 0, seat };
      return { MOVE_DRAW_DECK, 0, seat };
    } break;

    case STAGE_SELECT_CARD: {
      s32 position = bot_place_card(game, &hand, golf_card_value(game->drawn_card), rng);
      if (position < 0 && hand.face_down > 0)
        return { MOVE_DISCARD_DRAWN, 0, seat };
      return { MOVE_REPLACE, (u8)(position < 0 ? 0 : position), seat };
    } break;

    default: {
      // Hold on to the last card with a bad hand. The 1 in 8 chance of turning
      // it over anyway means a table of stuck bots still finishes.
      if (game->round == ROUND_REGULAR && hand.face_down == 1
          && bot_visible_score(&hand) > BOT_GOOD_SCORE && pcg32_bounded(rng, 8) != 0)
        return { MOVE_SKIP, 0, seat };

      return { MOVE_FLIP, (u8)bot_random_face_down(&hand, rng), seat };
    } break;
  }
}
