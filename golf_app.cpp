//
// Ties the game, the table, the animation and the renderer together.
//

#define BOT_DELAY     0.7f // seconds a bot thinks, so it feels like a person
#define HOVER_LIFT    0.35f

struct App {
  Golf_Game game;
  Table_Layout layout;
  Table_Layout picking; // where the cards rest, without the lit one lifted, for the mouse
  Table_Camera camera;  // as last drawn
  Anim anim;
  Renderer renderer;
  Ui_Renderer ui;
  u32 players;
  u64 seed;
  u64 bot_rng;
  bool8 with_human; // seat 0 is played from this computer, until the lobby decides
  bool8 autoplay;   // debug: the bots keep playing
  float32 bot_timer;

  s32 focus;        // the target that is lit, or TARGET_NONE
  char prompt[128]; // what the HUD says to do

  bool8 skip_clicked; // the HUD's Skip button was pressed, to be played by the next update
  bool8 ui_redraw;    // CUI is animating, so keep drawing
};

// the seat played from this computer, or -1 at a table of bots
internal s32
app_human_seat(const Golf_Game *game) {
  for (u8 i = 0; i < MAX_SEATS; i++) {
    if (game->seats[i].kind == SEAT_LOCAL)
      return i;
  }
  return -1;
}

// whose eyes we look through: our own seat, or at a table of bots the seat that has something to do
internal u8
app_viewer(const Golf_Game *game) {
  s32 human = app_human_seat(game);
  if (human >= 0)
    return (u8)human;

  if (game->round == ROUND_FLIP) {
    Move moves[MAX_LEGAL_MOVES];
    for (u8 i = 0; i < MAX_SEATS; i++) {
      u8 seat = (u8)((game->active_seat + i) % MAX_SEATS);
      if (game_legal_moves(game, seat, moves))
        return seat;
    }
  }
  return game->active_seat;
}

// Until the lobby exists (milestone 7), a table of bots that debug keys step through.
internal void
app_new_game(App *app, u32 players) {
  app->game = {};
  for (u32 i = 0; i < players; i++) {
    if (i == 0 && app->with_human) {
      game_add_seat(&app->game, SEAT_LOCAL, "You");
    } else {
      char name[MAX_NAME_SIZE];
      SDL_snprintf(name, sizeof(name), "Bot %u", i + 1);
      game_add_seat(&app->game, SEAT_BOT, name);
    }
  }
  app->focus = TARGET_NONE;
  app->bot_timer = BOT_DELAY;

  Game_Events events;
  game_start(&app->game, app->seed++, DEFAULT_HOLES, &events);
  app->players = players;

  // there is no table from before to turn away from
  u8 viewer = app_viewer(&app->game);
  Table_Layout after;
  table_build_layout(&app->game, viewer, &after);
  anim_queue(&app->anim, &after, &after, &events, viewer, viewer);
}

// plays a move for whoever it belongs to and starts its animation
internal void
app_play(App *app, Move move) {
  Golf_Game *game = &app->game;
  Game_Events events;

  u8 viewer_before = app_viewer(game);
  Table_Layout before;
  table_build_layout(game, viewer_before, &before);

  if (!game_apply(game, move, &events))
    return;

  u8 viewer_after = app_viewer(game);
  Table_Layout after;
  table_build_layout(game, viewer_after, &after);
  anim_queue(&app->anim, &before, &after, &events, viewer_before, viewer_after);

  app->bot_timer = BOT_DELAY;
  sdl_ctx.needs_redraw = true;
}

// the next hole, or a new game once the last is done
internal void
app_next_hole(App *app) {
  Golf_Game *game = &app->game;
  Game_Events events;

  u8 viewer_before = app_viewer(game);
  Table_Layout before;
  table_build_layout(game, viewer_before, &before);

  if (!game_next_hole(game, &events)) {
    app_new_game(app, app->players);
    return;
  }

  u8 viewer_after = app_viewer(game);
  Table_Layout after;
  table_build_layout(game, viewer_after, &after);
  anim_queue(&app->anim, &before, &after, &events, viewer_before, viewer_after);

  app->bot_timer = BOT_DELAY;
}

// a bot with something to do: while teeing off any of them, after that the active one
internal s32
app_next_bot(const Golf_Game *game) {
  if (game->round == ROUND_HOLE_OVER)
    return -1;

  Move moves[MAX_LEGAL_MOVES];
  for (u8 i = 0; i < MAX_SEATS; i++) {
    u8 seat = (u8)((game->active_seat + i) % MAX_SEATS);
    if (game->seats[seat].kind == SEAT_BOT && game_legal_moves(game, seat, moves))
      return seat;
  }
  return -1;
}

// one bot move, or the next hole once this one is scored
internal void
app_step(App *app) {
  if (app->game.round == ROUND_HOLE_OVER) {
    app_next_hole(app);
    return;
  }

  s32 seat = app_next_bot(&app->game);
  if (seat >= 0)
    app_play(app, bot_choose_move(&app->game, (u8)seat, &app->bot_rng));
}

// Turns what the player did this frame into a target: the lit one, or one named by a key.
// Returns TARGET_NONE if they chose nothing.
internal s32
app_read_choice(App *app, u32 mask, float32 mouse_x, float32 mouse_y) {
  s32 chosen = TARGET_NONE;

  for (u32 i = 0; i < HAND_SIZE; i++) {
    if (on_down(IN_CARD_0 + i))
      chosen = (s32)i;
  }
  if (on_down(IN_DRAW_PILE))
    chosen = TARGET_DRAW_PILE;
  if (on_down(IN_DISCARD_PILE))
    chosen = TARGET_DISCARD_PILE;

  if (on_down(IN_CONFIRM))
    chosen = app->focus;

  if (on_down(app_input.mouse.left)) {
    u8 viewer = app_viewer(&app->game);
    s32 id = table_pick(&app->picking, &app->camera, mouse_x, mouse_y);
    if (id >= 0)
      chosen = control_target_of_card((u32)id, viewer);
  }

  if (chosen >= 0 && !((mask >> chosen) & 1))
    return TARGET_NONE;
  return chosen;
}

// Everything that happens between frames: the player's input, then the bots.
internal void
app_update(App *app, float32 dt) {
  Golf_Game *game = &app->game;
  s32 human = app_human_seat(game);
  bool8 busy = anim_busy(&app->anim);

  if (human >= 0 && !busy) {
    u8 seat = (u8)human;
    u32 mask = control_targets(game, seat);

    // the pointer in clip space
    int window_w = 1, window_h = 1;
    SDL_GetWindowSize(sdl_ctx.window, &window_w, &window_h);
    float32 mouse_x = app_input.mouse.coords.x / (float32)SDL_max(window_w, 1) * 2.0f - 1.0f;
    float32 mouse_y = app_input.mouse.coords.y / (float32)SDL_max(window_h, 1) * 2.0f - 1.0f;

    s32 focus = app->focus;
    bool8 pointer_moved = app_input.mouse.relative_coords.x != 0 || app_input.mouse.relative_coords.y != 0;

    // the mouse lights what is under it, keys and sticks move the light between targets
    if (app_input.last_input_type == IN_MOUSE) {
      if (pointer_moved || on_down(app_input.mouse.left) || focus == TARGET_NONE) {
        s32 id = table_pick(&app->picking, &app->camera, mouse_x, mouse_y);
        focus = id >= 0 ? control_target_of_card((u32)id, seat) : TARGET_NONE;
      }
    } else {
      if (on_down(IN_FOCUS_UP))    focus = control_navigate(mask, focus, FOCUS_UP);
      if (on_down(IN_FOCUS_DOWN))  focus = control_navigate(mask, focus, FOCUS_DOWN);
      if (on_down(IN_FOCUS_LEFT))  focus = control_navigate(mask, focus, FOCUS_LEFT);
      if (on_down(IN_FOCUS_RIGHT)) focus = control_navigate(mask, focus, FOCUS_RIGHT);
      if (focus < 0 || !((mask >> focus) & 1))
        focus = control_default_focus(mask);
    }
    if (focus >= 0 && !((mask >> focus) & 1))
      focus = TARGET_NONE;
    if (focus != app->focus) {
      app->focus = focus;
      sdl_ctx.needs_redraw = true;
    }

    app->focus = focus;
    s32 chosen = app_read_choice(app, mask, mouse_x, mouse_y);

    Move move;
    if (game->round == ROUND_HOLE_OVER) {
      // until there is a scoreboard, any choice goes on to the next hole
      if (on_down(IN_CONFIRM) || on_down(app_input.mouse.left))
        app_next_hole(app);
    } else if (chosen >= 0 && control_move_for_target(game, seat, chosen, &move)) {
      app_play(app, move);
    } else if ((on_down(IN_PASS) || app->skip_clicked) && control_skip_move(game, seat, &move)) {
      app_play(app, move);
    }
  } else if (busy && app->focus != TARGET_NONE) {
    app->focus = TARGET_NONE;
  }

  // the bots take their turns once the table is still, so nothing is missed
  bool8 bots_auto = human >= 0 || app->autoplay;
  if (bots_auto && !anim_busy(&app->anim) && app_next_bot(game) >= 0) {
    app->bot_timer -= dt;
    sdl_ctx.needs_redraw = true; // the countdown needs frames
    if (app->bot_timer <= 0 || (app->autoplay && human < 0))
      app_step(app);
  }

  app->skip_clicked = false;
}

// Builds the HUD for this frame. Returns false if there is no window to draw it in.
internal bool8
app_build_hud(App *app) {
  int points_w = 0, points_h = 0, pixels_w = 0, pixels_h = 0;
  SDL_GetWindowSize(sdl_ctx.window, &points_w, &points_h);
  SDL_GetWindowSizeInPixels(sdl_ctx.window, &pixels_w, &pixels_h);
  if (points_w <= 0 || points_h <= 0 || pixels_w <= 0 || pixels_h <= 0)
    return false;

  Hud_State hud = {};
  hud.game = &app->game;
  hud.human_seat = app_human_seat(&app->game);
  hud.device = app_input.last_input_type;
  if (hud.human_seat >= 0)
    control_prompt(&app->game, (u8)hud.human_seat, hud.device, app->prompt, sizeof(app->prompt));
  else
    app->prompt[0] = 0;
  hud.prompt = app->prompt;
  Move skip;
  hud.can_skip = hud.human_seat >= 0 && !anim_busy(&app->anim) && control_skip_move(&app->game, (u8)hud.human_seat, &skip);

  cui_ctx *ui = app->ui.ctx;
  cui_set_viewport(ui, (float32)points_w, (float32)points_h, (float32)pixels_w / (float32)points_w);
  cui_begin_frame(ui, (float32)SDL_clamp(sdl_ctx.frame_time_s, 0.0, 0.25));
  if (hud_build(&app->ui, &hud))
    app->skip_clicked = true;
  cui_end_frame(ui);

  // a click needs another update to be played
  app->ui_redraw = cui_needs_redraw(ui) || app->skip_clicked;
  return true;
}

internal Vk_Frame_Result
app_draw(App *app, Vk_Buffer *capture) {
  // CUI's textures are uploaded while it builds, which cannot happen in the middle of a frame
  bool8 hud = app_build_hud(app);

  Vk_Frame_Result result = vk_begin_frame(&vk_ctx, golf_table_surround);
  if (result != VK_FRAME_PRESENTED)
    return result;

  u8 viewer = app_viewer(&app->game);
  table_build_layout(&app->game, viewer, &app->layout);
  float32 aspect = (float32)vk_ctx.extent.width / (float32)vk_ctx.extent.height;
  // framed on where the cards will rest, so the camera does not chase them
  float32 yaw = anim_camera_yaw(&app->anim, app->layout.seat_yaw[viewer]);
  Table_Camera camera = table_camera(&app->layout, yaw, aspect);
  app->camera = camera;
  anim_apply(&app->anim, &app->layout);

  // the lit card lifts off the table. Picking uses where it rests, so it cannot flicker.
  Table_Layout resting = app->layout;
  if (app->focus != TARGET_NONE) {
    for (u32 i = 0; i < app->layout.count; i++) {
      Table_Card *card = &app->layout.cards[i];
      if (card->highlight && control_target_of_card(card->id, viewer) == app->focus)
        card->position.y += HOVER_LIFT;
    }
  }
  app->picking = resting;

  render_table(&vk_ctx, &app->renderer, &app->layout, &camera);
  if (hud)
    ui_render(&vk_ctx, &app->ui);
  return vk_end_frame(&vk_ctx, capture);
}

#ifdef DEBUG

internal void
app_debug_input(App *app) {
  if (on_down(IN_DEBUG_AUTOPLAY))
    app->autoplay = !app->autoplay;

  // input waits for the cards to stop
  if (on_down(IN_DEBUG_STEP) && !anim_busy(&app->anim)) {
    app_step(app);
    sdl_ctx.needs_redraw = true;
  }
  if (on_down(IN_DEBUG_NEW_GAME)) {
    app_new_game(app, app->players == MAX_SEATS ? MIN_PLAYERS : app->players + 1);
    sdl_ctx.needs_redraw = true;
  }
}

// Presses keys as if typed, one per character, letting the animations and bots finish between them.
// For checking the input path without a person: --keys "QR1" taps Q, R and 1. Enter is '+'.
internal void
app_debug_keys(App *app, const char *keys) {
  for (const char *c = keys; *c; c++) {
    SDL_Keycode key = *c == '+' ? SDLK_RETURN : (SDL_Keycode)SDL_tolower(*c);
    for (s32 down = 1; down >= 0; down--) {
      SDL_Event event = {};
      event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      event.key.key = key;
      event.key.down = down != 0;
      SDL_PushEvent(&event);
      sdl_process_input(false);
      app_update(app, 0.05f);
    }

    // wait for the cards and the bots, up to the human's next turn
    for (u32 guard = 0; guard < 2000; guard++) {
      sdl_process_input(false);
      if (anim_busy(&app->anim))
        anim_advance(&app->anim, 0.05f);
      app_update(app, 0.05f);
      if (!anim_busy(&app->anim) && app_next_bot(&app->game) < 0)
        break;
    }
    anim_finish(&app->anim);
  }
}

// draws one frame and saves it, for checking the renderer without a person watching
internal bool8
app_screenshot(App *app, const char *path) {
  if (!vk_ctx.can_capture || vk_ctx.extent.width == 0) {
    app_log_error("this window cannot be captured\n");
    return false;
  }

  Vk_Buffer capture = {};
  u32 width = vk_ctx.extent.width, height = vk_ctx.extent.height;
  if (!vk_create_buffer(&vk_ctx, (u64)width * height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &capture))
    return false;

  Vk_Frame_Result result = app_draw(app, &capture);
  vkDeviceWaitIdle(vk_ctx.device);
  // the copy is recorded even if presenting then says the swapchain is out of date
  bool8 ok = result == VK_FRAME_PRESENTED || result == VK_FRAME_RETRY;

  if (ok) {
    SDL_PixelFormat format = vk_ctx.surface_format.format == VK_FORMAT_B8G8R8A8_UNORM ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32;
    SDL_Surface *surface = SDL_CreateSurfaceFrom((int)width, (int)height, format, capture.mapped, (int)width * 4);
    ok = surface && SDL_SavePNG(surface, path);
    if (!ok)
      app_log_error("could not save %s: %s\n", path, SDL_GetError());
    SDL_DestroySurface(surface);
  }

  vk_destroy_buffer(&vk_ctx, &capture);
  return ok;
}

#endif // DEBUG
