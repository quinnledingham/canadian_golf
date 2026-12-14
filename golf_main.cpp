// The one translation unit: every other file is included from here, once.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <math.h>
#include <stdlib.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

#include "golf_defines.h"
#include "golf_sdl.h"
#include "golf_types.h"
#include "golf_types_math.h"
#include "golf_memory.h"
#include "golf_vulkan.h"
#include "golf_input.h"
#include "golf_game.h"
#include "golf_global.h"

#include "golf_input.cpp"
#include "golf_sdl.cpp"
#include "golf_vulkan.cpp"
#include "golf_game.cpp"
#include "golf_bot.cpp"

internal void
golf_run() {
	while (!sdl_ctx.should_quit) {
		sdl_process_input(!sdl_ctx.needs_redraw);
		if (sdl_ctx.should_quit)
			break;

		sdl_update_time();
		arena_reset(&game_memory.frame);

		if (!sdl_ctx.needs_redraw)
			continue;

		switch (vk_draw_frame(&vk_ctx, golf_felt_green)) {
			case VK_FRAME_PRESENTED:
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

int main(int argc, char *argv[]) {
	(void)argc;
	(void)argv;

	if (!platform_memory_init(&game_memory))
		return 1;

	if (!sdl_init())
		return 1;

	init_buttons();

	if (vk_init(&vk_ctx, sdl_ctx.window, &game_memory.scratch)) {
		golf_run();
	} else {
		exit_code = 1;
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Canadian Golf", "Could not start Vulkan. Updating the graphics driver may help.", sdl_ctx.window);
	}

	vk_shutdown(&vk_ctx);
	sdl_quit();

	return exit_code;
}
