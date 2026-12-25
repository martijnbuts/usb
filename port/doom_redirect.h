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
void doom_exit(int code) __attribute__((noreturn));
int doom_atexit(void (*function)(void));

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
