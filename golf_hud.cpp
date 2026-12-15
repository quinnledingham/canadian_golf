//
// The in-game HUD, built with CUI every frame it is drawn: which hole it is, who is in front,
// and what to do next. Drawn over the table by ui_render().
//

struct Hud_State {
  const Golf_Game *game;
  s32 human_seat;      // -1 at a table of bots
  const char *prompt;  // what the human can do, or ""
  u32 device;          // IN_KEYBOARD, IN_MOUSE or IN_CONTROLLER, as last used
  bool8 can_skip;
};

struct Hud_Glyph {
  cui_texture texture;
  u32 index;
};

internal void
hud_text(cui_ctx *ui, const char *text, cui_font font, float32 size, cui_color color, cui_text_align align = CUI_TEXT_START) {
  cui_text_opts options = {};
  options.font = font;
  options.size = size;
  options.color = color;
  options.align = align;
  cui_text_ex(ui, text, &options);
}

internal cui_box
hud_box(cui_dir dir) {
  cui_box box = {};
  box.dir = dir;
  return box;
}

// a plate over the table
internal cui_box
hud_plate(cui_dir dir) {
  cui_box box = hud_box(dir);
  box.bg = CUI_COLOR_SURFACE;
  box.border = 1;
  box.border_color = CUI_COLOR_BORDER;
  box.radius = 12;
  box.pad_x = 16;
  box.pad_y = 10;
  return box;
}

internal void
hud_paint_glyph(cui_ctx *ui, cui_rect rect, void *user) {
  const Hud_Glyph *glyph = (const Hud_Glyph *)user;
  float32 du = 1.0f / XBOX_COLUMNS, dv = 1.0f / XBOX_ROWS;
  cui_rect uv = { (glyph->index % XBOX_COLUMNS) * du, (glyph->index / XBOX_COLUMNS) * dv, du, dv };
  cui_color white = { 255, 255, 255, 255 };
  cui_draw_image(ui, glyph->texture, rect, uv, CUI_CORNERS(0), white);
}

// a controller button and what it does
internal void
hud_hint(Ui_Renderer *r, u32 glyph_index, const char *label) {
  cui_ctx *ui = r->ctx;
  cui_box row = hud_box(CUI_ROW);
  row.gap = 6;
  cui_box_begin(ui, &row);
  Hud_Glyph glyph = { r->xbox_glyphs, glyph_index };
  cui_canvas(ui, label, CUI_PX(30), CUI_PX(30), hud_paint_glyph, &glyph, sizeof(glyph));
  hud_text(ui, label, r->body_font, 14, CUI_COLOR_TEXT_SECONDARY);
  cui_box_end(ui);
}

internal const char*
hud_round_label(const Hud_State *state) {
  const Golf_Game *game = state->game;
  switch (game->round) {
    case ROUND_FLIP:      return "Tee off";
    case ROUND_FINAL:     return "Final round";
    case ROUND_HOLE_OVER: return "Hole over";
  }
  return "Playing";
}

// who it is up to, for the plate under the hole number
internal const char*
hud_turn_label(cui_ctx *ui, const Hud_State *state) {
  const Golf_Game *game = state->game;
  if (game->round == ROUND_FLIP || game->round == ROUND_HOLE_OVER)
    return hud_round_label(state);

  const char *who = state->human_seat == game->active_seat ? "Your turn" : game->seats[game->active_seat].name;
  char text[96];
  if (game->round == ROUND_FINAL)
    SDL_snprintf(text, sizeof(text), "Final round: %s", who);
  else if (state->human_seat == game->active_seat)
    SDL_snprintf(text, sizeof(text), "%s", who);
  else
    SDL_snprintf(text, sizeof(text), "%s to play", who);
  return cui_frame_strdup(ui, text);
}

// Returns true if the Skip button was clicked.
internal bool8
hud_build(Ui_Renderer *r, const Hud_State *state) {
  cui_ctx *ui = r->ctx;
  const Golf_Game *game = state->game;
  bool8 skip_clicked = false;

  cui_box root = hud_box(CUI_COLUMN);
  root.width = CUI_FILL;
  root.height = CUI_FILL;
  root.pad = 16;
  root.justify = CUI_JUSTIFY_BETWEEN;
  cui_box_begin(ui, &root);

  // the top: the hole on the left, everyone's score on the right
  cui_box top = hud_box(CUI_ROW);
  top.width = CUI_FILL;
  top.justify = CUI_JUSTIFY_BETWEEN;
  top.align = CUI_ALIGN_START;
  cui_box_begin(ui, &top);

  cui_box hole = hud_plate(CUI_COLUMN);
  hole.gap = 2;
  cui_box_begin(ui, &hole);
  char title[48];
  SDL_snprintf(title, sizeof(title), "Hole %u of %u", (u32)game->hole + 1u, (u32)game->holes_total);
  hud_text(ui, cui_frame_strdup(ui, title), r->display_font, 28, CUI_COLOR_ACCENT);
  hud_text(ui, hud_turn_label(ui, state), r->body_font, 16, CUI_COLOR_TEXT_SECONDARY);
  cui_box_end(ui);

  cui_box players = hud_plate(CUI_COLUMN);
  players.gap = 4;
  players.min_width = 220;
  players.pad_x = 8;
  players.pad_y = 8;
  cui_box_begin(ui, &players);
  bool8 someone_up = game->round == ROUND_REGULAR || game->round == ROUND_FINAL;
  for (u32 i = 0; i < MAX_SEATS; i++) {
    const Seat *seat = &game->seats[i];
    if (seat->kind == SEAT_EMPTY)
      continue;

    bool8 up = someone_up && game->active_seat == i;
    cui_box row = hud_box(CUI_ROW);
    row.width = CUI_FILL;
    row.gap = 16;
    row.pad_x = 10;
    row.pad_y = 6;
    row.radius = 8;
    if (up) {
      row.bg = CUI_COLOR_ACCENT_SUBTLE;
      row.border = 1;
      row.border_color = CUI_COLOR_ACCENT;
    }
    cui_box_begin(ui, &row);

    cui_color color = up ? CUI_COLOR_ACCENT_STRONG : CUI_COLOR_FOREGROUND;
    hud_text(ui, cui_frame_strdup(ui, seat->name), r->body_font, 17, color);
    cui_spacer(ui);
    char total[16];
    SDL_snprintf(total, sizeof(total), "%d", seat->total);
    hud_text(ui, cui_frame_strdup(ui, total), r->body_font, 17, color, CUI_TEXT_RIGHT);
    cui_box_end(ui);
  }
  cui_box_end(ui); // players
  cui_box_end(ui); // top

  // the bottom: what to do next
  if (state->prompt[0]) {
    cui_box bottom = hud_box(CUI_ROW);
    bottom.width = CUI_FILL;
    bottom.justify = CUI_JUSTIFY_CENTER;
    cui_box_begin(ui, &bottom);

    cui_box pill = hud_plate(CUI_ROW);
    pill.gap = 16;
    pill.pad_x = 22;
    pill.pad_y = 12;
    pill.radius = 24;
    cui_box_begin(ui, &pill);

    hud_text(ui, cui_frame_strdup(ui, state->prompt), r->body_font, 18, CUI_COLOR_FOREGROUND);

    if (state->device == IN_CONTROLLER) {
      hud_hint(r, XBOX_GLYPH_DPAD, "Move");
      hud_hint(r, XBOX_GLYPH_A, "Choose");
      if (state->can_skip)
        hud_hint(r, XBOX_GLYPH_X, "Skip");
    } else if (state->can_skip) {
      cui_button_opts options = {};
      options.variant = CUI_BUTTON_PRIMARY;
      options.shortcut = "P";
      skip_clicked = cui_button_ex(ui, "Skip", &options);
    }

    cui_box_end(ui); // pill
    cui_box_end(ui); // bottom
  }

  cui_box_end(ui); // root
  return skip_clicked;
}
