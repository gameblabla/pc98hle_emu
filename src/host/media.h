#ifndef PC98_HOST_MEDIA_H
#define PC98_HOST_MEDIA_H

/* Capture back end for the headless front end: still images and video.
   Frames are handed over as packed 0x00RRGGBB pixels, top row first. */

#include "types.h"

int media_write_png(const char *path, const u32 *rgb, unsigned w, unsigned h);

typedef struct MediaRecorder MediaRecorder;

/* Matroska container carrying ZMBV video and signed 16-bit stereo PCM.
   audio_rate of 0 records video only. */
MediaRecorder *media_rec_open(const char *path, unsigned w, unsigned h,
                              unsigned audio_rate, double fps);
int media_rec_video(MediaRecorder *r, const u32 *rgb);
int media_rec_audio(MediaRecorder *r, const s16 *interleaved, unsigned frames);
const char *media_rec_error(const MediaRecorder *r);
void media_rec_close(MediaRecorder *r);

#endif
