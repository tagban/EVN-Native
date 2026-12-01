/* Music (music.c): sound-only movies, decoded and played. Ids from music_open, 0: it can't be
 * played (no file, or no decoder on this platform). */
#pragma once

int music_open(const char* host_path);
void music_start(int id);
void music_stop(int id);
void music_rewind(int id);
int music_done(int id);
void music_volume(int id, float v); /* 0..1 */
void music_close(int id);
void music_mute(int on); /* the player's mute, from wave_mute */
