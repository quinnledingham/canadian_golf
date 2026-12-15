//
// Ties the game, the table and the renderer together.
//

struct App {
  Golf_Game game;
  Table_Layout layout;
  Renderer renderer;
  u32 players;
  u64 seed;
  u64 bot_rng;
};

// Until the lobby exists (milestone 7), a table of bots that debug keys step through.
internal void
app_new_game(App *app, u32 players) {
  app->game = {};
  for (u32 i = 0; i < players; i++) {
    game_add_seat(&app->game, SEAT_BOT, "Bot");
  }

  Game_Events events;
  game_start(&app->game, app->seed++, DEFAULT_HOLES, &events);
  app->players = players;
}

// whose eyes we look through: the seat that has something to do
internal u8
app_viewer(const Golf_Game *game) {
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

// one bot move, or the next hole once this one is scored
internal void
app_step(App *app) {
  Golf_Game *game = &app->game;
  Game_Events events;

  if (game->round == ROUND_HOLE_OVER) {
    if (!game_next_hole(game, &events))
      app_new_game(app, app->players);
    return;
  }

  u8 seat = app_viewer(game);
  Move move = bot_choose_move(game, seat, &app->bot_rng);
  game_apply(game, move, &events);
}

internal Vk_Frame_Result
app_draw(App *app, Vk_Buffer *capture) {
  Vk_Frame_Result result = vk_begin_frame(&vk_ctx, golf_table_surround);
  if (result != VK_FRAME_PRESENTED)
    return result;

  u8 viewer = app_viewer(&app->game);
  table_build_layout(&app->game, viewer, &app->layout);
  float32 aspect = (float32)vk_ctx.extent.width / (float32)vk_ctx.extent.height;
  Table_Camera camera = table_camera(&app->layout, app->layout.seat_yaw[viewer], aspect);

  render_table(&vk_ctx, &app->renderer, &app->layout, &camera);
  return vk_end_frame(&vk_ctx, capture);
}

#ifdef DEBUG

internal void
app_debug_input(App *app) {
  if (on_down(IN_DEBUG_STEP)) {
    app_step(app);
    sdl_ctx.needs_redraw = true;
  }
  if (on_down(IN_DEBUG_NEW_GAME)) {
    app_new_game(app, app->players == MAX_SEATS ? MIN_PLAYERS : app->players + 1);
    sdl_ctx.needs_redraw = true;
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
