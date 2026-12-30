#include "audio.h"

#include <stdlib.h>
#include <string.h>

#include <pthread.h>

#include "miniaudio.h"

#define AUDIO_CAPTURECAPACITY AUDIO_SAMPLERATE /* one second */
/* Thirty seconds per speaker (Dirk, step 2.2: the twelve
   of step 2.1 "could be bigger still"): Axon synthesises clone
   speech per sentence and delivers a whole sentence's PCM
   in one burst, so the ring must hold a full sentence, not
   a realtime trickle - and a talkative clone sends several.
   Drop-oldest in the ring below is only the emergency valve
   for what even this cannot hold. */
#define AUDIO_PLAYBACKCAPACITY (AUDIO_SAMPLERATE * 30)
#define AUDIO_JITTERSAMPLES 960 /* 60 ms before a speaker starts sounding */

typedef struct {
    BOOL used;
    uint32_t participant;
    BOOL sequencestarted;
    uint32_t nextsequence;
    BOOL sounding;
    int16_t samples[AUDIO_PLAYBACKCAPACITY];
    int read;
    int write;
    int count;
} AUDIOSPEAKER;

struct AUDIO {
    ma_device device;
    BOOL deviceinited;
    BOOL started;
    pthread_mutex_t mutex;
    BOOL talking;
    int16_t capture[AUDIO_CAPTURECAPACITY];
    int captureread;
    int capturewrite;
    int capturecount;
    AUDIOSPEAKER speakers[AUDIO_MAXSPEAKERS];
};

static void AUDIO_RINGPUSH(int16_t *ring, int capacity, int *read, int *write, int *count,
                           const int16_t *samples, int samplescount)
{
  for(int i = 0; i < samplescount; i++)
  {
    if(*count >= capacity)
    {
      /* Emergency valve only: a full ring drops its oldest
         sample. The capacities are sized so this does not
         happen in normal play (see AUDIO_PLAYBACKCAPACITY). */
      *read = (*read + 1) % capacity;
      (*count)--;
    }
    ring[*write] = samples[i];
    *write = (*write + 1) % capacity;
    (*count)++;
  }
}

static int16_t AUDIO_RINGPOP(int16_t *ring, int capacity, int *read, int *write, int *count)
{
  (void)write;
  if(*count <= 0)
  {
    return 0;
  }
  int16_t sample = ring[*read];
  *read = (*read + 1) % capacity;
  (*count)--;
  return sample;
}

static void AUDIO_DATACALLBACK(ma_device *device, void *output, const void *input, ma_uint32 framecount)
{
  AUDIO *v = (AUDIO *)device->pUserData;
  if(!v)
  {
    return;
  }
  if(input)
  {
    AUDIO_PUSHCAPTURE(v, (const int16_t *)input, (int)framecount);
  }
  if(output)
  {
    AUDIO_PULLPLAYBACK(v, (int16_t *)output, (int)framecount);
  }
}

AUDIO *AUDIO_CREATE(void)
{
  AUDIO *v = (AUDIO *)calloc(1, sizeof(AUDIO));
  if(!v)
  {
    return NULL;
  }
  pthread_mutex_init(&v->mutex, NULL);
  return v;
}

void AUDIO_DESTROY(AUDIO *v)
{
  if(!v)
  {
    return;
  }
  AUDIO_STOP(v);
  pthread_mutex_destroy(&v->mutex);
  free(v);
}

BOOL AUDIO_START(AUDIO *v)
{
  if(!v)
  {
    return FALSE;
  }
  if(v->started)
  {
    return TRUE;
  }

  ma_device_config config = ma_device_config_init(ma_device_type_duplex);
  config.capture.format = ma_format_s16;
  config.capture.channels = 1;
  config.playback.format = ma_format_s16;
  config.playback.channels = 1;
  config.sampleRate = AUDIO_SAMPLERATE;
  config.dataCallback = AUDIO_DATACALLBACK;
  config.pUserData = v;

  if(ma_device_init(NULL, &config, &v->device) != MA_SUCCESS)
  {
    return FALSE;
  }
  v->deviceinited = TRUE;
  if(ma_device_start(&v->device) != MA_SUCCESS)
  {
    ma_device_uninit(&v->device);
    v->deviceinited = FALSE;
    return FALSE;
  }
  v->started = TRUE;
  return TRUE;
}

void AUDIO_STOP(AUDIO *v)
{
  if(!v)
  {
    return;
  }
  if(v->deviceinited)
  {
    ma_device_uninit(&v->device);
    v->deviceinited = FALSE;
  }
  v->started = FALSE;
}

void AUDIO_SETTALKING(AUDIO *v, BOOL talking)
{
  if(!v)
  {
    return;
  }
  pthread_mutex_lock(&v->mutex);
  if(talking && !v->talking)
  {
    v->captureread = 0;
    v->capturewrite = 0;
    v->capturecount = 0;
  }
  v->talking = talking;
  pthread_mutex_unlock(&v->mutex);
}

int AUDIO_CAPTUREAVAILABLE(AUDIO *v)
{
  if(!v)
  {
    return 0;
  }
  pthread_mutex_lock(&v->mutex);
  int count = v->capturecount;
  pthread_mutex_unlock(&v->mutex);
  return count;
}

int AUDIO_READCAPTURE(AUDIO *v, int16_t *out, int maxsamples)
{
  if(!v || !out || maxsamples <= 0)
  {
    return 0;
  }
  pthread_mutex_lock(&v->mutex);
  int count = v->capturecount < maxsamples ? v->capturecount : maxsamples;
  for(int i = 0; i < count; i++)
  {
    out[i] = AUDIO_RINGPOP(v->capture, AUDIO_CAPTURECAPACITY,
                           &v->captureread, &v->capturewrite, &v->capturecount);
  }
  pthread_mutex_unlock(&v->mutex);
  return count;
}

void AUDIO_PUSHCAPTURE(AUDIO *v, const int16_t *samples, int count)
{
  if(!v || !samples || count <= 0)
  {
    return;
  }
  pthread_mutex_lock(&v->mutex);
  if(v->talking)
  {
    AUDIO_RINGPUSH(v->capture, AUDIO_CAPTURECAPACITY,
                   &v->captureread, &v->capturewrite, &v->capturecount,
                   samples, count);
  }
  pthread_mutex_unlock(&v->mutex);
}

static AUDIOSPEAKER *AUDIO_FINDSPEAKER(AUDIO *v, uint32_t participant)
{
  for(int i = 0; i < AUDIO_MAXSPEAKERS; i++)
  {
    if(v->speakers[i].used && v->speakers[i].participant == participant)
    {
      return &v->speakers[i];
    }
  }
  return NULL;
}

static AUDIOSPEAKER *AUDIO_GETSPEAKER(AUDIO *v, uint32_t participant)
{
  AUDIOSPEAKER *speaker = AUDIO_FINDSPEAKER(v, participant);
  if(speaker)
  {
    return speaker;
  }
  for(int i = 0; i < AUDIO_MAXSPEAKERS; i++)
  {
    if(!v->speakers[i].used)
    {
      memset(&v->speakers[i], 0, sizeof(AUDIOSPEAKER));
      v->speakers[i].used = TRUE;
      v->speakers[i].participant = participant;
      return &v->speakers[i];
    }
  }
  /* All slots busy: reuse the quietest one. Sixteen
     simultaneous speakers never happens in a world; this
     only keeps the seventeenth from breaking the rest. */
  speaker = &v->speakers[0];
  for(int i = 1; i < AUDIO_MAXSPEAKERS; i++)
  {
    if(v->speakers[i].count < speaker->count)
    {
      speaker = &v->speakers[i];
    }
  }
  memset(speaker, 0, sizeof(AUDIOSPEAKER));
  speaker->used = TRUE;
  speaker->participant = participant;
  return speaker;
}

void AUDIO_PUSHPCM(AUDIO *v, uint32_t participant, uint32_t sequence, const int16_t *samples, int count)
{
  if(!v || !samples || count <= 0)
  {
    return;
  }
  pthread_mutex_lock(&v->mutex);
  AUDIOSPEAKER *speaker = AUDIO_GETSPEAKER(v, participant);
  if(speaker->sequencestarted)
  {
    if(sequence < speaker->nextsequence)
    {
      pthread_mutex_unlock(&v->mutex);
      return; /* late or duplicate: its moment has passed */
    }
    if(sequence > speaker->nextsequence)
    {
      /* A gap (a dropped package, a new utterance): the
         jitter buffer cannot wait for what is not coming,
         so the stream resynchronises on this package. */
      speaker->read = 0;
      speaker->write = 0;
      speaker->count = 0;
      speaker->sounding = FALSE;
    }
  }
  speaker->sequencestarted = TRUE;
  speaker->nextsequence = sequence + 1;
  AUDIO_RINGPUSH(speaker->samples, AUDIO_PLAYBACKCAPACITY,
                 &speaker->read, &speaker->write, &speaker->count,
                 samples, count);
  pthread_mutex_unlock(&v->mutex);
}

void AUDIO_ENDSTREAM(AUDIO *v, uint32_t participant)
{
  if(!v)
  {
    return;
  }
  pthread_mutex_lock(&v->mutex);
  AUDIOSPEAKER *speaker = AUDIO_FINDSPEAKER(v, participant);
  if(speaker)
  {
    memset(speaker, 0, sizeof(AUDIOSPEAKER));
  }
  pthread_mutex_unlock(&v->mutex);
}

void AUDIO_CLEARPLAYBACK(AUDIO *v)
{
  if(!v)
  {
    return;
  }
  pthread_mutex_lock(&v->mutex);
  memset(v->speakers, 0, sizeof(v->speakers));
  pthread_mutex_unlock(&v->mutex);
}

void AUDIO_PULLPLAYBACK(AUDIO *v, int16_t *out, int count)
{
  if(!out || count <= 0)
  {
    return;
  }
  memset(out, 0, sizeof(int16_t) * (size_t)count);
  if(!v)
  {
    return;
  }

  pthread_mutex_lock(&v->mutex);
  for(int i = 0; i < AUDIO_MAXSPEAKERS; i++)
  {
    AUDIOSPEAKER *speaker = &v->speakers[i];
    if(!speaker->used)
    {
      continue;
    }
    if(!speaker->sounding && speaker->count >= AUDIO_JITTERSAMPLES)
    {
      speaker->sounding = TRUE;
    }
    if(!speaker->sounding)
    {
      continue;
    }
    if(speaker->count == 0)
    {
      /* Underrun: back to buffering, so the next burst is
         played as one stream instead of stutter. */
      speaker->sounding = FALSE;
    }
  }

  for(int frame = 0; frame < count; frame++)
  {
    int mix = 0;
    for(int i = 0; i < AUDIO_MAXSPEAKERS; i++)
    {
      AUDIOSPEAKER *speaker = &v->speakers[i];
      if(!speaker->used || !speaker->sounding || speaker->count == 0)
      {
        continue;
      }
      mix += AUDIO_RINGPOP(speaker->samples, AUDIO_PLAYBACKCAPACITY,
                           &speaker->read, &speaker->write, &speaker->count);
      if(speaker->count == 0)
      {
        speaker->sounding = FALSE;
      }
    }
    if(mix > 32767) mix = 32767;
    if(mix < -32768) mix = -32768;
    out[frame] = (int16_t)mix;
  }
  pthread_mutex_unlock(&v->mutex);
}
