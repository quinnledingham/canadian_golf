#ifndef GOLF_SDL_H
#define GOLF_SDL_H

struct SDL_Context {
	bool8 should_quit;
	bool8 needs_redraw; // the loop sleeps while this is false
	SDL_Window *window;

	u64 start_ticks;
	u64 now_ticks;
	u64 last_ticks;
	u64 performance_frequency;

	float64 run_time_s;
	float64 frame_time_s;
};

// Log Categories
enum {
  GOLFO_SDL = SDL_LOG_CATEGORY_CUSTOM,
  GOLFO_APP,
  GOLFO_VULKAN,
};

#define app_log(fmt, ...) SDL_Log("(app) " fmt, ##__VA_ARGS__)
#define app_log_error(fmt, ...) SDL_LogError(GOLFO_APP, "(app) " fmt, ##__VA_ARGS__)

#define sdl_log(fmt, ...) SDL_Log("(sdl) " fmt, ##__VA_ARGS__)
#define sdl_log_error(fmt, ...) SDL_LogError(SDL_LOG_CATEGORY_ERROR, "(sdl) " fmt, ##__VA_ARGS__)

#endif // GOLF_SDL_H
