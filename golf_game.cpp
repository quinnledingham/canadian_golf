//
// Random numbers (PCG32)
//

internal u32
pcg32_next(u64 *state) {
  u64 old = *state;
  *state = old * 6364136223846793005ULL + 1442695040888963407ULL;

  u32 xorshifted = (u32)(((old >> 18u) ^ old) >> 27u);
  u32 rotation = (u32)(old >> 59u);
  return (xorshifted >> rotation) | (xorshifted << ((32u - rotation) & 31u));
}

// 0 to bound - 1, without modulo bias
internal u32
pcg32_bounded(u64 *state, u32 bound) {
  u32 threshold = (0u - bound) % bound;
  for (;;) {
    u32 value = pcg32_next(state);
    if (value >= threshold)
      return value % bound;
  }
}

internal void
shuffle_cards(u8 *cards, u32 count, u64 *rng) {
  for (u32 i = count; i > 1; i--) {
    u32 j = pcg32_bounded(rng, i);
    u8 temp = cards[i - 1];
    cards[i - 1] = cards[j];
    cards[j] = temp;
  }
}

//
// Cards and scoring
//

// eight each of 0 to 12, then four Hole-in-Ones
internal s32
golf_card_value(u8 card) {
  if (card >= 13 * 8)
    return HOLE_IN_ONE;
  return card / 8;
}

/*
Each card scores its value. A column of two matching cards scores 0, except a
column of two Hole-in-Ones keeps its -10. Two or more matched columns of the
same value earn a bonus, wherever they are in the hand.
*/
internal s32
golf_score_values(const s32 values[HAND_SIZE]) {
  s32 score = 0;
  u32 matched_columns[MAX_CARD_VALUE - MIN_CARD_VALUE + 1] = {};

  for (u32 column = 0; column < HAND_COLUMNS; column++) {
    s32 top = values[column];
    s32 bottom = values[column + HAND_COLUMNS];

    if (top == bottom) {
      matched_columns[top - MIN_CARD_VALUE]++;
      if (top != HOLE_IN_ONE)
        continue;
    }

    score += top + bottom;
  }

  for (u32 i = 0; i < ARRAY_COUNT(matched_columns); i++) {
    switch (matched_columns[i]) {
      case 2: score -= 10; break;
      case 3: score -= 15; break;
      case 4: score -= 20; break;
    }
  }

  return score;
}

internal s32
golf_score_hand(const u8 cards[HAND_SIZE]) {
  s32 values[HAND_SIZE];
  for (u32 i = 0; i < HAND_SIZE; i++) {
    values[i] = golf_card_value(cards[i]);
  }
  return golf_score_values(values);
}

internal bool8
seat_is_face_up(const Seat *seat, u32 position) {
  return (seat->face_up >> position) & 1;
}

internal u32
seat_face_down_count(const Seat *seat) {
  u32 count = 0;
  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (!seat_is_face_up(seat, i))
      count++;
  }
  return count;
}

//
// Setup
//

internal u32
game_player_count(const Golf_Game *game) {
  u32 count = 0;
  for (u32 i = 0; i < MAX_SEATS; i++) {
    if (game->seats[i].kind != SEAT_EMPTY)
      count++;
  }
  return count;
}

// the next taken seat clockwise from this one
internal u8
game_next_seat(const Golf_Game *game, u8 seat) {
  for (u32 i = 1; i <= MAX_SEATS; i++) {
    u8 next = (u8)((seat + i) % MAX_SEATS);
    if (game->seats[next].kind != SEAT_EMPTY)
      return next;
  }
  return seat;
}

// returns the seat taken, or -1 if the table is full
internal s32
game_add_seat(Golf_Game *game, u8 kind, const char *name) {
  for (u32 i = 0; i < MAX_SEATS; i++) {
    Seat *seat = &game->seats[i];
    if (seat->kind != SEAT_EMPTY)
      continue;

    *seat = {};
    seat->kind = kind;
    for (u32 c = 0; c < MAX_NAME_SIZE - 1 && name[c]; c++) {
      seat->name[c] = name[c];
    }
    return (s32)i;
  }

  return -1;
}

internal void
game_push_event(Game_Events *events, u8 kind, u8 seat, u8 card, s32 value) {
  ASSERT(events->count < MAX_GAME_EVENTS);
  events->events[events->count++] = { kind, seat, card, (s8)value };
}

internal void
game_push_discard(Golf_Game *game, u8 card, u8 seat, Game_Events *events) {
  game->discard_pile[game->discard_count++] = card;
  game_push_event(events, EVENT_DISCARD, seat, 0, golf_card_value(card));
}

internal void
game_deal_hole(Golf_Game *game, Game_Events *events) {
  for (u32 i = 0; i < DECK_SIZE; i++) {
    game->draw_pile[i] = (u8)i;
  }
  shuffle_cards(game->draw_pile, DECK_SIZE, &game->rng_state);
  game->draw_count = DECK_SIZE;
  game->discard_count = 0;

  for (u32 i = 0; i < MAX_SEATS; i++) {
    Seat *seat = &game->seats[i];
    seat->face_up = 0;
    if (seat->kind == SEAT_EMPTY)
      continue;

    for (u32 c = 0; c < HAND_SIZE; c++) {
      seat->cards[c] = game->draw_pile[--game->draw_count];
    }
  }

  game->active_seat = game->starting_seat;
  game->round = ROUND_FLIP;
  game->stage = STAGE_FLIP_CARD;
  game->drawn_card = 0;
  game->drawn_from_deck = 0;
  game->last_turns = 0;

  game_push_event(events, EVENT_DEAL, game->starting_seat, 0, 0);
  game_push_discard(game, game->draw_pile[--game->draw_count], game->starting_seat, events);
}

// Starts the first hole. Needs the seats filled.
internal bool8
game_start(Golf_Game *game, u64 seed, u32 holes_total, Game_Events *events) {
  events->count = 0;

  if (game_player_count(game) < MIN_PLAYERS || holes_total < 1 || holes_total > MAX_HOLES)
    return false;

  for (u32 i = 0; i < MAX_SEATS; i++) {
    Seat *seat = &game->seats[i];
    seat->total = 0;
    for (u32 h = 0; h < MAX_HOLES; h++) {
      seat->hole_scores[h] = 0;
    }
  }

  game->rng_state = seed;
  game->hole = 0;
  game->holes_total = (u8)holes_total;
  game->starting_seat = game_next_seat(game, MAX_SEATS - 1); // the first taken seat

  game_deal_hole(game, events);
  return true;
}

internal bool8
game_is_over(const Golf_Game *game) {
  return game->holes_total > 0 && game->round == ROUND_HOLE_OVER && game->hole + 1 == game->holes_total;
}

internal bool8
game_next_hole(Golf_Game *game, Game_Events *events) {
  events->count = 0;

  if (game->round != ROUND_HOLE_OVER || game_is_over(game))
    return false;

  game->hole++;
  game->starting_seat = game_next_seat(game, game->starting_seat);

  game_deal_hole(game, events);
  return true;
}

// bit per seat: the lowest total, more than one if they tie
internal u32
game_winners(const Golf_Game *game) {
  u32 winners = 0;
  s32 best = 0;

  for (u32 i = 0; i < MAX_SEATS; i++) {
    const Seat *seat = &game->seats[i];
    if (seat->kind == SEAT_EMPTY)
      continue;

    if (!winners || seat->total < best) {
      winners = 1u << i;
      best = seat->total;
    } else if (seat->total == best) {
      winners |= 1u << i;
    }
  }

  return winners;
}

//
// Moves
//

// The legal moves for a seat. Returns how many there are.
// While teeing off every seat moves at once, after that only the active one.
internal u32
game_legal_moves(const Golf_Game *game, u8 seat_index, Move moves[MAX_LEGAL_MOVES]) {
  if (seat_index >= MAX_SEATS) // moves arrive over the network
    return 0;

  const Seat *seat = &game->seats[seat_index];
  if (seat->kind == SEAT_EMPTY || game->round == ROUND_HOLE_OVER)
    return 0;

  u32 count = 0;

  if (game->round == ROUND_FLIP) {
    if (HAND_SIZE - seat_face_down_count(seat) < TEE_OFF_CARDS) {
      for (u8 i = 0; i < HAND_SIZE; i++) {
        if (!seat_is_face_up(seat, i))
          moves[count++] = { MOVE_FLIP, i, seat_index };
      }
    }
    return count;
  }

  if (seat_index != game->active_seat)
    return 0;

  switch (game->stage) {
    case STAGE_SELECT_PILE: {
      moves[count++] = { MOVE_DRAW_DECK, 0, seat_index };
      if (game->discard_count > 0)
        moves[count++] = { MOVE_TAKE_DISCARD, 0, seat_index };
    } break;

    case STAGE_SELECT_CARD: {
      for (u8 i = 0; i < HAND_SIZE; i++) {
        moves[count++] = { MOVE_REPLACE, i, seat_index };
      }
      // a card taken from the discard pile has to be used
      if (game->drawn_from_deck && seat_face_down_count(seat) > 0)
        moves[count++] = { MOVE_DISCARD_DRAWN, 0, seat_index };
    } break;

    case STAGE_FLIP_CARD: {
      for (u8 i = 0; i < HAND_SIZE; i++) {
        if (!seat_is_face_up(seat, i))
          moves[count++] = { MOVE_FLIP, i, seat_index };
      }
      if (seat_face_down_count(seat) == 1)
        moves[count++] = { MOVE_SKIP, 0, seat_index };
    } break;
  }

  return count;
}

internal bool8
game_move_is_legal(const Golf_Game *game, Move move) {
  Move moves[MAX_LEGAL_MOVES];
  u32 count = game_legal_moves(game, move.seat, moves);

  for (u32 i = 0; i < count; i++) {
    if (moves[i].kind != move.kind)
      continue;
    if ((move.kind == MOVE_REPLACE || move.kind == MOVE_FLIP) && moves[i].card != move.card)
      continue;
    return true;
  }

  return false;
}

// when the draw pile runs out, the discard pile is shuffled into it, keeping its top card
internal void
game_reshuffle(Golf_Game *game, Game_Events *events) {
  u8 top = game->discard_pile[game->discard_count - 1];

  for (u32 i = 0; i + 1 < game->discard_count; i++) {
    game->draw_pile[game->draw_count++] = game->discard_pile[i];
  }
  shuffle_cards(game->draw_pile, game->draw_count, &game->rng_state);

  game->discard_pile[0] = top;
  game->discard_count = 1;

  game_push_event(events, EVENT_RESHUFFLE, game->active_seat, 0, 0);
}

internal void
game_flip_card(Golf_Game *game, u8 seat_index, u8 position, Game_Events *events) {
  Seat *seat = &game->seats[seat_index];
  seat->face_up |= (u8)(1u << position);
  game_push_event(events, EVENT_FLIP, seat_index, position, golf_card_value(seat->cards[position]));
}

// turns everything over and writes down the scores
internal void
game_finish_hole(Golf_Game *game, Game_Events *events) {
  for (u8 i = 0; i < MAX_SEATS; i++) {
    Seat *seat = &game->seats[i];
    if (seat->kind == SEAT_EMPTY)
      continue;

    for (u8 c = 0; c < HAND_SIZE; c++) {
      if (!seat_is_face_up(seat, c))
        game_flip_card(game, i, c, events);
    }
  }

  for (u8 i = 0; i < MAX_SEATS; i++) {
    Seat *seat = &game->seats[i];
    if (seat->kind == SEAT_EMPTY)
      continue;

    s32 score = golf_score_hand(seat->cards);
    seat->hole_scores[game->hole] = (s16)score;
    seat->total += score;
    game_push_event(events, EVENT_HOLE_SCORED, i, 0, score);
  }

  game->round = ROUND_HOLE_OVER;

  if (game_is_over(game))
    game_push_event(events, EVENT_GAME_OVER, game->active_seat, 0, 0);
}

internal void
game_end_turn(Golf_Game *game, Game_Events *events) {
  game->drawn_card = 0;
  game->drawn_from_deck = 0;

  if (game->round == ROUND_FINAL) {
    game->last_turns--;
  } else if (game->round == ROUND_REGULAR && seat_face_down_count(&game->seats[game->active_seat]) == 0) {
    game->round = ROUND_FINAL;
    game->last_turns = (u8)(game_player_count(game) - 1);
    game_push_event(events, EVENT_FINAL_ROUND, game->active_seat, 0, 0);
  }

  if (game->round == ROUND_FINAL && game->last_turns == 0) {
    game_finish_hole(game, events);
    return;
  }

  game->active_seat = game_next_seat(game, game->active_seat);
  game->stage = STAGE_SELECT_PILE;
  game_push_event(events, EVENT_NEXT_TURN, game->active_seat, 0, 0);
}

// once everyone has teed off, the starting seat takes the first turn
internal void
game_check_teed_off(Golf_Game *game, Game_Events *events) {
  for (u32 i = 0; i < MAX_SEATS; i++) {
    const Seat *seat = &game->seats[i];
    if (seat->kind != SEAT_EMPTY && HAND_SIZE - seat_face_down_count(seat) < TEE_OFF_CARDS)
      return;
  }

  game->round = ROUND_REGULAR;
  game->stage = STAGE_SELECT_PILE;
  game_push_event(events, EVENT_NEXT_TURN, game->active_seat, 0, 0);
}

// The only way a game changes during a hole. Does nothing if the move is illegal.
internal bool8
game_apply(Golf_Game *game, Move move, Game_Events *events) {
  events->count = 0;

  if (!game_move_is_legal(game, move))
    return false;

  Seat *seat = &game->seats[move.seat];

  switch (move.kind) {
    case MOVE_DRAW_DECK: {
      if (game->draw_count == 0)
        game_reshuffle(game, events);

      game->drawn_card = game->draw_pile[--game->draw_count];
      game->drawn_from_deck = 1;
      game->stage = STAGE_SELECT_CARD;
      game_push_event(events, EVENT_DRAW, move.seat, DRAW_FROM_DECK, golf_card_value(game->drawn_card));
    } break;

    case MOVE_TAKE_DISCARD: {
      game->drawn_card = game->discard_pile[--game->discard_count];
      game->drawn_from_deck = 0;
      game->stage = STAGE_SELECT_CARD;
      game_push_event(events, EVENT_DRAW, move.seat, DRAW_FROM_DISCARD, golf_card_value(game->drawn_card));
    } break;

    case MOVE_REPLACE: {
      u8 old = seat->cards[move.card];
      seat->cards[move.card] = game->drawn_card;
      seat->face_up |= (u8)(1u << move.card);
      game_push_event(events, EVENT_REPLACE, move.seat, move.card, golf_card_value(game->drawn_card));
      game_push_discard(game, old, move.seat, events);
      game_end_turn(game, events);
    } break;

    case MOVE_DISCARD_DRAWN: {
      game_push_discard(game, game->drawn_card, move.seat, events);
      game->drawn_card = 0;
      game->stage = STAGE_FLIP_CARD;
    } break;

    case MOVE_FLIP: {
      game_flip_card(game, move.seat, move.card, events);
      if (game->round == ROUND_FLIP)
        game_check_teed_off(game, events);
      else
        game_end_turn(game, events);
    } break;

    case MOVE_SKIP: {
      game_end_turn(game, events);
    } break;
  }

  return true;
}
