/* What the engine can ask from doom_port.c besides the usual i_*.h */
#ifndef DOOM_PORT_H
#define DOOM_PORT_H

#include <stddef.h>

/* The picture may still be read by the host after I_FinishUpdateAsync(): wait before writing to it */
void I_FinishUpdateAsync(void);
void I_WaitFrame(void);
/* Instead of waiting: go on in another picture, when everything above first_row is going to be drawn again. The rows
   from first_row are copied. */
void I_NextFrame(int first_row);

int I_HasTwoCores(void);
/* In how many strips to draw the view */
int I_Strips(void);
/* The 3D view starts here, for doom_engine_times() */
void I_ViewStart(void);
/* Calls work on two cores at the same time and returns when both are done */
void I_RunOnBothCores(void (*work)(void *));

/* Fast memory if there is some, otherwise normal memory. NULL when there is no memory at all. */
void *I_AllocFast(size_t size);
void I_FreeFast(void *memory);

#endif
