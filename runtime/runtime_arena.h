#ifndef TASH_RUNTIME_ARENA_H
#define TASH_RUNTIME_ARENA_H

#include <stddef.h>

typedef struct TashArenaChunk {
    struct TashArenaChunk *next;
    size_t cap;
    size_t used;
    unsigned char data[];
} TashArenaChunk;

extern _Thread_local TashArenaChunk *tash_arena_fast_cur;

#endif
