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

#define STRIPS 16
#define COMMANDS 8192
#define NONE 0xffff

enum { DRAW_COLUMN, DRAW_TRANSLUCENT, DRAW_TRANSLATED, DRAW_FUZZ, DRAW_SPAN };

struct command {
  const byte *source;
  const byte *colormap;
  const byte *table; /* translation or translucency */
  int frac, step;    /* a fuzz column has its position in the fuzz table in frac */
  union {
    int height;                        /* column: 0 or the height of the texture */
    struct { uint16_t yfrac, ystep; }; /* span: only 6.10 bits matter, the texture is 64 high */
  };
  uint16_t x : 12, type : 4; /* x within the strip */
  uint16_t y, count, next;
};

int r_queue_active;
int r_queue_count;

static struct command *commands;
static uint16_t first[STRIPS], last[STRIPS];
static int strip_width, strip_height;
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

static void draw_column(const struct command *c, byte *dest, int pitch) {
  const byte *source = c->source, *colormap = c->colormap, *table = c->table;
  const int step = c->step, height = c->height;
  int frac = c->frac, count = c->count;
#define OPAQUE(texel) colormap[texel]
#define TRANSLATED(texel) colormap[table[texel]]
#define TRANSLUCENT(texel) table[(*dest << 8) + colormap[texel]]
  if (c->type == DRAW_COLUMN) {
    COLUMN_LOOP(OPAQUE)
  } else if (c->type == DRAW_TRANSLATED) {
    COLUMN_LOOP(TRANSLATED)
  } else {
    COLUMN_LOOP(TRANSLUCENT)
  }
}

static void draw_fuzz(const struct command *c, byte *dest, int pitch) {
  const byte *colormap = c->colormap + 6 * 256;
  int position = c->frac;
  for (int count = c->count; count > 0; count--, dest += pitch) {
    *dest = colormap[dest[FUZZ[position] * pitch]];
    if (++position == FUZZTABLE)
      position = 0;
  }
}

static void draw_span(const struct command *c, byte *dest) {
  const byte *source = c->source, *colormap = c->colormap;
  /* Both positions in one number: 6.10 bits each, so one addition moves both */
  unsigned position = (unsigned) c->yfrac << 16 | ((unsigned) c->frac & 0xffff);
  /* A negative step of x borrows from y, which its carry gives back */
  const unsigned step = ((unsigned) c->ystep << 16) + (int16_t) c->step;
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
  while ((strip = atomic_fetch_add(&next_strip, 1)) < STRIPS) {
    const int left = strip * strip_width;
    const int width = MIN(strip_width, viewwidth - left);
    if (width <= 0 || first[strip] == NONE)
      continue;
    byte *const picture = drawvars.byte_topleft + left;
    if (drawn_before)
      copy_strip(memory, strip_width, picture, drawvars.byte_pitch, width);
    for (int i = first[strip]; i != NONE; i = commands[i].next) {
      const struct command *c = &commands[i];
      byte *dest = memory + c->y * strip_width + c->x;
      if (c->type == DRAW_SPAN)
        draw_span(c, dest);
      else if (c->type == DRAW_FUZZ)
        draw_fuzz(c, dest, strip_width);
      else
        draw_column(c, dest, strip_width);
    }
    copy_strip(picture, drawvars.byte_pitch, memory, strip_width, width);
  }
}

static void clear(void) {
  r_queue_count = 0;
  for (int i = 0; i < STRIPS; i++)
    first[i] = last[i] = NONE;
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
static struct command *add(int strip) {
  if (r_queue_count == COMMANDS)
    R_QueueFlush();
  const int index = r_queue_count++;
  commands[index].next = NONE;
  if (first[strip] == NONE)
    first[strip] = index;
  else
    commands[last[strip]].next = index;
  last[strip] = index;
  return &commands[index];
}

static struct command *add_column(draw_column_vars_t *dcvars, int type) {
  const int count = dcvars->yh - dcvars->yl + 1;
  if (count <= 0)
    return NULL;
#ifdef RANGECHECK
  if ((unsigned) dcvars->x >= viewwidth || dcvars->yl < 0 || dcvars->yh >= viewheight)
    I_Error("R_Queue: %i to %i at %i", dcvars->yl, dcvars->yh, dcvars->x);
#endif
  const int strip = dcvars->x / strip_width;
  struct command *c = add(strip);
  c->type = type;
  c->x = dcvars->x - strip * strip_width;
  c->y = dcvars->yl;
  c->count = count;
  c->source = dcvars->source;
  c->colormap = dcvars->colormap;
  c->frac = dcvars->texturemid + (dcvars->yl - centery) * dcvars->iscale;
  c->step = dcvars->iscale;
  c->height = dcvars->texheight;
  return c;
}

static void queue_column(draw_column_vars_t *dcvars) { add_column(dcvars, DRAW_COLUMN); }

static void queue_translucent(draw_column_vars_t *dcvars) {
  struct command *c = add_column(dcvars, DRAW_TRANSLUCENT);
  if (c != NULL)
    c->table = tranmap;
}

static void queue_translated(draw_column_vars_t *dcvars) {
  struct command *c = add_column(dcvars, DRAW_TRANSLATED);
  if (c != NULL)
    c->table = dcvars->translation;
}

static void queue_fuzz(draw_column_vars_t *dcvars) {
  /* It reads the pixels above and below */
  if (!dcvars->yl)
    dcvars->yl = 1;
  if (dcvars->yh == viewheight - 1)
    dcvars->yh = viewheight - 2;
  struct command *c = add_column(dcvars, DRAW_FUZZ);
  if (c == NULL)
    return;
  c->colormap = fullcolormap;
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
  while (x <= dsvars->x2) {
    const int strip = x / strip_width;
    const int count = MIN(dsvars->x2 + 1, (strip + 1) * strip_width) - x;
    struct command *c = add(strip);
    c->type = DRAW_SPAN;
    c->x = x - strip * strip_width;
    c->y = dsvars->y;
    c->count = count;
    c->source = dsvars->source;
    c->colormap = dsvars->colormap;
    c->frac = xfrac >> 6;
    c->step = dsvars->xstep >> 6;
    c->yfrac = yfrac >> 6;
    c->ystep = dsvars->ystep >> 6;
    x += count;
    xfrac += (unsigned) dsvars->xstep * count;
    yfrac += (unsigned) dsvars->ystep * count;
  }
}

void R_QueueBegin(void) {
  if (!I_HasTwoCores() || V_GetMode() != VID_MODE8 || drawvars.filterwall != RDRAW_FILTER_POINT ||
      drawvars.filterfloor != RDRAW_FILTER_POINT || drawvars.filtersprite != RDRAW_FILTER_POINT ||
      drawvars.filterpatch != RDRAW_FILTER_POINT || drawvars.filterz != RDRAW_FILTER_POINT)
    return;
  strip_width = ((viewwidth + STRIPS - 1) / STRIPS + 3) & ~3;
  strip_height = viewheight;
  if (commands == NULL && (commands = malloc(COMMANDS * sizeof(*commands))) == NULL)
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
  drawn_before = 0;
  r_queue_active = 1;
}

void R_QueueEnd(void) {
  if (!r_queue_active)
    return;
  R_QueueFlush();
  r_queue_active = 0;
}
