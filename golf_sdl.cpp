//
// Platform layer: memory, window, input and time
//

internal bool8
platform_memory_init(Game_Memory *out) {
	const u64 total = PERM_ARENA_SIZE + FRAME_ARENA_SIZE + SCRATCH_ARENA_SIZE;

	u8 *base = (u8 *)VirtualAlloc(NULL, total, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (!base) {
		app_log_error("VirtualAlloc of %llu bytes failed (%lu)\n", total, GetLastError());
		return false;
	}

	out->perm       = { base, PERM_ARENA_SIZE, 0 };
	out->frame      = { base + PERM_ARENA_SIZE, FRAME_ARENA_SIZE, 0 };
	out->scratch = { base + PERM_ARENA_SIZE + FRAME_ARENA_SIZE, SCRATCH_ARENA_SIZE, 0 };

	return true;
}

internal bool8
sdl_init(int width, int height, bool8 hidden) {
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		sdl_log_error("SDL_Init failed: %s\n", SDL_GetError());
		return false;
	}

	const int linked = SDL_GetVersion();
	sdl_log("SDL %d.%d.%d, video driver: %s\n", SDL_VERSIONNUM_MAJOR(linked), SDL_VERSIONNUM_MINOR(linked), SDL_VERSIONNUM_MICRO(linked), SDL_GetCurrentVideoDriver());

	sdl_ctx.start_ticks = SDL_GetPerformanceCounter();
	sdl_ctx.now_ticks = sdl_ctx.start_ticks;
	sdl_ctx.performance_frequency = SDL_GetPerformanceFrequency();

	SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_VULKAN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
	if (hidden)
		window_flags |= SDL_WINDOW_HIDDEN;
	sdl_ctx.window = SDL_CreateWindow("Canadian Golf", width, height, window_flags);
	if (!sdl_ctx.window) {
		sdl_log_error("SDL_CreateWindow failed: %s\n", SDL_GetError());
		return false;
	}

	sdl_ctx.needs_redraw = true;

	return true;
}

internal void
sdl_quit() {
	SDL_DestroyWindow(sdl_ctx.window);
	SDL_Quit();
}

internal void
sdl_handle_event(const SDL_Event *event) {
	switch (event->type) {
		case SDL_EVENT_QUIT:
			sdl_ctx.should_quit = true;
			break;

		// Window Events
		case SDL_EVENT_WINDOW_SHOWN:
		case SDL_EVENT_WINDOW_EXPOSED:
		case SDL_EVENT_WINDOW_RESTORED:
		case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
			sdl_ctx.needs_redraw = true;
			break;

		// Mouse Events
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP: {
			app_input.mouse.coords = { event->button.x, event->button.y };
			if (event->button.button == SDL_BUTTON_LEFT) {
				app_input.mouse.left.current_state = event->button.down;
			}
			app_input.last_input_type = IN_MOUSE;
		} break;

		case SDL_EVENT_MOUSE_MOTION: {
			app_input.mouse.coords = { event->motion.x, event->motion.y };
			app_input.last_input_type = IN_MOUSE;
		} break;

		// Keyboard Events
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP: {
			for (u32 i = 0; i < ARRAY_COUNT(app_input.buttons); i++) {
				Button *button = &app_input.buttons[i];
				if (button_is_id(button, (s32)event->key.key)) {
					button->current_state = event->key.down;
				}
			}
			app_input.last_input_type = IN_KEYBOARD;
		} break;
	}
}

// With wait set, blocks until there is at least one event, so an idle game uses no CPU.
internal void
sdl_process_input(bool8 wait) {
	app_input_set_previous_states();

	SDL_Event event;
	if (wait) {
		if (SDL_WaitEvent(&event)) {
			sdl_handle_event(&event);
		} else {
			sdl_log_error("SDL_WaitEvent failed: %s\n", SDL_GetError());
			sdl_ctx.should_quit = true;
		}
	}

	while (SDL_PollEvent(&event)) {
		sdl_handle_event(&event);
	}
}

internal void
sdl_update_time() {
	sdl_ctx.last_ticks = sdl_ctx.now_ticks;
	sdl_ctx.now_ticks = SDL_GetPerformanceCounter();

	const float64 frequency = (float64)sdl_ctx.performance_frequency;
	sdl_ctx.frame_time_s = (float64)(sdl_ctx.now_ticks - sdl_ctx.last_ticks) / frequency;
	sdl_ctx.run_time_s   = (float64)(sdl_ctx.now_ticks - sdl_ctx.start_ticks) / frequency;
}
