#ifndef GOLF_MEMORY_H
#define GOLF_MEMORY_H

// All of the game's memory is one block, reserved at boot and split into arenas.

struct Arena {
  u8 *base;
  u64 size;
  u64 used;
};

struct Game_Memory {
  Arena perm;    // lives as long as the program
  Arena frame;   // reset at the start of every frame
  Arena scratch; // temporary, released with arena_temp_end()
};

struct Arena_Temp {
  Arena *arena;
  u64 used;
};

#define KILOBYTES(n) ((u64)(n) * 1024)
#define MEGABYTES(n) (KILOBYTES(n) * 1024)

#define PERM_ARENA_SIZE    MEGABYTES(96) // holds CUI's heap
#define FRAME_ARENA_SIZE   MEGABYTES(16)
#define SCRATCH_ARENA_SIZE MEGABYTES(16)

#define ARENA_PUSH_STRUCT(arena, T)   ((T *)arena_push((arena), sizeof(T), alignof(T)))
#define ARENA_PUSH_ARRAY(arena, T, n) ((T *)arena_push((arena), sizeof(T) * (u64)(n), alignof(T)))

// returns zeroed memory, stops the program if the arena is full
internal void*
arena_push(Arena *arena, u64 size, u64 align) {
  u64 start = (arena->used + align - 1) & ~(align - 1);

  if (start > arena->size || size > arena->size - start) {
    app_log_error("arena_push(): out of memory (%llu bytes requested, %llu of %llu used)\n", size, arena->used, arena->size);
    SDL_TriggerBreakpoint();
    exit(1);
  }

  arena->used = start + size;

  void *result = arena->base + start;
  SDL_memset(result, 0, size);
  return result;
}

inline void
arena_reset(Arena *arena) {
  arena->used = 0;
}

inline Arena_Temp
arena_temp_begin(Arena *arena) {
  return { arena, arena->used };
}

inline void
arena_temp_end(Arena_Temp temp) {
  temp.arena->used = temp.used;
}

#endif // GOLF_MEMORY_H
