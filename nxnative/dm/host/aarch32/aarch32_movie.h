#pragma once

#include "aarch32_cpu.h"

enum dm_a32_movie_symbol {
#define A32_MOVIE_SYMBOL(id, name) DM_A32_MOVIE_##id,
#include "aarch32_movie_symbols.h"
#undef A32_MOVIE_SYMBOL
    DM_A32_MOVIE_SYMBOL_COUNT
};

struct dm_a32_movie;
struct dm_a32_nvn;

int dm_a32_movie_symbol(const char *name);
int dm_a32_movie_is_hook(int symbol);
struct dm_a32_movie *dm_a32_movie_create(struct dm_a32_cpu *cpu, uint32_t veneer,
                                         uint32_t scratch, uint32_t return_hook);
void dm_a32_movie_destroy(struct dm_a32_movie *movie);
int dm_a32_movie_set_symbol(struct dm_a32_movie *movie, int symbol, uint32_t address, uint32_t expected);
int dm_a32_movie_ready(const struct dm_a32_movie *movie);
int dm_a32_movie_dispatch(struct dm_a32_movie *movie, struct dm_a32_nvn *nvn,
                          struct dm_a32_cpu_context *thread, int symbol);
int dm_a32_movie_return(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread);
int dm_a32_movie_deliver(struct dm_a32_movie *movie, struct dm_a32_cpu_context *thread, uint64_t now);
