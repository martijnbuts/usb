/*
 * Runs PrBoom as a library: one call that plays until the player quits or stop is set, and then leaves no
 * memory, file or variable behind, so it can be started again. This program is free software under the
 * GNU GPL, version 2 or later, like PrBoom itself.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_WIDTH 320
#define DOOM_HEIGHT 200
#define DOOM_MAX_WIDTH 640
#define DOOM_MAX_HEIGHT 480
#define DOOM_SAMPLE_RATE 22050

/* Bytes from one row of the picture to the next. A power of two would put a whole column in the same place of the cache. */
static inline int doom_engine_pitch(int width) { return width % 256 == 0 ? width + 64 : width; }

enum doom_event_type { DOOM_EVENT_KEY_DOWN, DOOM_EVENT_KEY_UP, DOOM_EVENT_MOUSE };

struct doom_event {
  uint8_t type;
  uint8_t key;     /* a HID keyboard usage (page 7) */
  uint8_t buttons; /* mouse: bit 0 left, bit 1 right, bit 2 middle */
  int8_t wheel;
  int16_t dx; /* counts to the right */
};

/* All functions are called from the thread of doom_engine_run(), except audio_fill() which is yours to call */
struct doom_host {
  void *context;
  const char *wad;            /* full path of the IWAD, or only a name for messages with wad_data */
  const void *wad_data;       /* the IWAD in memory that can be read during the whole run, such as mapped flash; or NULL */
  size_t wad_size;
  const char *save_directory; /* must exist; also holds prboom.cfg. Not used with load_file and store_file */
  size_t memory_limit;        /* bytes; the engine drops cached graphics to stay below it */
  volatile bool *stop;        /* set from any thread to end the game */
  void *(*alloc)(size_t size);
  void (*release)(void *memory);
  void *(*alloc_fast)(size_t size); /* fast memory for the parts that are used most, given back with release; may be NULL or return NULL */
  bool smooth; /* up to 60 pictures a second, moving between the 35 steps of the game */
  int64_t (*time_us)(void);
  void (*sleep_ms)(uint32_t ms);
  void (*log)(void *context, const char *line);
  /* The size of the picture, at least DOOM_WIDTH x DOOM_HEIGHT and at most the maximum; 0 for DOOM_WIDTH x DOOM_HEIGHT */
  int width;
  int height;
  /* height rows of width palette indexes, doom_engine_pitch(width) apart, and 256 RGB565 colours, valid during the call. With wait_frame the pixels stay
     valid until that is called or until the next call of frame has returned, so the host can go on with them while the
     engine makes the next picture. */
  void (*frame)(void *context, const uint8_t *pixels, const uint16_t *palette);
  void (*wait_frame)(void *context); /* returns when the pixels are no longer read; may be NULL */
  /* Calls work(argument) on two cores at the same time and returns when both are done. NULL to draw with one core. */
  void (*run_on_both)(void *context, void (*work)(void *argument), void *argument);
  int strips; /* the 3D view is drawn in this many strips by two cores, at most 16; 0 for the default */
  bool (*poll_event)(void *context, struct doom_event *event);
  /* The sound is ready: doom_engine_audio() may be called from another thread until audio_stop returns.
     Both may be NULL for no sound. audio_stop must wait until no call is running. */
  void (*audio_start)(void *context);
  void (*audio_stop)(void *context);
  /* Set both to keep the saved games and settings yourself, or leave both NULL to use save_directory.
     load_file copies at most size bytes and returns the size of the whole file, or -1 when there is none. */
  int (*load_file)(void *context, const char *name, void *buffer, size_t size);
  bool (*store_file)(void *context, const char *name, const void *data, size_t size);
};

struct doom_result {
  bool error;
  char message[160];
  size_t peak_memory;
  unsigned leaked_blocks; /* given back by the clean-up, for information */
  uint32_t frames;
};

/* One run at a time. Needs about 32 KB of stack. Returns false with a message after an error. */
bool doom_engine_run(const struct doom_host *host, struct doom_result *result);

/* Microseconds spent on writing down and on drawing the 3D view since the last call; from any thread */
void doom_engine_times(uint32_t *prepare, uint32_t *draw);

/* Mixes the next stereo samples of effects and music */
void doom_engine_audio(int16_t *samples, size_t frames);

#ifdef __cplusplus
}
#endif
