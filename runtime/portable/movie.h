/* movie.h: the pictures of QuickTime's movies (quicktime.c), decoded by the platform: AVFoundation
 * on Apple platforms (movie_mac.m), Media Foundation on Windows (movie_win.c), GStreamer on Linux
 * (movie_gst.c); none elsewhere (movie_none.c), where a movie with pictures doesn't open and the
 * game goes on without it.
 *
 * Frames come out as 0x00RRGGBB, w x h, in display order; the decoder reads ahead only as far as
 * the time asked for, and goes back to the start for an earlier time (a movie that loops). */
#pragma once

#include <stdint.h>

typedef struct MovieDec MovieDec;

/* a movie file on the host (one in a zip too: vfile's path); NULL if it has no pictures or can't
 * be read. *w, *h: its picture's size; *seconds: its length. */
MovieDec* moviedec_open(const char* path, int* w, int* h, double* seconds);

/* the frame on screen at t seconds: 1 and *pixels when it differs from the one last returned (or
 * none was), else 0 */
int moviedec_frame(MovieDec* m, double t, const uint32_t** pixels);

void moviedec_close(MovieDec* m);
