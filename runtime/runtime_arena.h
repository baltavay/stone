#ifndef STONE_RUNTIME_ARENA_H
#define STONE_RUNTIME_ARENA_H

#include <stddef.h>

typedef struct StoneArenaChunk {
    struct StoneArenaChunk *next;
    size_t cap;
    size_t used;
    unsigned char data[];
} StoneArenaChunk;

extern _Thread_local StoneArenaChunk *stone_arena_fast_cur;

#endif
