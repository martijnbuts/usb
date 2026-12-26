/*
 * Draws the 3D view with two processor cores. This program is free software under the GNU GPL, version 2 or later.
 *
 * While the renderer walks through the level, every column and span is only written down. The view is then drawn
 * in vertical strips: a strip fits in fast memory, and each core takes the next strip that is left.
 */
#ifndef R_QUEUE_H
#define R_QUEUE_H

#include "r_draw.h"

extern int r_queue_active;
extern int r_queue_count;

void R_QueueBegin(void);
void R_QueueEnd(void);
/* Draws what is written down so far, before memory that it points at is given back */
void R_QueueFlush(void);
R_DrawColumn_f R_QueueColumnFunc(enum column_pipeline_e type);
void R_QueueSpan(draw_span_vars_t *dsvars);

#endif
