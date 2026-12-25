/* Included before every engine file: memory and files go through the port, so all of it can be cleaned up */
#pragma once
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void *doom_malloc(size_t size);
void *doom_calloc(size_t count, size_t size);
void *doom_realloc(void *memory, size_t size);
void doom_free(void *memory);
char *doom_strdup(const char *text);
FILE *doom_fopen(const char *path, const char *mode);
int doom_fclose(FILE *file);
/* Whole files; the host may keep them. doom_load_file copies at most size bytes and returns the size of the file or -1 */
int doom_load_file(const char *path, void *buffer, size_t size);
int doom_store_file(const char *path, const void *data, size_t size);
void doom_exit(int code) __attribute__((noreturn));
int doom_atexit(void (*function)(void));

void *doom_host_alloc(size_t size);
void doom_host_release(void *memory);

extern const void *doom_wad_data;
extern const char *doom_wad_name;
extern size_t doom_wad_size;

#define malloc doom_malloc
#define calloc doom_calloc
#define realloc doom_realloc
#define free doom_free
#undef strdup
#define strdup doom_strdup
#define fopen doom_fopen
#define fclose doom_fclose
#define exit doom_exit
#define atexit doom_atexit
