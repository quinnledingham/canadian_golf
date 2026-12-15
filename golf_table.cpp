#define TABLE_MIN_INNER_RADIUS 2.4f // room for the two piles
#define TABLE_HAND_MARGIN      0.15f
#define TABLE_EDGE             1.2f
#define TABLE_PILE_OFFSET      0.9f

#define CAMERA_FOV   (40.0f * DEG2RAD)
#define CAMERA_PITCH (54.0f * DEG2RAD) // below the horizon
#define CAMERA_NEAR  0.5f
#define CAMERA_FAR   200.0f
#define CAMERA_FILL_X 0.96f // how much of the screen the hands may use
#define CAMERA_FILL_TOP    0.92f
#define CAMERA_FILL_BOTTOM 0.76f // lower down is left for the HUD's prompt

// from the table's center toward a seat with this yaw
internal Vector3
table_direction(float32 yaw) {
  return { sinf(yaw), 0, cosf(yaw) };
}

// turns a point about the Y axis
internal Vector3
table_rotate(Vector3 p, float32 yaw) {
  float32 c = cosf(yaw);
  float32 s = sinf(yaw);
  return { c * p.x + s * p.z, p.y, -s * p.x + c * p.z };
}

// the center of a hand position, seen by the player who owns it
internal Vector3
table_hand_offset(u32 position) {
  u32 column = position % HAND_COLUMNS;
  u32 row = position / HAND_COLUMNS;

  float32 x = (column - (HAND_COLUMNS - 1) / 2.0f) * (CARD_WIDTH + CARD_GAP);
  float32 z = (row - 0.5f) * (CARD_HEIGHT + CARD_GAP);
  return { x, 0, z };
}

internal float32
table_ring_radius(u32 players) {
  float32 inner = (HAND_WIDTH / 2.0f + TABLE_HAND_MARGIN) / tanf(PI / players);
  if (inner < TABLE_MIN_INNER_RADIUS)
    inner = TABLE_MIN_INNER_RADIUS;
  return inner + HAND_DEPTH / 2.0f;
}

internal Table_Card*
table_add_card(Table_Layout *layout, u32 id, Vector3 position, float32 yaw, float32 thickness) {
  ASSERT(layout->count < MAX_TABLE_CARDS);
  Table_Card *card = &layout->cards[layout->count++];
  *card = {};
  card->id = (u8)id;
  card->thickness = thickness;
  card->position = position;
  card->position.y += thickness / 2.0f + 0.01f; // resting just above the table
  card->yaw = yaw;
  return card;
}

// NULL if that card is not on the table. Works on const and non-const layouts.
internal Table_Card*
table_find_card(const Table_Layout *layout, u32 id) {
  for (u32 i = 0; i < layout->count; i++) {
    if (layout->cards[i].id == id)
      return (Table_Card *)&layout->cards[i];
  }
  return NULL;
}

internal void
table_set_face(Table_Card *card, u8 deck_card) {
  s32 value = golf_card_value(deck_card);
  card->face = (u8)(value == HOLE_IN_ONE ? 13 : value);
}

// viewer is the seat looking at the table: it gets the highlights
internal void
table_build_layout(const Golf_Game *game, u8 viewer, Table_Layout *layout) {
  layout->count = 0;

  u32 players = game_player_count(game);
  if (players < MIN_PLAYERS)
    return;

  layout->ring_radius = table_ring_radius(players);
  float32 outer_z = layout->ring_radius + HAND_DEPTH / 2.0f;
  float32 outer_x = HAND_WIDTH / 2.0f;
  layout->table_radius = sqrtf(outer_x * outer_x + outer_z * outer_z) + TABLE_EDGE;

  Move moves[MAX_LEGAL_MOVES];
  u32 move_count = game_legal_moves(game, viewer, moves);

  u32 hand_highlights = 0; // bit per position
  bool8 draw_highlight = false;
  bool8 discard_highlight = false;
  for (u32 i = 0; i < move_count; i++) {
    switch (moves[i].kind) {
      case MOVE_REPLACE:
      case MOVE_FLIP:          hand_highlights |= 1u << moves[i].card; break;
      case MOVE_DRAW_DECK:     draw_highlight = true; break;
      case MOVE_TAKE_DISCARD:
      case MOVE_DISCARD_DRAWN: discard_highlight = true; break;
    }
  }

  u32 order = 0;
  for (u32 s = 0; s < MAX_SEATS; s++) {
    const Seat *seat = &game->seats[s];
    if (seat->kind == SEAT_EMPTY)
      continue;

    // going negative about Y is clockwise seen from above
    float32 yaw = -(2.0f * PI * order++) / players;
    layout->seat_yaw[s] = yaw;
    Vector3 center = table_direction(yaw) * layout->ring_radius;

    for (u32 c = 0; c < HAND_SIZE; c++) {
      Vector3 position = center + table_rotate(table_hand_offset(c), yaw);
      Table_Card *card = table_add_card(layout, TABLE_CARD_ID(s, c), position, yaw, CARD_THICKNESS);

      if (seat_is_face_up(seat, c))
        table_set_face(card, seat->cards[c]);
      else
        card->roll = PI;

      card->highlight = s == viewer && ((hand_highlights >> c) & 1);
    }
  }

  // the piles turn to face whoever is playing
  float32 pile_yaw = layout->seat_yaw[game->active_seat];
  layout->pile_yaw = pile_yaw;

  if (game->draw_count > 0) {
    float32 height = CARD_THICKNESS + game->draw_count * 0.005f;
    Vector3 position = table_rotate({ -TABLE_PILE_OFFSET, 0, 0 }, pile_yaw);
    Table_Card *card = table_add_card(layout, TABLE_DRAW_PILE_ID, position, pile_yaw, height);
    card->roll = PI;
    card->highlight = draw_highlight;
  }

  if (game->discard_count > 0) {
    float32 height = CARD_THICKNESS + game->discard_count * 0.005f;
    Vector3 position = table_rotate({ TABLE_PILE_OFFSET, 0, 0 }, pile_yaw);
    Table_Card *card = table_add_card(layout, TABLE_DISCARD_PILE_ID, position, pile_yaw, height);
    table_set_face(card, game->discard_pile[game->discard_count - 1]);
    card->highlight = discard_highlight;
  }

  // the card in hand floats on the active player's side of the piles
  if (game->stage == STAGE_SELECT_CARD && (game->round == ROUND_REGULAR || game->round == ROUND_FINAL)) {
    Vector3 position = table_rotate({ 0, 1.0f, 1.8f }, pile_yaw);
    Table_Card *card = table_add_card(layout, TABLE_HELD_CARD_ID, position, pile_yaw, CARD_THICKNESS);
    table_set_face(card, game->drawn_card);
  }
}

// Fits the hands into a window of any shape, seen from behind the seat with this yaw.
internal Table_Camera
table_camera(const Table_Layout *layout, float32 yaw, float32 aspect) {
  Vector3 toward_viewer = table_direction(yaw);
  Vector3 back = toward_viewer * cosf(CAMERA_PITCH) + Vector3{ 0, sinf(CAMERA_PITCH), 0 };
  Matrix_4x4 projection = perspective_vulkan(CAMERA_FOV, aspect, CAMERA_NEAR, CAMERA_FAR);

  Table_Camera camera = {};
  float32 aim = 0; // how far the target slides toward the viewer
  float32 tan_half_fov = tanf(CAMERA_FOV / 2.0f);

  // alternate between finding the closest distance that fits and centering the result
  for (u32 pass = 0; pass < 6; pass++) {
    float32 near_distance = 1.0f;
    float32 far_distance = 150.0f;
    float32 top = 0, bottom = 0;

    for (u32 step = 0; step < 24; step++) {
      float32 distance = (near_distance + far_distance) / 2.0f;
      Vector3 target = toward_viewer * aim;
      camera.position = target + back * distance;
      camera.view_projection = multiply(projection, look_at(camera.position, target, { 0, 1, 0 }));

      bool8 fits = true;
      float32 min_y = 1, max_y = -1;
      for (u32 i = 0; i < layout->count; i++) {
        const Table_Card *card = &layout->cards[i];
        if (card->id >= TABLE_DRAW_PILE_ID)
          continue; // only the hands decide the framing

        for (u32 corner = 0; corner < 4; corner++) {
          Vector3 offset = { (corner & 1 ? 0.5f : -0.5f) * CARD_WIDTH, 0, (corner & 2 ? 0.5f : -0.5f) * CARD_HEIGHT };
          Vector3 point = card->position + table_rotate(offset, card->yaw);
          Vector4 clip = transform_point(camera.view_projection, point);
          if (clip.w <= 0) {
            fits = false;
            continue;
          }
          float32 x = clip.x / clip.w;
          float32 y = clip.y / clip.w;
          if (x < -CAMERA_FILL_X || x > CAMERA_FILL_X || y < -CAMERA_FILL_TOP || y > CAMERA_FILL_BOTTOM)
            fits = false;
          if (y < min_y) min_y = y;
          if (y > max_y) max_y = y;
        }
      }

      if (fits) {
        far_distance = distance;
        top = min_y;
        bottom = max_y;
      } else {
        near_distance = distance;
      }
    }

    // clip space Y points down: a middle below the middle of the room we have means the hands sit low
    float32 room_middle = (CAMERA_FILL_BOTTOM - CAMERA_FILL_TOP) / 2.0f;
    aim += ((top + bottom) / 2.0f - room_middle) * far_distance * tan_half_fov / sinf(CAMERA_PITCH);
  }

  return camera;
}

// The highlighted card under a point on the screen, the nearest if they overlap, or -1.
// x and y are in clip space: -1 to 1, with Y pointing down like the window.
internal s32
table_pick(const Table_Layout *layout, const Table_Camera *camera, float32 x, float32 y) {
  s32 best = -1;
  float32 best_depth = 0;

  for (u32 i = 0; i < layout->count; i++) {
    const Table_Card *card = &layout->cards[i];
    if (!card->highlight || card->hidden)
      continue;

    // the top face, in order around the edge
    Vector2 corners[4];
    bool8 in_front = true;
    for (u32 c = 0; c < 4; c++) {
      float32 sx = (c == 0 || c == 3) ? -0.5f : 0.5f;
      float32 sz = (c < 2) ? -0.5f : 0.5f;
      Vector3 point = card->position + table_rotate({ sx * CARD_WIDTH, 0, sz * CARD_HEIGHT }, card->yaw);
      point.y += card->thickness / 2.0f;
      Vector4 clip = transform_point(camera->view_projection, point);
      if (clip.w <= 0) {
        in_front = false;
        break;
      }
      corners[c] = { clip.x / clip.w, clip.y / clip.w };
    }
    if (!in_front)
      continue;

    // inside if the point is on the same side of every edge
    bool8 negative = false, positive = false;
    for (u32 c = 0; c < 4; c++) {
      Vector2 a = corners[c];
      Vector2 b = corners[(c + 1) % 4];
      float32 side = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
      if (side < 0) negative = true;
      if (side > 0) positive = true;
    }
    if (negative && positive)
      continue;

    float32 depth = transform_point(camera->view_projection, card->position).w;
    if (best < 0 || depth < best_depth) {
      best = card->id;
      best_depth = depth;
    }
  }
  return best;
}
