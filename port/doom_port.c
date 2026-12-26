/*
 * PrBoom platform layer: memory, files, time, picture, input and sound, all through struct doom_host.
 * GNU GPL, version 2 or later. The sound mixer is based on prboom-go (retro-go, ESP32_P4_Launcher).
 */
#include "doom_port.h"
#include "doom_engine.h"
#include "rg_system.h"

#include <doomdef.h>
#include <doomstat.h>
#include <d_event.h>
#include <d_main.h>
#include <g_game.h>
#include <i_main.h>
#include <i_sound.h>
#include <i_system.h>
#include <i_video.h>
#include <m_argv.h>
#include <m_misc.h>
#include <mus2mid.h>
#include <midifile.h>
#include <oplplayer.h>
#include <r_fps.h>
#include <s_sound.h>
#include <sounds.h>
#include <st_stuff.h>
#include <v_video.h>
#include <w_wad.h>

#include <setjmp.h>
#include <stdarg.h>

#undef malloc
#undef calloc
#undef realloc
#undef free
#undef strdup
#undef fopen
#undef fclose

/* The variables of this file are cleared with those of the engine before every run */
static struct doom_host host;
static jmp_buf leave;
static char error_text[160];
static bool has_error;

/* ── Clean start ─────────────────────────────────────────────────────────────────────────────────────────
 * The build puts all variables of the engine in two sections. A run ends by putting their initial values
 * back, so between two runs nothing is kept outside those sections. */
#ifdef ESP_PLATFORM
/* doom_engine.lf sorts the sections by name: 0 comes before and ~ after every variable */
static char _doom_data_start[16] __attribute__((section(".data.0"), aligned(16), used)) = {1};
static char _doom_data_end[16] __attribute__((section(".data.~"), aligned(16), used)) = {1};
static char _doom_bss_start[16] __attribute__((section(".bss.0"), aligned(16), used));
static char _doom_bss_end[16] __attribute__((section(".bss.~"), aligned(16), used));
#else
extern char _doom_data_start[], _doom_data_end[], _doom_bss_start[], _doom_bss_end[];
#endif

static bool is_between(const void *variable, const char *start, const char *end) {
  return (const char *) variable >= start && (const char *) variable < end;
}

/* ── Memory ─────────────────────────────────────────────────────────────────────────────────────────────── */
struct block {
  struct block *next, *previous;
  size_t size;
  size_t padding;
};
static struct block *blocks;
static size_t memory_used, memory_peak;

void *doom_malloc(size_t size) {
  if (memory_used + size + sizeof(struct block) > host.memory_limit)
    return NULL;
  struct block *block = host.alloc(size + sizeof(struct block));
  if (block == NULL)
    return NULL;
  block->size = size + sizeof(struct block);
  block->previous = NULL;
  block->next = blocks;
  if (blocks != NULL)
    blocks->previous = block;
  blocks = block;
  memory_used += block->size;
  if (memory_used > memory_peak)
    memory_peak = memory_used;
  return block + 1;
}

void doom_free(void *memory) {
  if (memory == NULL)
    return;
  struct block *block = (struct block *) memory - 1;
  if (block->previous != NULL) {
    block->previous->next = block->next;
  } else {
    blocks = block->next;
  }
  if (block->next != NULL)
    block->next->previous = block->previous;
  memory_used -= block->size;
  host.release(block);
}

void *doom_host_alloc(size_t size) { return host.alloc(size); }
void doom_host_release(void *memory) { host.release(memory); }

void *doom_calloc(size_t count, size_t size) {
  void *memory = doom_malloc(count * size);
  if (memory != NULL)
    memset(memory, 0, count * size);
  return memory;
}

void *doom_realloc(void *memory, size_t size) {
  if (memory == NULL)
    return doom_malloc(size);
  void *result = doom_malloc(size);
  if (result != NULL) {
    const size_t old = ((struct block *) memory - 1)->size - sizeof(struct block);
    memcpy(result, memory, old < size ? old : size);
    doom_free(memory);
  }
  return result;
}

char *doom_strdup(const char *text) {
  const size_t size = strlen(text) + 1;
  char *copy = doom_malloc(size);
  return copy == NULL ? NULL : memcpy(copy, text, size);
}

/* ── Files ──────────────────────────────────────────────────────────────────────────────────────────────── */
#define MAX_FILES 8
static FILE *files[MAX_FILES];

FILE *doom_fopen(const char *path, const char *mode) {
  for (int i = 0; i < MAX_FILES; i++) {
    if (files[i] == NULL) {
      files[i] = fopen(path, mode);
      /* Lumps are read with a seek each: a small buffer keeps that quick on every filesystem */
      if (files[i] != NULL)
        setvbuf(files[i], NULL, _IOFBF, 4096);
      return files[i];
    }
  }
  return NULL;
}

int doom_fclose(FILE *file) {
  for (int i = 0; i < MAX_FILES; i++) {
    if (files[i] == file)
      files[i] = NULL;
  }
  return fclose(file);
}

const void *doom_wad_data;
const char *doom_wad_name;
size_t doom_wad_size;

static const char *name_of(const char *path) {
  const char *slash = strrchr(path, '/');
  return slash == NULL ? path : slash + 1;
}

int doom_load_file(const char *path, void *buffer, size_t size) {
  if (host.load_file != NULL)
    return host.load_file(host.context, name_of(path), buffer, size);
  FILE *file = fopen(path, "rb");
  if (file == NULL)
    return -1;
  int length = -1;
  if (fseek(file, 0, SEEK_END) == 0 && (length = ftell(file)) >= 0 && size > 0) {
    if (size > (size_t) length)
      size = length;
    if (fseek(file, 0, SEEK_SET) != 0 || (size > 0 && fread(buffer, size, 1, file) != 1))
      length = -1;
  }
  fclose(file);
  return length;
}

/* Writes a second file first, so that a failed write leaves the old one as it was */
int doom_store_file(const char *path, const void *data, size_t size) {
  if (host.store_file != NULL)
    return host.store_file(host.context, name_of(path), data, size);
  char temp[256];
  if (snprintf(temp, sizeof(temp), "%s.new", path) >= (int) sizeof(temp))
    return false;
  FILE *file = fopen(temp, "wb");
  if (file == NULL)
    return false;
  bool ok = fwrite(data, size, 1, file) == 1;
  ok = fclose(file) == 0 && ok; /* the last data is written here */
  /* A worn card can report success and store nothing */
  file = ok ? fopen(temp, "rb") : NULL;
  ok = file != NULL;
  uint8_t part[256];
  for (size_t done = 0; ok && done < size; done += sizeof(part)) {
    const size_t count = size - done < sizeof(part) ? size - done : sizeof(part);
    ok = fread(part, count, 1, file) == 1 && memcmp(part, (const uint8_t *) data + done, count) == 0;
  }
  if (file != NULL)
    fclose(file);
  if (!ok) {
    remove(temp);
    return false;
  }
  remove(path); /* FAT cannot rename over a file that exists */
  return rename(temp, path) == 0;
}

/* ── Leaving ────────────────────────────────────────────────────────────────────────────────────────────── */
void doom_panic(const char *message) {
  has_error = true;
  snprintf(error_text, sizeof(error_text), "%s", message);
  longjmp(leave, 1);
}
void doom_exit(int code) { longjmp(leave, 1); }
int doom_atexit(void (*function)(void)) { return 0; }
void I_SafeExit(int rc) { longjmp(leave, 1); }

void rg_system_vlog(int level, const char *tag, const char *format, va_list args) {
  static char line[200];
  static size_t used;
  used += vsnprintf(line + used, sizeof(line) - used, format, args);
  if (used >= sizeof(line))
    used = sizeof(line) - 1;
  if (used > 0 && (line[used - 1] == '\n' || used == sizeof(line) - 1)) {
    while (used > 0 && line[used - 1] == '\n')
      line[--used] = '\0';
    if (used > 0)
      host.log(host.context, line);
    used = 0;
  }
}

/* ── Time and system ────────────────────────────────────────────────────────────────────────────────────── */
int I_GetTimeMS(void) { return (int) (host.time_us() / 1000); }
bool I_SmoothPicture(void) { return host.smooth; }
int I_GetTimeFrac(void) { return (int) ((host.time_us() * TICRATE % 1000000) * 65536 / 1000000); }
int I_GetTime(void) { return (int) (host.time_us() * TICRATE / 1000000); }
void I_uSleep(unsigned long usecs) { host.sleep_ms(usecs < 1000 ? 1 : usecs / 1000); }
void I_SleepToNextTic(void) {
  const int64_t now = host.time_us();
  const int64_t next = ((now * TICRATE / 1000000 + 1) * 1000000 + TICRATE - 1) / TICRATE;
  host.sleep_ms((uint32_t) ((next - now + 999) / 1000));
}
const char *I_DoomExeDir(void) { return host.save_directory; }
const char *I_SigString(char *buf, size_t sz, int signum) { return ""; }

void I_Init(void) {
  snd_channels = 8;
  snd_samplerate = DOOM_SAMPLE_RATE;
  realtic_clock_rate = 100;
}

/* ── Picture ────────────────────────────────────────────────────────────────────────────────────────────── */
static uint16_t palette[256];
static uint32_t frame_count;
static bool frame_pending;
#define MAX_FAST 8
static void *fast_blocks[MAX_FAST];
#define SMOOTH_FRAME_US 16667
static uint8_t *fast_colormap;
int current_palette;

void I_StartFrame(void) {}
void I_UpdateNoBlit(void) {}
void I_EndDisplay(void) {}
bool I_StartDisplay(void) { return true; }
void I_UpdateVideoMode(void) {}
void I_ShutdownGraphics(void) {}

static uint32_t prepare_us, draw_us;
static int64_t view_start;

void I_WaitFrame(void) {
  if (!frame_pending)
    return;
  frame_pending = false;
  const int64_t start = host.time_us();
  host.wait_frame(host.context);
  view_start += host.time_us() - start;
}

/* The host is done with the picture before the last one, because it takes one picture at a time */
static unsigned char *other_picture;

void I_NextFrame(int first_row) {
  if (!frame_pending)
    return;
  if (other_picture == NULL) {
    I_WaitFrame();
    return;
  }
  frame_pending = false;
  unsigned char *const last = screens[0].data;
  screens[0].data = other_picture;
  other_picture = last;
  const int pitch = screens[0].byte_pitch;
  memcpy(screens[0].data + first_row * pitch, last + first_row * pitch, (SCREENHEIGHT - first_row) * pitch);
}

int I_Strips(void) { return host.strips > 0 ? host.strips : 10; }

int I_HasTwoCores(void) { return host.run_on_both != NULL; }


void I_ViewStart(void) { view_start = host.time_us(); }

void I_RunOnBothCores(void (*work)(void *)) {
  const int64_t start = host.time_us();
  prepare_us += start - view_start;
  host.run_on_both(host.context, work, NULL);
  view_start = host.time_us();
  draw_us += view_start - start;
}

void doom_engine_times(uint32_t *prepare, uint32_t *draw) {
  *prepare = prepare_us;
  *draw = draw_us;
  prepare_us = draw_us = 0;
}

void *I_AllocFast(size_t size) {
  void **place = fast_blocks;
  while (*place != NULL)
    if (++place == fast_blocks + MAX_FAST)
      return NULL;
  void *memory = host.alloc_fast != NULL ? host.alloc_fast(size) : NULL;
  return *place = memory != NULL ? memory : host.alloc(size);
}

void I_FreeFast(void *memory) {
  if (memory == NULL)
    return;
  for (int i = 0; i < MAX_FAST; i++)
    if (fast_blocks[i] == memory)
      fast_blocks[i] = NULL;
  host.release(memory);
}

static void finish_update(void) {
  frame_count++;
  host.frame(host.context, screens[0].data, palette);
  frame_pending = host.wait_frame != NULL;
}

static void next_picture(void);

void I_FinishUpdate(void) {
  finish_update();
  I_WaitFrame();
  next_picture();
}

void I_FinishUpdateAsync(void) {
  finish_update();
  next_picture();
}

static void next_picture(void) {
  if (!movement_smooth)
    return;
  /* Pictures between the tics: at most one for each refresh of the display, and always leave some time to others */
  static int64_t next_frame;
  const int64_t now = host.time_us();
  next_frame += SMOOTH_FRAME_US;
  if (next_frame < now || next_frame > now + SMOOTH_FRAME_US)
    next_frame = now;
  host.sleep_ms(next_frame > now + 1000 ? (uint32_t) ((next_frame - now) / 1000) : 1);
}

void I_SetPalette(int pal) {
  uint16_t *colors = V_BuildPalette(pal, 16);
  memcpy(palette, colors, sizeof(palette));
  Z_Free(colors);
  current_palette = pal;
}

/* The light table is read for every pixel: a copy in fast memory when the host has some */
const void *I_FastColormap(const void *lump, size_t size) {
  if (fast_colormap == NULL && host.alloc_fast != NULL)
    fast_colormap = host.alloc_fast(size);
  return fast_colormap != NULL ? memcpy(fast_colormap, lump, size) : lump;
}

void I_InitGraphics(void) {
  for (int i = 0; i < 3; i++) {
    screens[i].width = SCREENWIDTH;
    screens[i].height = SCREENHEIGHT;
    screens[i].byte_pitch = doom_engine_pitch(SCREENWIDTH);
  }
  /* With two cores the view is drawn in strips that have their own fast memory */
  const size_t size = screens[0].byte_pitch * SCREENHEIGHT;
  screens[0].data = I_HasTwoCores() ? doom_malloc(size) : I_AllocFast(size);
  if (screens[0].data == NULL)
    doom_panic("No memory for the picture");
  memset(screens[0].data, 0, size);
  if (I_HasTwoCores() && host.wait_frame != NULL)
    other_picture = doom_malloc(size);
  screens[0].not_on_heap = true;
  screens[4].width = SCREENWIDTH;
  screens[4].height = ST_SCALED_HEIGHT + 1;
  screens[4].byte_pitch = doom_engine_pitch(SCREENWIDTH);
}

/* ── Input ──────────────────────────────────────────────────────────────────────────────────────────────── */
static int key_of_usage(uint8_t usage) {
  static const char DIGITS[] = "1234567890";
  static const uint8_t SPECIAL[][2] = {
      {0x28, KEYD_ENTER},     {0x58, KEYD_ENTER},      {0x29, KEYD_ESCAPE},   {0x2A, KEYD_BACKSPACE},
      {0x2B, KEYD_TAB},       {0x2C, ' '},             {0x2D, KEYD_MINUS},    {0x2E, KEYD_EQUALS},
      {0x36, ','},            {0x37, '.'},             {0x38, '/'},           {0x39, KEYD_CAPSLOCK},
      {0x48, KEYD_PAUSE},     {0x4F, KEYD_RIGHTARROW}, {0x50, KEYD_LEFTARROW}, {0x51, KEYD_DOWNARROW},
      {0x52, KEYD_UPARROW},   {0xE0, KEYD_RCTRL},      {0xE1, KEYD_RSHIFT},   {0xE2, KEYD_RALT},
      {0xE4, KEYD_RCTRL},     {0xE5, KEYD_RSHIFT},     {0xE6, KEYD_RALT},
  };
  if (usage >= 0x04 && usage <= 0x1D)
    return 'a' + usage - 0x04;
  if (usage >= 0x1E && usage <= 0x27)
    return DIGITS[usage - 0x1E];
  if (usage >= 0x3A && usage <= 0x43)
    return KEYD_F1 + usage - 0x3A;
  if (usage == 0x44)
    return KEYD_F11;
  if (usage == 0x45)
    return KEYD_F12;
  for (size_t i = 0; i < sizeof(SPECIAL) / sizeof(SPECIAL[0]); i++) {
    if (SPECIAL[i][0] == usage)
      return SPECIAL[i][1];
  }
  return 0;
}

void I_StartTic(void) {
  if (*host.stop)
    longjmp(leave, 1);
  struct doom_event input;
  while (host.poll_event(host.context, &input)) {
    event_t event = {0};
    if (input.type == DOOM_EVENT_MOUSE) {
      event.type = ev_mouse;
      event.data1 = input.buttons;
      event.data2 = input.dx;
      event.data3 = input.wheel;
    } else {
      event.type = input.type == DOOM_EVENT_KEY_DOWN ? ev_keydown : ev_keyup;
      event.data1 = key_of_usage(input.key);
      if (event.data1 == 0)
        continue;
    }
    D_PostEvent(&event);
  }
}

/* ── Sound ──────────────────────────────────────────────────────────────────────────────────────────────── */
#define CHANNELS 8

struct sound {
  uint16_t unused1;
  uint16_t samplerate;
  uint16_t length;
  uint16_t unused2;
  uint8_t samples[];
};
struct channel {
  const struct sound *volatile sound;
  uint32_t position; /* 16.16 */
  uint32_t step;
  int start;
  uint8_t left, right;
};

int snd_card = 1, mus_card = 1;
int snd_samplerate = DOOM_SAMPLE_RATE;
static struct channel channels[CHANNELS];
static const struct sound *sounds[NUMSFX];
static uint32_t sound_size[NUMSFX];
static const music_player_t *music = &opl_synth_player;
static volatile bool music_playing;
static bool audio_running;
/* The game and the audio thread both use the music player */
static volatile int music_lock;

static void lock_music(void) {
  while (__atomic_exchange_n(&music_lock, 1, __ATOMIC_ACQUIRE))
    host.sleep_ms(1);
}
static void unlock_music(void) { __atomic_store_n(&music_lock, 0, __ATOMIC_RELEASE); }

static void set_volume(struct channel *channel, int volume, int separation) {
  /* volume 0..127 with the setting of the menu, separation 0 = left, 255 = right */
  if (volume < 0)
    volume = 0;
  if (volume > 127)
    volume = 127;
  separation = separation < 0 ? 0 : separation > 255 ? 255 : separation;
  channel->left = volume * (255 - separation * separation / 255) / 255;
  separation = 255 - separation;
  channel->right = volume * (255 - separation * separation / 255) / 255;
}

int I_StartSound(int id, int slot, int volume, int separation, int pitch, int priority) {
  if (sounds[id] == NULL)
    return -1;
  int best = 0;
  for (int i = 0; i < CHANNELS; i++) {
    if (channels[i].sound == NULL) {
      best = i;
      break;
    }
    if (channels[i].start < channels[best].start)
      best = i;
  }
  struct channel *channel = &channels[best];
  channel->sound = NULL;
  channel->position = 0;
  channel->step = ((uint32_t) sounds[id]->samplerate << 16) / DOOM_SAMPLE_RATE;
  channel->start = gametic;
  set_volume(channel, volume, separation);
  __atomic_store_n(&channel->sound, sounds[id], __ATOMIC_RELEASE);
  return best;
}

void I_UpdateSoundParams(int handle, int volume, int separation, int pitch) {
  if (handle >= 0 && handle < CHANNELS)
    set_volume(&channels[handle], volume, separation);
}
void I_StopSound(int handle) {
  if (handle >= 0 && handle < CHANNELS)
    channels[handle].sound = NULL;
}
bool I_SoundIsPlaying(int handle) { return handle >= 0 && handle < CHANNELS && channels[handle].sound != NULL; }
bool I_AnySoundStillPlaying(void) {
  for (int i = 0; i < CHANNELS; i++) {
    if (channels[i].sound != NULL)
      return true;
  }
  return false;
}
void I_SetChannels(void) {}

void doom_engine_audio(int16_t *samples, size_t frames) {
  if (music_playing && snd_MusicVolume > 0 && !__atomic_exchange_n(&music_lock, 1, __ATOMIC_ACQUIRE)) {
    music->render(samples, frames);
    unlock_music();
  } else {
    memset(samples, 0, frames * 2 * sizeof(int16_t));
  }
  for (int c = 0; c < CHANNELS; c++) {
    struct channel *channel = &channels[c];
    const struct sound *sound = __atomic_load_n(&channel->sound, __ATOMIC_ACQUIRE);
    if (sound == NULL)
      continue;
    uint32_t position = channel->position;
    for (size_t i = 0; i < frames; i++) {
      if (position >> 16 >= sound->length) {
        channel->sound = NULL;
        break;
      }
      const int value = (int) sound->samples[position >> 16] - 128;
      const int left = samples[2 * i] + value * channel->left;
      const int right = samples[2 * i + 1] + value * channel->right;
      samples[2 * i] = left > 32767 ? 32767 : left < -32768 ? -32768 : left;
      samples[2 * i + 1] = right > 32767 ? 32767 : right < -32768 ? -32768 : right;
      position += channel->step;
    }
    channel->position = position;
  }
}

void I_InitSound(void) {
  for (int i = 1; i < NUMSFX; i++) {
    const int lump = S_sfx[i].lumpnum;
    if (lump < 0)
      continue;
    const struct sound *sound = W_CacheLumpNum(lump);
    /* A damaged lump must not be read past its end */
    if (W_LumpLength(lump) >= (int) sizeof(struct sound) && sound->samplerate != 0 &&
        sizeof(struct sound) + sound->length <= (size_t) W_LumpLength(lump))
      sounds[i] = sound;
  }
  music->init(DOOM_SAMPLE_RATE);
  music->setvolume(snd_MusicVolume);
  if (host.audio_start != NULL) {
    audio_running = true;
    host.audio_start(host.context);
  }
}
void I_ShutdownSound(void) {}
void I_InitMusic(void) {}
void I_ShutdownMusic(void) {}

/* Song handles are numbers, so they also fit where pointers are larger than int */
static const void *songs[4];

int I_RegisterSong(const void *data, size_t len) {
  uint8_t *midi = NULL;
  size_t midi_size = 0;
  const void *song;
  lock_music();
  if (mus2mid(data, len, &midi, &midi_size, 64) == 0) {
    song = music->registersong(midi, midi_size);
  } else {
    song = music->registersong(data, len);
  }
  unlock_music();
  if (midi != NULL)
    Z_Free(midi);
  for (int i = 0; i < 4 && song != NULL; i++) {
    if (songs[i] == NULL) {
      songs[i] = song;
      return i + 1;
    }
  }
  return 0;
}
static const void *song_of(int handle) { return handle >= 1 && handle <= 4 ? songs[handle - 1] : NULL; }

void I_UnRegisterSong(int handle) {
  if (song_of(handle) == NULL)
    return;
  lock_music();
  music->unregistersong(songs[handle - 1]);
  unlock_music();
  songs[handle - 1] = NULL;
}
void I_PlaySong(int handle, int looping) {
  if (song_of(handle) == NULL)
    return;
  lock_music();
  music->play(song_of(handle), looping);
  music_playing = true;
  unlock_music();
}
void I_PauseSong(int handle) {
  lock_music();
  music->pause();
  music_playing = false;
  unlock_music();
}
void I_ResumeSong(int handle) {
  lock_music();
  music->resume();
  music_playing = true;
  unlock_music();
}
void I_StopSong(int handle) {
  lock_music();
  music->stop();
  music_playing = false;
  unlock_music();
}
void I_SetMusicVolume(int volume) {
  lock_music();
  music->setvolume(volume);
  unlock_music();
}

/* ── Start ──────────────────────────────────────────────────────────────────────────────────────────────── */
bool doom_engine_run(const struct doom_host *new_host, struct doom_result *result) {
  memset(result, 0, sizeof(*result));
  const size_t data_size = _doom_data_end - _doom_data_start;
  /* Variables from different files, at zero and not: the build must have put them where they can be reset */
  if (!is_between(&snd_card, _doom_data_start, _doom_data_end) || !is_between(&usegamma, _doom_bss_start, _doom_bss_end) ||
      !is_between(&precache, _doom_data_start, _doom_data_end) || !is_between(&gametic, _doom_bss_start, _doom_bss_end) ||
      !is_between(&host, _doom_bss_start, _doom_bss_end)) {
    result->error = true;
    snprintf(result->message, sizeof(result->message), "The build placed the variables wrong (%u bytes)",
             (unsigned) data_size);
    return false;
  }
  char *const initial_values = new_host->alloc(data_size);
  if (initial_values == NULL) {
    result->error = true;
    snprintf(result->message, sizeof(result->message), "No memory to start (%u bytes)", (unsigned) data_size);
    return false;
  }
  memcpy(initial_values, _doom_data_start, data_size);
  memset(_doom_bss_start, 0, _doom_bss_end - _doom_bss_start);
  host = *new_host;
  doom_wad_data = host.wad_data;
  doom_wad_name = host.wad;
  doom_wad_size = host.wad_size;

  static const char *arguments[8];
  int count = 0;
  arguments[count++] = "doom";
  arguments[count++] = "-iwad";
  arguments[count++] = host.wad;
  arguments[count++] = "-save";
  arguments[count++] = host.save_directory;
  myargc = count;
  myargv = arguments;
  SCREENWIDTH = host.width >= DOOM_WIDTH && host.width <= DOOM_MAX_WIDTH ? host.width : DOOM_WIDTH;
  SCREENHEIGHT = host.height >= DOOM_HEIGHT && host.height <= DOOM_MAX_HEIGHT ? host.height : DOOM_HEIGHT;

  if (setjmp(leave) == 0) {
    Z_Init();
    D_DoomMain();
  }

  if (audio_running)
    host.audio_stop(host.context);
  if (configuration_loaded && setjmp(leave) == 0)
    M_SaveDefaults();
  for (int i = 0; i < MAX_FILES; i++) {
    if (files[i] != NULL)
      fclose(files[i]);
  }
  while (blocks != NULL) {
    struct block *next = blocks->next;
    host.release(blocks);
    blocks = next;
    result->leaked_blocks++;
  }
  for (int i = 0; i < MAX_FAST; i++)
    if (fast_blocks[i] != NULL)
      host.release(fast_blocks[i]);
  if (fast_colormap != NULL)
    host.release(fast_colormap);
  result->error = has_error;
  memcpy(result->message, error_text, sizeof(error_text));
  result->peak_memory = memory_peak;
  result->frames = frame_count;
  /* Last: this also clears the variables of this file */
  memcpy(_doom_data_start, initial_values, data_size);
  memset(_doom_bss_start, 0, _doom_bss_end - _doom_bss_start);
  new_host->release(initial_values);
  return !result->error;
}
