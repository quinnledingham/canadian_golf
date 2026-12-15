// A bit per target the seat can act on right now.
internal u32
control_targets(const Golf_Game *game, u8 seat) {
  Move moves[MAX_LEGAL_MOVES];
  u32 count = game_legal_moves(game, seat, moves);

  u32 mask = 0;
  for (u32 i = 0; i < count; i++) {
    switch (moves[i].kind) {
      case MOVE_REPLACE:
      case MOVE_FLIP:          mask |= 1u << moves[i].card; break;
      case MOVE_DRAW_DECK:     mask |= 1u << TARGET_DRAW_PILE; break;
      case MOVE_TAKE_DISCARD:
      case MOVE_DISCARD_DRAWN: mask |= 1u << TARGET_DISCARD_PILE; break;
    }
  }
  return mask;
}

// The move that choosing this target makes, if there is one.
internal bool8
control_move_for_target(const Golf_Game *game, u8 seat, s32 target, Move *move) {
  if (target < 0 || target >= TARGET_COUNT)
    return false;

  Move moves[MAX_LEGAL_MOVES];
  u32 count = game_legal_moves(game, seat, moves);

  for (u32 i = 0; i < count; i++) {
    bool8 match = false;
    switch (moves[i].kind) {
      case MOVE_REPLACE:
      case MOVE_FLIP:          match = target == moves[i].card; break;
      case MOVE_DRAW_DECK:     match = target == TARGET_DRAW_PILE; break;
      case MOVE_TAKE_DISCARD:
      case MOVE_DISCARD_DRAWN: match = target == TARGET_DISCARD_PILE; break;
    }
    if (match) {
      *move = moves[i];
      return true;
    }
  }
  return false;
}

internal bool8
control_skip_move(const Golf_Game *game, u8 seat, Move *move) {
  Move moves[MAX_LEGAL_MOVES];
  u32 count = game_legal_moves(game, seat, moves);

  for (u32 i = 0; i < count; i++) {
    if (moves[i].kind == MOVE_SKIP) {
      *move = moves[i];
      return true;
    }
  }
  return false;
}

// The target a table card stands for, as seen by a seat.
internal s32
control_target_of_card(u32 card_id, u8 seat) {
  if (card_id == TABLE_DRAW_PILE_ID)
    return TARGET_DRAW_PILE;
  if (card_id == TABLE_DISCARD_PILE_ID)
    return TARGET_DISCARD_PILE;
  if (card_id >= (u32)TABLE_CARD_ID(seat, 0) && card_id < (u32)TABLE_CARD_ID(seat, HAND_SIZE))
    return (s32)(card_id - TABLE_CARD_ID(seat, 0));
  return TARGET_NONE;
}

// where the keys start: a pile if there is a choice of piles, else the first card
internal s32
control_default_focus(u32 mask) {
  for (s32 target = TARGET_DRAW_PILE; target < TARGET_COUNT; target++) {
    if ((mask >> target) & 1)
      return target;
  }
  for (s32 target = 0; target < HAND_SIZE; target++) {
    if ((mask >> target) & 1)
      return target;
  }
  return TARGET_NONE;
}

internal Vector2
control_grid_position(s32 target) {
  if (target == TARGET_DRAW_PILE)
    return { 0.5f, -1.0f };
  if (target == TARGET_DISCARD_PILE)
    return { 2.5f, -1.0f };
  return { (float32)(target % HAND_COLUMNS), (float32)(target / HAND_COLUMNS) };
}

// Moves the focus to the closest target in a direction, skipping what cannot be acted on.
// Stays put if there is nothing that way.
internal s32
control_navigate(u32 mask, s32 from, u32 direction) {
  if (from < 0 || from >= TARGET_COUNT || !((mask >> from) & 1))
    return control_default_focus(mask);

  Vector2 along_axis = {};
  switch (direction) {
    case FOCUS_UP:    along_axis = { 0, -1 }; break;
    case FOCUS_DOWN:  along_axis = { 0, 1 }; break;
    case FOCUS_LEFT:  along_axis = { -1, 0 }; break;
    case FOCUS_RIGHT: along_axis = { 1, 0 }; break;
  }

  Vector2 origin = control_grid_position(from);
  s32 best = from;
  float32 best_score = 0;

  for (s32 target = 0; target < TARGET_COUNT; target++) {
    if (target == from || !((mask >> target) & 1))
      continue;

    Vector2 delta = control_grid_position(target) - origin;
    float32 along = delta.x * along_axis.x + delta.y * along_axis.y;
    float32 across = fabsf(delta.x * along_axis.y - delta.y * along_axis.x);
    if (along < 0.01f)
      continue;

    // a straight line is worth more than a short one
    float32 score = along + 2.0f * across;
    if (best == from || score < best_score) {
      best = target;
      best_score = score;
    }
  }
  return best;
}

//
// Prompts: what to tell the player, in the words of the device they last used.
//

struct Prompt_Text {
  char *out;
  u32 size;
  u32 length;
};

internal void
prompt_add(Prompt_Text *text, const char *s) {
  while (*s && text->length + 1 < text->size) {
    text->out[text->length++] = *s++;
  }
  text->out[text->length] = 0;
}

internal void
prompt_add_number(Prompt_Text *text, u32 n) {
  char digits[12];
  u32 count = 0;
  do {
    digits[count++] = (char)('0' + n % 10);
    n /= 10;
  } while (n > 0 && count < sizeof(digits) - 1);

  char reversed[12];
  for (u32 i = 0; i < count; i++)
    reversed[i] = digits[count - 1 - i];
  reversed[count] = 0;
  prompt_add(text, reversed);
}

// device is IN_KEYBOARD, IN_MOUSE or IN_CONTROLLER
internal void
control_prompt(const Golf_Game *game, u8 seat, u32 device, char *out, u32 size) {
  Prompt_Text text = { out, size, 0 };
  if (size == 0)
    return;
  out[0] = 0;

  bool8 keys = device == IN_KEYBOARD;
  bool8 pad = device == IN_CONTROLLER;

  if (game->round == ROUND_HOLE_OVER) {
    prompt_add(&text, "Hole ");
    prompt_add_number(&text, (u32)game->hole + 1u);
    prompt_add(&text, " scored. ");
    prompt_add(&text, keys ? "Press Enter" : pad ? "Press A" : "Click");
    prompt_add(&text, game->hole + 1 >= game->holes_total ? " to finish" : " for the next hole");
    return;
  }

  u32 mask = control_targets(game, seat);
  if (mask == 0) {
    prompt_add(&text, "Waiting for ");
    if (game->round == ROUND_FLIP)
      prompt_add(&text, "everyone to tee off");
    else
      prompt_add(&text, game->seats[game->active_seat].name);
    return;
  }

  if (game->round == ROUND_FLIP) {
    u32 flipped = HAND_SIZE - seat_face_down_count(&game->seats[seat]);
    prompt_add(&text, "Tee off: flip ");
    prompt_add_number(&text, TEE_OFF_CARDS - flipped);
    prompt_add(&text, TEE_OFF_CARDS - flipped == 1 ? " more card" : " cards");
    prompt_add(&text, keys ? " (Q W E R / A S D F)" : pad ? " (D-pad, A)" : "");
    return;
  }

  switch (game->stage) {
    case STAGE_SELECT_PILE: {
      prompt_add(&text, "Your turn: ");
      if (keys)      prompt_add(&text, "1 draws, 2 takes the discard");
      else if (pad)  prompt_add(&text, "pick a pile, then A");
      else           prompt_add(&text, "click the draw pile or the discard");
    } break;

    case STAGE_SELECT_CARD: {
      bool8 can_discard = (mask >> TARGET_DISCARD_PILE) & 1;
      if (keys)      prompt_add(&text, "Replace a card (Q W E R / A S D F)");
      else if (pad)  prompt_add(&text, "Replace a card: pick it, then A");
      else           prompt_add(&text, "Click a card to replace it");
      if (can_discard)
        prompt_add(&text, keys ? ", or 2 to discard the drawn card" : ", or choose the discard pile to throw it away");
    } break;

    case STAGE_FLIP_CARD: {
      prompt_add(&text, keys ? "Flip a card (Q W E R / A S D F)" : pad ? "Flip a card: pick it, then A" : "Click a card to flip it");
      Move skip;
      if (control_skip_move(game, seat, &skip))
        prompt_add(&text, keys ? ", or P to skip" : pad ? ", or X to skip" : ", or press P to skip");
    } break;
  }
}
