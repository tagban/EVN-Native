/* movie.h without a decoder: no movie with pictures opens (the game goes on without it) */
#include <stddef.h>

#include "movie.h"

MovieDec* moviedec_open(const char* path, int* w, int* h, double* seconds)
{
    (void)path, (void)w, (void)h, (void)seconds;
    return NULL;
}

int moviedec_frame(MovieDec* m, double t, const uint32_t** pixels)
{
    (void)m, (void)t, (void)pixels;
    return 0;
}

void moviedec_close(MovieDec* m) { (void)m; }
