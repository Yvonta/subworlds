#pragma once

/*
 * audio - step 2's voice path: one miniaudio duplex device
 * at Axon's one audio format, 16000 Hz mono int16.
 *
 * Capture is push-to-talk: while talking is on, the device
 * callback fills a small capture ring and the app drains it
 * in 320-sample (20 ms) packages for Axon; while talking is
 * off, captured audio is discarded, so nothing is ever
 * buffered from before the key press.
 *
 * Playback is per speaker. Axon sends each speaker's PCM
 * with a speaker header (participant + per-speaker
 * sequence) and has already applied that listener's
 * distance/room gain to the samples (Axon app.c
 * APP_SENDPCM, reality.c REALITY_CANHEAR), so this side
 * only has to jitter-buffer, mix the speakers who are
 * sounding at the same moment, and play the result as
 * delivered - no second gain, no panning.
 */

#include <stdint.h>

#include "commons.h"

#define AUDIO_SAMPLERATE 16000
#define AUDIO_CAPTURECHUNK 320 /* 20 ms, Axon's 20-40 ms norm */
#define AUDIO_MAXSPEAKERS 16

/* The device, the rings and the per-speaker playback
   slots live in audio.c, like the websocketclient's
   internals live in its .c file. */
typedef struct AUDIO AUDIO;

/* Allocates the buffers only; no device is touched until
   AUDIO_START, so the protocol test can exercise the
   rings headlessly. */
AUDIO *AUDIO_CREATE(void);
void AUDIO_DESTROY(AUDIO *v);

/* Opens the default microphone + output as one duplex
   device at 16000 Hz mono int16 and starts it. Returns
   FALSE when the machine has no usable device; the rest
   of the client keeps working without voice. */
BOOL AUDIO_START(AUDIO *v);
void AUDIO_STOP(AUDIO *v);

/* Push-to-talk gate. Turning it on clears the capture
   ring first, so a package never carries audio from
   before the press. */
void AUDIO_SETTALKING(AUDIO *v, BOOL talking);
int AUDIO_CAPTUREAVAILABLE(AUDIO *v);
/* Copies up to maxsamples captured samples out, in order.
   Returns how many were copied. */
int AUDIO_READCAPTURE(AUDIO *v, int16_t *out, int maxsamples);
/* The device callback's half of capture, public so the
   test can drive it without a device. */
void AUDIO_PUSHCAPTURE(AUDIO *v, const int16_t *samples, int count);

/* Queues one received PCM package for its speaker, behind
   that speaker's earlier packages. Late or duplicate
   sequences are dropped. Playback of a speaker starts
   once a small jitter buffer (60 ms) has filled. */
void AUDIO_PUSHPCM(AUDIO *v, uint32_t participant, uint32_t sequence, const int16_t *samples, int count);
/* Ends one speaker's stream (Axon's ENDSTREAM with that
   speaker's header): his buffered tail is dropped. */
void AUDIO_ENDSTREAM(AUDIO *v, uint32_t participant);
void AUDIO_CLEARPLAYBACK(AUDIO *v);
/* Mixes the next count samples of all sounding speakers
   into out (silence where nobody sounds). This is the
   playback device callback's core, public for the test. */
void AUDIO_PULLPLAYBACK(AUDIO *v, int16_t *out, int count);
