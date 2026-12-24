#include "buspackage.h"

#include <cjson/cJSON.h>

BOOL BUSPACKAGE_TEST(BUSPACKAGE *bp)
{
  if(!bp)
  {
    return FALSE;
  }

  if (bp->fixed == 0xDEADBEEF)
  {
    return TRUE;
  }

  return FALSE;
}

BUSPACKAGE *BUSPACKAGE_CREATE()
{
  BUSPACKAGE *v = malloc(sizeof(BUSPACKAGE));
  memset(v, 0, sizeof(BUSPACKAGE));
  v->version = 1;
  return v;
}

void BUSPACKAGE_DESTROY(BUSPACKAGE *v)
{
  if(v)
  {
    free(v);
  }
}

void BUSPACKAGE_INIT(BUSPACKAGE *v, uint16_t type, uint32_t serial, const void *payload, uint32_t payloadlen)
{
  if(!v)
  {
    return;
  }

  memset(v, 0, sizeof(BUSPACKAGE));
  v->fixed = BUSPACKAGE_FIXED;
  v->version = BUSPACKAGE_VERSION;
  v->type = type;
  v->serial = serial;

  if(payload && payloadlen > 0)
  {
    if(payloadlen > BUSPACKAGE_MAXPAYLOAD)
    {
      payloadlen = BUSPACKAGE_MAXPAYLOAD;
    }
    memcpy(v->payload, payload, payloadlen);
    v->payloadlen = payloadlen;
  }
}

/* Client-side mirror of Axon's validation, for packages that
   travel server -> client. The payloadlen is checked against
   the frame before anything in the payload may be trusted. */
BOOL BUSPACKAGE_VALIDATE(BUSPACKAGE *bp)
{
  if(!bp)
  {
    return FALSE;
  }

  if(bp->fixed != BUSPACKAGE_FIXED)
  {
    return FALSE;
  }

  /* Accept the current and the previous protocol version. */
  if(bp->version > BUSPACKAGE_VERSION)
  {
    return FALSE;
  }

  if(bp->payloadlen > BUSPACKAGE_MAXPAYLOAD)
  {
    return FALSE;
  }

  switch(bp->type)
  {
    case BUSPACKAGEMT_CHAT:
      /* Speaker header + at least one byte of text, and no
         NUL bytes inside the text. */
      if(bp->payloadlen <= sizeof(BUSPACKAGESPEAKERHEADER))
      {
        return FALSE;
      }
      if(memchr(bp->payload + sizeof(BUSPACKAGESPEAKERHEADER), '\0',
                bp->payloadlen - sizeof(BUSPACKAGESPEAKERHEADER)) != NULL)
      {
        return FALSE;
      }
      break;

    case BUSPACKAGEMT_PCM:
      /* Speaker header + whole 16-bit samples only. */
      if(bp->payloadlen < sizeof(BUSPACKAGESPEAKERHEADER) + 2)
      {
        return FALSE;
      }
      if(((bp->payloadlen - sizeof(BUSPACKAGESPEAKERHEADER)) % 2) != 0)
      {
        return FALSE;
      }
      break;

    case BUSPACKAGEMT_ENDSTREAM:
      /* Empty, or exactly one speaker header. */
      if(bp->payloadlen != 0 && bp->payloadlen != sizeof(BUSPACKAGESPEAKERHEADER))
      {
        return FALSE;
      }
      break;

    case BUSPACKAGEMT_MOVEMENT:
    {
      /* uint32 count + that many movement states. */
      uint32_t count = 0;
      if(bp->payloadlen < 4)
      {
        return FALSE;
      }
      if(((bp->payloadlen - 4) % sizeof(BUSPACKAGEMOVESTATE)) != 0)
      {
        return FALSE;
      }
      memcpy(&count, bp->payload, 4);
      if(count != (bp->payloadlen - 4) / sizeof(BUSPACKAGEMOVESTATE))
      {
        return FALSE;
      }
      break;
    }

    case BUSPACKAGEMT_WELCOME:
    case BUSPACKAGEMT_ERROR:
    case BUSPACKAGEMT_PRESENCE:
    case BUSPACKAGEMT_SPEAKING:
    case BUSPACKAGEMT_STATE:
      /* JSON control payload: a bounded object, no NUL bytes. */
      if(bp->payloadlen < 2 || bp->payload[0] != '{')
      {
        return FALSE;
      }
      if(memchr(bp->payload, '\0', bp->payloadlen) != NULL)
      {
        return FALSE;
      }
      break;

    case BUSPACKAGEMT_PONG:
      if(bp->payloadlen != 0)
      {
        return FALSE;
      }
      break;

    default:
      /* HELLO, BYE, PING and RECORDING travel client ->
         server; a server never sends them. */
      return FALSE;
  }

  return TRUE;
}

BOOL BUSPACKAGE_SPEAKER(BUSPACKAGE *bp, uint32_t *participant, uint32_t *sequence, const uint8_t **data, uint32_t *datalen)
{
  BUSPACKAGESPEAKERHEADER header;

  if(!bp || bp->payloadlen < sizeof(BUSPACKAGESPEAKERHEADER))
  {
    return FALSE;
  }

  memcpy(&header, bp->payload, sizeof(header));
  if(participant)
  {
    *participant = header.participant;
  }
  if(sequence)
  {
    *sequence = header.sequence;
  }
  if(data)
  {
    *data = bp->payload + sizeof(BUSPACKAGESPEAKERHEADER);
  }
  if(datalen)
  {
    *datalen = bp->payloadlen - sizeof(BUSPACKAGESPEAKERHEADER);
  }
  return TRUE;
}

BOOL BUSPACKAGE_BUILDPCM(BUSPACKAGE *bp, const int16_t *pcm, int samples)
{
  if(!bp || !pcm || samples <= 0 || samples > BUSPACKAGE_MAXPAYLOAD / 2)
  {
    return FALSE;
  }
  BUSPACKAGE_INIT(bp, BUSPACKAGEMT_PCM, 0, pcm, (uint32_t)(samples * 2));
  return TRUE;
}

int BUSPACKAGE_MOVEMENTCOUNT(BUSPACKAGE *bp)
{
  uint32_t count = 0;

  if(!bp || bp->type != BUSPACKAGEMT_MOVEMENT || bp->payloadlen < 4)
  {
    return 0;
  }

  memcpy(&count, bp->payload, 4);
  if(count > (bp->payloadlen - 4) / sizeof(BUSPACKAGEMOVESTATE))
  {
    count = (bp->payloadlen - 4) / sizeof(BUSPACKAGEMOVESTATE);
  }
  return (int)count;
}

BOOL BUSPACKAGE_MOVEMENTSTATE(BUSPACKAGE *bp, int index, BUSPACKAGEMOVESTATE *out)
{
  if(!out || index < 0 || index >= BUSPACKAGE_MOVEMENTCOUNT(bp))
  {
    return FALSE;
  }

  memcpy(out, bp->payload + 4 + (size_t)index * sizeof(BUSPACKAGEMOVESTATE), sizeof(BUSPACKAGEMOVESTATE));
  return TRUE;
}

/* Parses the payload of a control package as a JSON object.
   The payload is not NUL-terminated on the wire, so it is
   copied into a bounded, terminated buffer first. */
static cJSON *BUSPACKAGE_PARSEJSON(BUSPACKAGE *bp)
{
  char text[BUSPACKAGE_MAXPAYLOAD + 1];

  if(!bp || bp->payloadlen == 0 || bp->payloadlen > BUSPACKAGE_MAXPAYLOAD)
  {
    return NULL;
  }

  memcpy(text, bp->payload, bp->payloadlen);
  text[bp->payloadlen] = '\0';
  return cJSON_Parse(text);
}

static void BUSPACKAGE_COPYSTRING(cJSON *json, const char *name, char *out, int outsize)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);

  if(!out || outsize <= 0)
  {
    return;
  }

  out[0] = '\0';
  if(item && cJSON_IsString(item) && item->valuestring)
  {
    strncpy(out, item->valuestring, (size_t)outsize - 1);
    out[outsize - 1] = '\0';
  }
}

static double BUSPACKAGE_NUMBER(cJSON *json, const char *name, double fallback)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);

  if(item && cJSON_IsNumber(item))
  {
    return item->valuedouble;
  }
  return fallback;
}

static BOOL BUSPACKAGE_BOOLEAN(cJSON *json, const char *name)
{
  cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);

  return (item && cJSON_IsBool(item) && cJSON_IsTrue(item)) ? TRUE : FALSE;
}

BOOL BUSPACKAGE_CONTROLWELCOME(BUSPACKAGE *bp, BUSPACKAGECONTROLWELCOME *out)
{
  cJSON *json;
  cJSON *spawn;

  if(!out || !bp || bp->type != BUSPACKAGEMT_WELCOME)
  {
    return FALSE;
  }

  json = BUSPACKAGE_PARSEJSON(bp);
  if(!json)
  {
    return FALSE;
  }

  memset(out, 0, sizeof(BUSPACKAGECONTROLWELCOME));
  out->participant = (uint32_t)BUSPACKAGE_NUMBER(json, "participant", 0);
  out->id = (long long)BUSPACKAGE_NUMBER(json, "id", 0);
  BUSPACKAGE_COPYSTRING(json, "type", out->type, (int)sizeof(out->type));
  BUSPACKAGE_COPYSTRING(json, "name", out->name, (int)sizeof(out->name));
  out->worldid = (long long)BUSPACKAGE_NUMBER(json, "worldid", 0);
  out->mapversion = (int)BUSPACKAGE_NUMBER(json, "mapversion", 0);
  out->canspeak = BUSPACKAGE_BOOLEAN(json, "canspeak");
  out->canmove = BUSPACKAGE_BOOLEAN(json, "canmove");
  out->tickrate = (int)BUSPACKAGE_NUMBER(json, "tickrate", 0);

  spawn = cJSON_GetObjectItemCaseSensitive(json, "spawn");
  if(spawn)
  {
    out->spawnx = (float)BUSPACKAGE_NUMBER(spawn, "x", 0);
    out->spawny = (float)BUSPACKAGE_NUMBER(spawn, "y", 0);
    out->spawnz = (float)BUSPACKAGE_NUMBER(spawn, "z", 0);
    out->spawnheading = (float)BUSPACKAGE_NUMBER(spawn, "heading", 0);
  }

  cJSON_Delete(json);
  return TRUE;
}

BOOL BUSPACKAGE_CONTROLERROR(BUSPACKAGE *bp, BUSPACKAGECONTROLERROR *out)
{
  cJSON *json;

  if(!out || !bp || bp->type != BUSPACKAGEMT_ERROR)
  {
    return FALSE;
  }

  json = BUSPACKAGE_PARSEJSON(bp);
  if(!json)
  {
    return FALSE;
  }

  memset(out, 0, sizeof(BUSPACKAGECONTROLERROR));
  out->code = (int)BUSPACKAGE_NUMBER(json, "code", 0);
  BUSPACKAGE_COPYSTRING(json, "message", out->message, (int)sizeof(out->message));

  cJSON_Delete(json);
  return TRUE;
}

BOOL BUSPACKAGE_CONTROLPRESENCE(BUSPACKAGE *bp, BUSPACKAGECONTROLPRESENCE *out)
{
  cJSON *json;

  if(!out || !bp || bp->type != BUSPACKAGEMT_PRESENCE)
  {
    return FALSE;
  }

  json = BUSPACKAGE_PARSEJSON(bp);
  if(!json)
  {
    return FALSE;
  }

  memset(out, 0, sizeof(BUSPACKAGECONTROLPRESENCE));
  out->participant = (uint32_t)BUSPACKAGE_NUMBER(json, "participant", 0);
  BUSPACKAGE_COPYSTRING(json, "type", out->type, (int)sizeof(out->type));
  BUSPACKAGE_COPYSTRING(json, "name", out->name, (int)sizeof(out->name));
  out->joined = BUSPACKAGE_BOOLEAN(json, "joined");

  cJSON_Delete(json);
  return TRUE;
}

BOOL BUSPACKAGE_CONTROLSPEAKING(BUSPACKAGE *bp, BUSPACKAGECONTROLSPEAKING *out)
{
  cJSON *json;

  if(!out || !bp || bp->type != BUSPACKAGEMT_SPEAKING)
  {
    return FALSE;
  }

  json = BUSPACKAGE_PARSEJSON(bp);
  if(!json)
  {
    return FALSE;
  }

  memset(out, 0, sizeof(BUSPACKAGECONTROLSPEAKING));
  out->participant = (uint32_t)BUSPACKAGE_NUMBER(json, "participant", 0);
  out->speaking = BUSPACKAGE_BOOLEAN(json, "speaking");

  cJSON_Delete(json);
  return TRUE;
}
