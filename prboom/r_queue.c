/* See r_queue.h. This program is free software under the GNU GPL, version 2 or later. */
#include "doomstat.h"
#include "r_main.h"
#include "r_draw.h"
#include "r_queue.h"
#include "v_video.h"
#include "z_zone.h"
#include "i_video.h"
#include "doom_port.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#define MAX_STRIPS 16
/* Slow memory is read and written in lines of 64 bytes, so commands are small and those of a strip lie together */
#define CHUNK_COMMANDS 63
#define CHUNKS 256
#define MAX_HEIGHTS 16

enum { DRAW_COLUMN, DRAW_SPAN, DRAW_FUZZ, DRAW_TABLE }; /* DRAW_TABLE: a struct extra follows */

struct command {
  const byte *source;
  union {
    int frac;           /* column; a fuzz column has its position in the fuzz table here */
    unsigned position;  /* span: y and x in the texture, 6.10 bits each, so one addition moves both */
  };
  unsigned step;        /* column: the lowest 4 bits are the number of the height */
  unsigned x : 6, y : 9, count : 9, light : 6, type : 2; /* x within the strip, light: row of the colormap */
};

struct extra {
  const byte *table;
  int translucent;
  int unused[2];
};

struct chunk {
  struct command commands[CHUNK_COMMANDS];
  struct chunk *next;
  int count;
  int unused[2];
};
_Static_assert(sizeof(struct command) == 16 && sizeof(struct extra) == 16 && sizeof(struct chunk) == 1024, "size");

int r_queue_active;
int r_queue_count; /* chunks in use */

static struct chunk *chunks;
static struct chunk *first[MAX_STRIPS], *last[MAX_STRIPS];
static int strips, strip_width, strip_height;
static int heights[MAX_HEIGHTS], height_count;
static byte *strip_memory[2];
static size_t strip_size;
static int drawn_before; /* the picture already holds a part of this view */
static int fuzz_position;
static atomic_int next_strip, next_memory;

#define FUZZTABLE 50
static const signed char FUZZ[FUZZTABLE] = {
  1,-1,1,-1,1,1,-1, 1,1,-1,1,1,1,-1, 1,1,1,-1,-1,-1,-1, 1,-1,-1,1,1,1,1,-1, 1,-1,1,1,-1,-1,1, 1,-1,-1,-1,-1,1,1,
  1,1,-1,1,1,-1,1
};

/* ── Drawing ── */
#define COLUMN_LOOP(color) \
  if (height & (height - 1)) { \
    const int limit = height << FRACBITS; \
    if (frac < 0) \
      while ((frac += limit) < 0); \
    else \
      while (frac >= limit) \
        frac -= limit; \
    do { \
      *dest = color(source[frac >> FRACBITS]); \
      dest += pitch; \
      if ((frac += step) >= limit) \
        frac -= limit; \
    } while (--count); \
  } else if (height == 0) { \
    do { \
      *dest = color(source[frac >> FRACBITS]); \
      dest += pitch; \
      frac += step; \
    } while (--count); \
  } else { \
    const unsigned mask = height - 1; \
    do { \
      *dest = color(source[((unsigned) frac >> FRACBITS) & mask]); \
      dest += pitch; \
      frac += step; \
    } while (--count); \
  }

static void draw_column(const struct command *c, byte *dest, int pitch, const struct extra *extra) {
  const byte *source = c->source, *colormap = fullcolormap + c->light * 256;
  const int step = c->step & ~15, height = heights[c->step & 15];
  int frac = c->frac, count = c->count;
#define OPAQUE(texel) colormap[texel]
#define TRANSLATED(texel) colormap[table[texel]]
#define TRANSLUCENT(texel) table[(*dest << 8) + colormap[texel]]
  if (extra == NULL) {
    COLUMN_LOOP(OPAQUE)
  } else {
    const byte *table = extra->table;
    if (extra->translucent) {
      COLUMN_LOOP(TRANSLUCENT)
    } else {
      COLUMN_LOOP(TRANSLATED)
    }
  }
}

static void draw_fuzz(const struct command *c, byte *dest, int pitch) {
  const byte *colormap = fullcolormap + 6 * 256;
  int position = c->frac;
  for (int count = c->count; count > 0; count--, dest += pitch) {
    *dest = colormap[dest[FUZZ[position] * pitch]];
    if (++position == FUZZTABLE)
      position = 0;
  }
}

static void draw_span(const struct command *c, byte *dest) {
  const byte *source = c->source, *colormap = fullcolormap + c->light * 256;
  unsigned position = c->position;
  const unsigned step = c->step;
  unsigned count = c->count;
#define TEXEL ((unsigned) colormap[source[(position >> 20 & 4032) | (position >> 10 & 63)]])
  while (count && ((size_t) dest & 3)) {
    *dest++ = TEXEL;
    position += step;
    count--;
  }
  for (; count >= 4; count -= 4, dest += 4) {
    unsigned word = TEXEL;
    position += step;
    word |= TEXEL << 8;
    position += step;
    word |= TEXEL << 16;
    position += step;
    word |= TEXEL << 24;
    position += step;
    *(unsigned *) dest = word;
  }
  while (count--) {
    *dest++ = TEXEL;
    position += step;
  }
}

static void copy_strip(byte *to, int to_pitch, const byte *from, int from_pitch, int width) {
  for (int y = 0; y < strip_height; y++, to += to_pitch, from += from_pitch)
    memcpy(to, from, width);
}

/* Runs on both cores at the same time */
static void draw_strips(void *unused) {
  byte *const memory = strip_memory[atomic_fetch_add(&next_memory, 1)];
  int strip;
  while ((strip = atomic_fetch_add(&next_strip, 1)) < strips) {
    const int left = strip * strip_width;
    const int width = MIN(strip_width, viewwidth - left);
    if (width <= 0 || first[strip] == NULL)
      continue;
    byte *const picture = drawvars.byte_topleft + left;
    if (drawn_before)
      copy_strip(memory, strip_width, picture, drawvars.byte_pitch, width);
    for (const struct chunk *chunk = first[strip]; chunk != NULL; chunk = chunk->next) {
      const struct command *const end = chunk->commands + chunk->count;
      for (const struct command *c = chunk->commands; c < end; c++) {
        byte *dest = memory + c->y * strip_width + c->x;
        switch (c->type) {
          case DRAW_COLUMN:
            draw_column(c, dest, strip_width, NULL);
            break;
          case DRAW_SPAN:
            draw_span(c, dest);
            break;
          case DRAW_FUZZ:
            draw_fuzz(c, dest, strip_width);
            break;
          case DRAW_TABLE:
            draw_column(c, dest, strip_width, (const struct extra *) (c + 1));
            c++;
            break;
        }
      }
    }
    copy_strip(picture, drawvars.byte_pitch, memory, strip_width, width);
  }
}

static void clear(void) {
  r_queue_count = 0;
  for (int i = 0; i < MAX_STRIPS; i++)
    first[i] = last[i] = NULL;
}

void R_QueueFlush(void) {
  if (r_queue_count == 0)
    return;
  if (!drawn_before && viewwidth == SCREENWIDTH && viewwindowy == 0) {
    I_NextFrame(viewheight);
    drawvars.byte_topleft = screens[0].data;
  } else {
    I_WaitFrame();
  }
  atomic_store(&next_strip, 0);
  atomic_store(&next_memory, 0);
  I_RunOnBothCores(draw_strips);
  drawn_before = 1;
  clear();
}

/* ── Writing down ── */
static struct command *add(int strip, int count) {
  struct chunk *chunk = last[strip];
  if (chunk == NULL || chunk->count + count > CHUNK_COMMANDS) {
    if (r_queue_count == CHUNKS)
      R_QueueFlush();
    struct chunk *const fresh = &chunks[r_queue_count++];
    fresh->next = NULL;
    fresh->count = 0;
    if (first[strip] == NULL)
      first[strip] = fresh;
    else
      last[strip]->next = fresh;
    last[strip] = chunk = fresh;
  }
  struct command *const c = &chunk->commands[chunk->count];
  chunk->count += count;
  return c;
}

static struct command *add_column(draw_column_vars_t *dcvars, int type) {
  const int count = dcvars->yh - dcvars->yl + 1;
  if (count <= 0)
    return NULL;
#ifdef RANGECHECK
  if ((unsigned) dcvars->x >= viewwidth || dcvars->yl < 0 || dcvars->yh >= viewheight)
    I_Error("R_Queue: %i to %i at %i", dcvars->yl, dcvars->yh, dcvars->x);
#endif
  int frac = dcvars->texturemid + (dcvars->yl - centery) * dcvars->iscale;
  int height = dcvars->texheight;
  /* A piece of a sprite does not repeat, only rounding can put it just above its first pixel */
  if (dcvars->drawingmasked) {
    height = 0;
    if (frac < 0)
      frac = 0;
  }
  int number = 0;
  while (number < height_count && heights[number] != height)
    number++;
  if (number == height_count) {
    if (height_count == MAX_HEIGHTS) {
      R_QueueFlush();
      number = height_count = 0;
    }
    heights[height_count++] = height;
  }
  const int strip = dcvars->x / strip_width;
  struct command *c = add(strip, type == DRAW_TABLE ? 2 : 1);
  c->type = type;
  c->x = dcvars->x - strip * strip_width;
  c->y = dcvars->yl;
  c->count = count;
  c->source = dcvars->source;
  if (type != DRAW_FUZZ)
    c->light = (dcvars->colormap - fullcolormap) >> 8;
  c->frac = frac;
  c->step = (dcvars->iscale & ~15) | number;
  return c;
}

static void queue_column(draw_column_vars_t *dcvars) { add_column(dcvars, DRAW_COLUMN); }

static void add_table(draw_column_vars_t *dcvars, const byte *table, int translucent) {
  struct command *c = add_column(dcvars, DRAW_TABLE);
  if (c == NULL)
    return;
  struct extra *const extra = (struct extra *) (c + 1);
  extra->table = table;
  extra->translucent = translucent;
}

static void queue_translucent(draw_column_vars_t *dcvars) { add_table(dcvars, tranmap, 1); }
static void queue_translated(draw_column_vars_t *dcvars) { add_table(dcvars, dcvars->translation, 0); }

static void queue_fuzz(draw_column_vars_t *dcvars) {
  /* It reads the pixels above and below */
  if (!dcvars->yl)
    dcvars->yl = 1;
  if (dcvars->yh == viewheight - 1)
    dcvars->yh = viewheight - 2;
  struct command *c = add_column(dcvars, DRAW_FUZZ);
  if (c == NULL)
    return;
  c->frac = fuzz_position;
  fuzz_position = (fuzz_position + c->count) % FUZZTABLE;
}

R_DrawColumn_f R_QueueColumnFunc(enum column_pipeline_e type) {
  switch (type) {
    case RDC_PIPELINE_TRANSLUCENT:
      return queue_translucent;
    case RDC_PIPELINE_TRANSLATED:
      return queue_translated;
    case RDC_PIPELINE_FUZZ:
      return queue_fuzz;
    default:
      return queue_column;
  }
}

void R_QueueSpan(draw_span_vars_t *dsvars) {
  int x = dsvars->x1;
  unsigned xfrac = dsvars->xfrac, yfrac = dsvars->yfrac;
  /* A negative step of x borrows from y, which its carry gives back */
  const unsigned step = ((unsigned) dsvars->ystep >> 6 << 16) + (int16_t) (dsvars->xstep >> 6);
  const int light = (dsvars->colormap - fullcolormap) >> 8;
  while (x <= dsvars->x2) {
    const int strip = x / strip_width;
    const int count = MIN(dsvars->x2 + 1, (strip + 1) * strip_width) - x;
    struct command *c = add(strip, 1);
    c->type = DRAW_SPAN;
    c->x = x - strip * strip_width;
    c->y = dsvars->y;
    c->count = count;
    c->light = light;
    c->source = dsvars->source;
    c->position = yfrac >> 6 << 16 | (xfrac >> 6 & 0xffff);
    c->step = step;
    x += count;
    xfrac += (unsigned) dsvars->xstep * count;
    yfrac += (unsigned) dsvars->ystep * count;
  }
}

void R_QueueBegin(void) {
  if (!I_HasTwoCores() || V_GetMode() != VID_MODE8 || drawvars.filterwall != RDRAW_FILTER_POINT ||
      drawvars.filterfloor != RDRAW_FILTER_POINT || drawvars.filtersprite != RDRAW_FILTER_POINT ||
      drawvars.filterpatch != RDRAW_FILTER_POINT || drawvars.filterz != RDRAW_FILTER_POINT || viewheight > 511)
    return;
  /* At most 64 wide */
  strips = MIN(MAX_STRIPS, I_Strips());
  strip_width = ((viewwidth + strips - 1) / strips + 3) & ~3;
  if (strip_width > 64) {
    strip_width = 64;
    strips = (viewwidth + 63) / 64;
  }
  strip_height = viewheight;
  if (chunks == NULL && (chunks = malloc(CHUNKS * sizeof(*chunks))) == NULL)
    return;
  const size_t size = strip_width * strip_height;
  if (size > strip_size) {
    strip_size = 0;
    for (int i = 0; i < 2; i++) {
      I_FreeFast(strip_memory[i]);
      if ((strip_memory[i] = I_AllocFast(size)) == NULL)
        return;
    }
    strip_size = size;
  }
  clear();
  height_count = 0;
  drawn_before = 0;
  r_queue_active = 1;
}

void R_QueueEnd(void) {
  if (!r_queue_active)
    return;
  R_QueueFlush();
  r_queue_active = 0;
}
