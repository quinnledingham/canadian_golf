// The one translation unit: every other file is included from here, once.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

#include "cui.h"

#include "golf_defines.h"
#include "golf_sdl.h"
#include "golf_types.h"
#include "golf_types_math.h"
#include "golf_memory.h"
#include "golf_vulkan.h"
#include "golf_input.h"
#include "golf_game.h"
#include "golf_table.h"
#include "golf_control.h"
#include "golf_anim.h"
#include "golf_global.h"

#include "golf_input.cpp"
#include "golf_sdl.cpp"
#include "golf_vulkan.cpp"
#include "golf_game.cpp"
#include "golf_bot.cpp"
#include "golf_table.cpp"
#include "golf_control.cpp"
#include "golf_anim.cpp"
#include "golf_assets.cpp"
#include "golf_render.cpp"
#include "golf_cui.cpp"
#include "golf_hud.cpp"
#include "golf_app.cpp"

internal void
golf_run(App *app) {
	while (!sdl_ctx.should_quit) {
		sdl_process_input(!sdl_ctx.needs_redraw);
		if (sdl_ctx.should_quit)
			break;

		sdl_update_time();
		arena_reset(&game_memory.frame);

		// before the input, so a move made this frame starts from the beginning
		if (anim_busy(&app->anim)) {
			// a long sleep or stall must not skip the motion
			anim_advance(&app->anim, (float32)SDL_min(sdl_ctx.frame_time_s, 0.05));
			sdl_ctx.needs_redraw = true;
		}

#ifdef DEBUG
		app_debug_input(app);
#endif // DEBUG
		app_update(app, (float32)SDL_min(sdl_ctx.frame_time_s, 0.05));

		if (!sdl_ctx.needs_redraw)
			continue;

		switch (app_draw(app, NULL)) {
			case VK_FRAME_PRESENTED:
				sdl_ctx.needs_redraw = anim_busy(&app->anim) || app->ui_redraw; // vsync paces the frames
				break;
			case VK_FRAME_MINIMIZED:
				sdl_ctx.needs_redraw = false;
				break;
			case VK_FRAME_RETRY:
				break;
			case VK_FRAME_FAILED:
				sdl_ctx.should_quit = true;
				exit_code = 1;
				break;
		}
	}
}

/*
Debug builds take:
  --players N         2 to 6
  --moves N           bot moves to play before showing the table
  --pad               prompt for a gamepad, as if one had been used last
  --bots              nobody plays from this computer, bots play and SPACE steps them
  --focus TARGET      light a card (0 to 7) or a pile (8 draw, 9 discard)
  --keys TEXT         then tap these keys: QWER ASDF are cards, 1 2 the piles, P skip, + Enter
  --anim SECONDS      show the last of those moves this far into its animation (with no moves, the deal)
  --size WxH          window size
  --screenshot FILE   save one frame as a PNG and quit, without showing a window
*/
int main(int argc, char *argv[]) {
	u32 players = 4;
	u32 moves = 0;
	float32 anim_time = -1;
	bool8 bots_only = false;
	bool8 pad = false;
	const char *keys = NULL;
	s32 focus = TARGET_NONE;
	int width = 1200, height = 800;
	const char *screenshot = NULL;

#ifdef DEBUG
	for (int i = 1; i < argc; i++) {
		if (SDL_strcmp(argv[i], "--bots") == 0) {
			bots_only = true;
			continue;
		}
		if (SDL_strcmp(argv[i], "--pad") == 0) {
			pad = true;
			continue;
		}
		if (i + 1 >= argc)
			break;
		if (SDL_strcmp(argv[i], "--players") == 0)
			players = (u32)SDL_clamp(SDL_atoi(argv[i + 1]), MIN_PLAYERS, MAX_SEATS);
		else if (SDL_strcmp(argv[i], "--moves") == 0)
			moves = (u32)SDL_max(SDL_atoi(argv[i + 1]), 0);
		else if (SDL_strcmp(argv[i], "--anim") == 0)
			anim_time = (float32)SDL_atof(argv[i + 1]);
		else if (SDL_strcmp(argv[i], "--keys") == 0)
			keys = argv[i + 1];
		else if (SDL_strcmp(argv[i], "--focus") == 0)
			focus = SDL_atoi(argv[i + 1]);
		else if (SDL_strcmp(argv[i], "--size") == 0)
			SDL_sscanf(argv[i + 1], "%dx%d", &width, &height);
		else if (SDL_strcmp(argv[i], "--screenshot") == 0)
			screenshot = argv[i + 1];
		else
			continue;
		i++;
	}
#else
	(void)argc;
	(void)argv;
#endif // DEBUG

	if (!platform_memory_init(&game_memory))
		return 1;

	if (!sdl_init(width, height, screenshot != NULL))
		return 1;

	init_buttons();
	if (pad)
		app_input.last_input_type = IN_CONTROLLER;

	App *app = ARENA_PUSH_STRUCT(&game_memory.perm, App);
	app->seed = screenshot ? 1 : SDL_GetPerformanceCounter(); // screenshots repeat
	app->bot_rng = app->seed;
	app->with_human = !bots_only;
	app_new_game(app, players);
	for (u32 i = 0; i < moves; i++) {
		app_step(app);
	}
	if (anim_time >= 0) {
		anim_advance(&app->anim, anim_time);
	} else if (moves > 0 || screenshot) {
		anim_finish(&app->anim); // otherwise the game opens on the deal
	}

#ifdef DEBUG
	if (keys)
		app_debug_keys(app, keys);
#endif // DEBUG
	app->focus = focus;

	if (vk_init(&vk_ctx, sdl_ctx.window, &game_memory.scratch) && render_init(&vk_ctx, &app->renderer) && ui_init(&vk_ctx, &app->ui)) {
#ifdef DEBUG
		if (screenshot) {
			if (!app_screenshot(app, screenshot))
				exit_code = 1;
		} else
#endif // DEBUG
			golf_run(app);
	} else {
		exit_code = 1;
		if (!screenshot)
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Canadian Golf", "Could not start the graphics. Updating the graphics driver may help.", sdl_ctx.window);
	}

	ui_shutdown(&vk_ctx, &app->ui);
	render_shutdown(&vk_ctx, &app->renderer);
	vk_shutdown(&vk_ctx);
	sdl_quit();

	return exit_code;
}
