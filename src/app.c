#include "app.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "raylib.h"
#include "raymath.h"
#include "log.h"

/* The websocket receive callback carries no user pointer
   (the websocketclient shape Aura and Brains already use),
   so the one running app is kept here for the callback. */
static APP *appcurrent = NULL;

static APPPEER *APP_FINDPEER(APP *v, uint32_t participant)
{
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    if(v->peers[i].used && v->peers[i].participant == participant)
    {
      return &v->peers[i];
    }
  }
  return NULL;
}

static APPPEER *APP_GETPEER(APP *v, uint32_t participant)
{
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer)
  {
    return peer;
  }
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    if(!v->peers[i].used)
    {
      memset(&v->peers[i], 0, sizeof(APPPEER));
      v->peers[i].used = TRUE;
      v->peers[i].participant = participant;
      return &v->peers[i];
    }
  }
  return NULL;
}

static void APP_REMOVEPEER(APP *v, uint32_t participant)
{
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer)
  {
    peer->used = FALSE;
  }
}

static void APP_ADDCHATLINE(APP *v, const char *name, const char *text)
{
  if(v->chatlinecount >= APP_MAXCHATLINES)
  {
    for(int i = 1; i < APP_MAXCHATLINES; i++)
    {
      char line[APP_CHATLINELENGTH];
      snprintf(line, sizeof(line), "%s", v->chatlines[i]);
      snprintf(v->chatlines[i - 1], APP_CHATLINELENGTH, "%s", line);
    }
    v->chatlinecount = APP_MAXCHATLINES - 1;
  }
  snprintf(v->chatlines[v->chatlinecount], APP_CHATLINELENGTH, "%s: %s", name, text);
  v->chatlinecount++;
}

static const char *APP_PEERNAME(APP *v, uint32_t participant, char *fallback, int fallbacksize)
{
  if(participant == v->participant && v->name[0])
  {
    return v->name;
  }
  APPPEER *peer = APP_FINDPEER(v, participant);
  if(peer && peer->name[0])
  {
    return peer->name;
  }
  snprintf(fallback, fallbacksize, "deelnemer %u", participant);
  return fallback;
}

/* Step 1.1 diagnostics: count every received package by
   group, so the debug line can show what Axon actually
   sends while the player walks. PCM is counted here even
   though the dispatch below ignores it until step 2. */
static void APP_COUNTPACKAGE(APP *v, uint16_t type)
{
  switch(type)
  {
    case BUSPACKAGEMT_MOVEMENT:
      v->countmovement++;
      break;
    case BUSPACKAGEMT_CHAT:
      v->countchat++;
      break;
    case BUSPACKAGEMT_PCM:
      v->countpcm++;
      break;
    case BUSPACKAGEMT_WELCOME:
    case BUSPACKAGEMT_ERROR:
    case BUSPACKAGEMT_PRESENCE:
    case BUSPACKAGEMT_SPEAKING:
    case BUSPACKAGEMT_STATE:
    case BUSPACKAGEMT_PING:
    case BUSPACKAGEMT_PONG:
    case BUSPACKAGEMT_RECORDING:
      v->countcontrol++;
      break;
    default:
      v->countother++;
      break;
  }
}

/* One received Axon package, dispatched on its type. The
   websocketclient has already run BUSPACKAGE_VALIDATE over
   it, so the payload shapes may be trusted here. */
static void APP_ONRECEIVE(struct lws *wsi, BUSPACKAGE *bp)
{
  APP *v = appcurrent;
  (void)wsi;
  if(!v || !bp)
  {
    return;
  }

  APP_COUNTPACKAGE(v, bp->type);

  switch(bp->type)
  {
    case BUSPACKAGEMT_WELCOME:
    {
      BUSPACKAGECONTROLWELCOME welcome;
      if(BUSPACKAGE_CONTROLWELCOME(bp, &welcome))
      {
        v->welcomed = TRUE;
        v->participant = welcome.participant;
        v->id = welcome.id;
        snprintf(v->name, sizeof(v->name), "%s", welcome.name);
        v->worldid = welcome.worldid;
        v->canspeak = welcome.canspeak;
        v->canmove = welcome.canmove;
        v->tickrate = welcome.tickrate > 0 ? welcome.tickrate : 10;
        v->px = welcome.spawnx;
        v->py = welcome.spawny;
        v->pz = welcome.spawnz;
        v->heading = welcome.spawnheading;
        v->pitch = 0;
        snprintf(v->status, sizeof(v->status), "Welkom in wereld %lld, %s.", welcome.worldid, welcome.name);
        E("welcome: participant %u in world %lld (speak %d, move %d, tick %d)",
          welcome.participant, welcome.worldid, welcome.canspeak, welcome.canmove, v->tickrate);
        /* The landed world decides the map, not the config:
           the prefetch used config->worldid, so a WELCOME
           for another world means the scene shows the wrong
           world's blocks. Only flag it here - the blocking
           mapget runs in APP_RUN's frame loop, never inside
           this receive callback. */
        if(welcome.worldid > 0 && welcome.worldid != v->mapworldid)
        {
          v->maprefetchpending = TRUE;
        }
      }
      break;
    }

    case BUSPACKAGEMT_ERROR:
    {
      BUSPACKAGECONTROLERROR error;
      if(BUSPACKAGE_CONTROLERROR(bp, &error))
      {
        snprintf(v->status, sizeof(v->status), "Axon weigerde: %.220s (code %d)", error.message, error.code);
        E("axon error %d: %s", error.code, error.message);
      }
      break;
    }

    case BUSPACKAGEMT_PRESENCE:
    {
      BUSPACKAGECONTROLPRESENCE presence;
      if(BUSPACKAGE_CONTROLPRESENCE(bp, &presence))
      {
        if(presence.joined)
        {
          APPPEER *peer = APP_GETPEER(v, presence.participant);
          if(peer)
          {
            snprintf(peer->name, sizeof(peer->name), "%s", presence.name);
            snprintf(peer->type, sizeof(peer->type), "%s", presence.type);
          }
        }
        else
        {
          APP_REMOVEPEER(v, presence.participant);
        }
      }
      break;
    }

    case BUSPACKAGEMT_SPEAKING:
    {
      BUSPACKAGECONTROLSPEAKING speaking;
      if(BUSPACKAGE_CONTROLSPEAKING(bp, &speaking))
      {
        APPPEER *peer = APP_GETPEER(v, speaking.participant);
        if(peer)
        {
          peer->speaking = speaking.speaking;
        }
      }
      break;
    }

    case BUSPACKAGEMT_MOVEMENT:
    {
      int count = BUSPACKAGE_MOVEMENTCOUNT(bp);
      for(int i = 0; i < count; i++)
      {
        BUSPACKAGEMOVESTATE state;
        if(!BUSPACKAGE_MOVEMENTSTATE(bp, i, &state))
        {
          continue;
        }
        if(state.participant == v->participant)
        {
          continue;
        }
        APPPEER *peer = APP_GETPEER(v, state.participant);
        if(peer)
        {
          peer->px = state.px;
          peer->py = state.py;
          peer->pz = state.pz;
          peer->heading = state.heading;
          peer->state = state.state;
        }
      }
      break;
    }

    case BUSPACKAGEMT_CHAT:
    {
      uint32_t participant = 0;
      const uint8_t *data = NULL;
      uint32_t datalen = 0;
      if(BUSPACKAGE_SPEAKER(bp, &participant, NULL, &data, &datalen))
      {
        char text[384];
        char fallback[64];
        uint32_t copy = datalen < sizeof(text) - 1 ? datalen : (uint32_t)sizeof(text) - 1;
        memcpy(text, data, copy);
        text[copy] = '\0';
        APP_ADDCHATLINE(v, APP_PEERNAME(v, participant, fallback, (int)sizeof(fallback)), text);
      }
      break;
    }

    case BUSPACKAGEMT_PCM:
    {
      /* Axon has already applied this listener's distance
         and room gain to the samples (its APP_SENDPCM), so
         playback takes them exactly as delivered; the
         audio module's per-speaker jitter buffer does the
         rest. */
      uint32_t participant = 0;
      uint32_t sequence = 0;
      const uint8_t *data = NULL;
      uint32_t datalen = 0;
      if(v->audio && BUSPACKAGE_SPEAKER(bp, &participant, &sequence, &data, &datalen))
      {
        int16_t samples[BUSPACKAGE_MAXPAYLOAD / 2];
        memcpy(samples, data, datalen);
        AUDIO_PUSHPCM(v->audio, participant, sequence, samples, (int)(datalen / 2));
      }
      break;
    }

    case BUSPACKAGEMT_ENDSTREAM:
    {
      uint32_t participant = 0;
      if(v->audio && BUSPACKAGE_SPEAKER(bp, &participant, NULL, NULL, NULL))
      {
        AUDIO_ENDSTREAM(v->audio, participant);
      }
      else if(v->audio)
      {
        AUDIO_CLEARPLAYBACK(v->audio);
      }
      break;
    }

    default:
      /* PONG needs no answer. Nothing else is expected
         from Axon. */
      break;
  }
}

/* Splits config->axonurl (ws://host[:port][/path] or wss://)
   into the fields the websocketclient wants. Returns FALSE
   on a shape it cannot read. */
static BOOL APP_PARSEURL(APP *v, int *port, int *usessl)
{
  const char *url = v->config->axonurl;
  const char *rest = NULL;
  *usessl = 0;
  *port = 80;
  if(strncmp(url, "ws://", 5) == 0)
  {
    rest = url + 5;
  }
  else if(strncmp(url, "wss://", 6) == 0)
  {
    rest = url + 6;
    *usessl = 1;
    *port = 443;
  }
  else
  {
    return FALSE;
  }

  const char *slash = strchr(rest, '/');
  const char *colon = strchr(rest, ':');
  size_t hostlen;
  if(colon && (!slash || colon < slash))
  {
    hostlen = (size_t)(colon - rest);
    *port = atoi(colon + 1);
  }
  else if(slash)
  {
    hostlen = (size_t)(slash - rest);
  }
  else
  {
    hostlen = strlen(rest);
  }
  if(hostlen == 0 || hostlen >= sizeof(v->axonhost))
  {
    return FALSE;
  }
  memcpy(v->axonhost, rest, hostlen);
  v->axonhost[hostlen] = '\0';
  snprintf(v->axonpath, sizeof(v->axonpath), "%s", slash ? slash : "/");
  return TRUE;
}

/* Sends what the microphone has captured as PCM packages
   in Axon's chunk shape. While the key is held only whole
   20 ms chunks go out; on release the tail goes too, so
   Axon's STT hears the utterance exactly once, whole. */
static void APP_SENDCAPTURED(APP *v, BOOL wholechunks)
{
  if(!v->audio || !v->client)
  {
    return;
  }
  int16_t samples[BUSPACKAGE_MAXPAYLOAD / 2];
  if(wholechunks)
  {
    while(AUDIO_CAPTUREAVAILABLE(v->audio) >= AUDIO_CAPTURECHUNK)
    {
      int count = AUDIO_READCAPTURE(v->audio, samples, AUDIO_CAPTURECHUNK);
      if(count <= 0 || WEBSOCKETCLIENT_SENDPCM(v->client, samples, count) < 0)
      {
        break;
      }
    }
  }
  else
  {
    int count = 0;
    while((count = AUDIO_READCAPTURE(v->audio, samples, BUSPACKAGE_MAXPAYLOAD / 2)) > 0)
    {
      if(WEBSOCKETCLIENT_SENDPCM(v->client, samples, count) < 0)
      {
        break;
      }
    }
  }
}

static void APP_STARTTALK(APP *v)
{
  if(!v->welcomed || !v->canspeak || !v->client || !v->audiostarted || v->talking)
  {
    return;
  }
  AUDIO_SETTALKING(v->audio, TRUE);
  v->talking = TRUE;
}

static void APP_STOPTALK(APP *v, BOOL sendend)
{
  if(!v->talking)
  {
    return;
  }
  AUDIO_SETTALKING(v->audio, FALSE);
  if(sendend && v->client)
  {
    APP_SENDCAPTURED(v, FALSE);
    WEBSOCKETCLIENT_SENDEND(v->client);
  }
  v->talking = FALSE;
}

/* ---- Step 5: built-in textures, materials, models -----
   A map names a texture and a material; what those names
   mean lives here, in the client, never in map data. The
   textures are generated procedurally below (deterministic
   patterns, the same on every machine, no image files and
   no downloads), and the materials' shaders are the small
   GLSL strings in this file, compiled in - no shader code
   ever arrives from a map. Every block gets its own raylib
   Model, built once when its map lands, so boxes, spheres
   and meshes all draw through the same transform path:
   rotation around the block's centre, then the position
   plus the offset its script drives. */

static const char *APP_GLSLVERT =
  "#version 330\n"
  "in vec3 vertexPosition;\n"
  "in vec2 vertexTexCoord;\n"
  "in vec3 vertexNormal;\n"
  "in vec4 vertexColor;\n"
  "uniform mat4 mvp;\n"
  "uniform mat4 matModel;\n"
  "out vec2 fragTexCoord;\n"
  "out vec4 fragColor;\n"
  "out vec3 fragNormal;\n"
  "out vec3 fragPosition;\n"
  "void main()\n"
  "{\n"
  "    fragTexCoord = vertexTexCoord;\n"
  "    fragColor = vertexColor;\n"
  "    fragPosition = vec3(matModel * vec4(vertexPosition, 1.0));\n"
  "    fragNormal = normalize(mat3(matModel) * vertexNormal);\n"
  "    gl_Position = mvp * vec4(vertexPosition, 1.0);\n"
  "}\n";

/* metal: one fixed directional light, a diffuse term and
   a Blinn-Phong specular highlight. cameraPosition is set
   per frame from the world camera (APP_DRAWMAP). */
static const char *APP_GLSLMETAL =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "in vec3 fragNormal;\n"
  "in vec3 fragPosition;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform vec4 colDiffuse;\n"
  "uniform vec3 cameraPosition;\n"
  "void main()\n"
  "{\n"
  "    vec3 normal = normalize(fragNormal);\n"
  "    vec3 lightdir = normalize(vec3(0.45, 0.8, 0.4));\n"
  "    vec3 viewdir = normalize(cameraPosition - fragPosition);\n"
  "    float diffuse = 0.3 + 0.7 * max(dot(normal, lightdir), 0.0);\n"
  "    vec3 halfway = normalize(lightdir + viewdir);\n"
  "    float specular = pow(max(dot(normal, halfway), 0.0), 48.0) * 0.85;\n"
  "    vec4 base = texture(texture0, fragTexCoord) * colDiffuse * fragColor;\n"
  "    finalColor = vec4(base.rgb * diffuse + specular, base.a);\n"
  "}\n";

/* emissive: unlit and brighter than the plain look - the
   block glows with its own colour. */
static const char *APP_GLSLEMISSIVE =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform vec4 colDiffuse;\n"
  "void main()\n"
  "{\n"
  "    vec4 base = texture(texture0, fragTexCoord) * colDiffuse * fragColor;\n"
  "    finalColor = vec4(base.rgb * 1.35, base.a);\n"
  "}\n";

/* water: the texture coordinates drift and wobble with
   the `time` uniform (set per frame in APP_DRAWMAP), and
   a soft glint walks over the surface. */
static const char *APP_GLSLWATER =
  "#version 330\n"
  "in vec2 fragTexCoord;\n"
  "in vec4 fragColor;\n"
  "in vec3 fragPosition;\n"
  "out vec4 finalColor;\n"
  "uniform sampler2D texture0;\n"
  "uniform vec4 colDiffuse;\n"
  "uniform float time;\n"
  "void main()\n"
  "{\n"
  "    vec2 uv = fragTexCoord;\n"
  "    uv.x += sin(uv.y * 24.0 + time * 1.4) * 0.02;\n"
  "    uv.y += cos(uv.x * 20.0 + time * 1.1) * 0.02 + time * 0.02;\n"
  "    vec4 base = texture(texture0, uv) * colDiffuse * fragColor;\n"
  "    float glint = 0.07 * sin((fragPosition.x + fragPosition.z) * 6.0 + time * 2.2);\n"
  "    finalColor = vec4(base.rgb + glint, base.a);\n"
  "}\n";

/* A tiny deterministic generator for the texture
   patterns: the same seed gives the same texture on every
   machine, so a named texture looks alike everywhere. */
static unsigned int APP_GFXRAND(unsigned int *state)
{
  *state = *state * 1664525u + 1013904223u;
  return (*state >> 16) & 0x7fffu;
}

static Image APP_MAKETEXTURE(int texture)
{
  const int size = 256;
  unsigned int seed = 4241u + (unsigned int)texture * 7919u;
  Image image;
  switch(texture)
  {
    case WORLDMAPTEXTURE_BRICK:
    {
      /* mortar first, then offset rows of shaded bricks */
      image = GenImageColor(size, size, (Color){172, 164, 152, 255});
      for(int row = 0; row < 8; row++)
      {
        int offset = (row % 2) * 32;
        for(int col = -1; col < 5; col++)
        {
          unsigned char r = (unsigned char)(146 + APP_GFXRAND(&seed) % 38);
          unsigned char g = (unsigned char)(60 + APP_GFXRAND(&seed) % 20);
          unsigned char b = (unsigned char)(46 + APP_GFXRAND(&seed) % 14);
          ImageDrawRectangle(&image, col * 64 + offset + 3, row * 32 + 3, 58, 26,
                             (Color){r, g, b, 255});
        }
      }
      break;
    }
    case WORLDMAPTEXTURE_WOOD:
    {
      image = GenImageColor(size, size, (Color){150, 106, 66, 255});
      for(int i = 0; i < 900; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % 200);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int length = 12 + (int)(APP_GFXRAND(&seed) % 44);
        Color grain = (APP_GFXRAND(&seed) % 2)
          ? (Color){128, 86, 50, 255} : (Color){168, 124, 82, 255};
        ImageDrawLineV(&image, (Vector2){(float)x, (float)y},
                      (Vector2){(float)(x + length), (float)y}, grain);
      }
      for(int plank = 0; plank <= size; plank += 64)
      {
        ImageDrawRectangle(&image, 0, plank, size, 3, (Color){96, 64, 36, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_STONE:
    {
      image = GenImageColor(size, size, (Color){118, 118, 114, 255});
      for(int row = 0; row < 4; row++)
      {
        for(int col = 0; col < 4; col++)
        {
          unsigned char shade = (unsigned char)(112 + APP_GFXRAND(&seed) % 36);
          ImageDrawRectangle(&image, col * 64 + 2, row * 64 + 2, 60, 60,
                             (Color){shade, shade, (unsigned char)(shade - 4), 255});
        }
      }
      for(int i = 0; i < 1500; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        unsigned char shade = (unsigned char)(88 + APP_GFXRAND(&seed) % 70);
        ImageDrawPixel(&image, x, y, (Color){shade, shade, shade, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_ASPHALT:
    {
      image = GenImageColor(size, size, (Color){54, 54, 58, 255});
      for(int i = 0; i < 4000; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 2));
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 2));
        unsigned char shade = (unsigned char)(84 + APP_GFXRAND(&seed) % 92);
        ImageDrawRectangle(&image, x, y, 2, 2, (Color){shade, shade, shade, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_GRASS:
    {
      image = GenImageColor(size, size, (Color){84, 138, 60, 255});
      for(int i = 0; i < 3000; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        Color blade = (APP_GFXRAND(&seed) % 2)
          ? (Color){64, 112, 44, 255} : (Color){106, 164, 76, 255};
        ImageDrawPixel(&image, x, y, blade);
      }
      for(int i = 0; i < 500; i++)
      {
        int x = (int)(APP_GFXRAND(&seed) % (unsigned)size);
        int y = (int)(APP_GFXRAND(&seed) % (unsigned)(size - 4));
        ImageDrawLineV(&image, (Vector2){(float)x, (float)y},
                      (Vector2){(float)x, (float)(y + 3)}, (Color){116, 176, 84, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_GLASS:
    {
      image = GenImageColor(size, size, (Color){168, 204, 222, 255});
      for(int k = -4; k < 9; k++)
      {
        ImageDrawLineV(&image, (Vector2){(float)(k * 48), (float)size},
                      (Vector2){(float)(k * 48 + 128), 0.0f}, (Color){226, 242, 248, 255});
        ImageDrawLineV(&image, (Vector2){(float)(k * 48 + 16), (float)size},
                      (Vector2){(float)(k * 48 + 144), 0.0f}, (Color){196, 226, 238, 255});
      }
      break;
    }
    case WORLDMAPTEXTURE_METAL:
    {
      image = GenImageColor(size, size, (Color){148, 152, 158, 255});
      for(int x = 0; x < size; x++)
      {
        unsigned char shade = (unsigned char)(136 + APP_GFXRAND(&seed) % 30);
        ImageDrawLineV(&image, (Vector2){(float)x, 0.0f},
                      (Vector2){(float)x, (float)size}, (Color){shade, shade, (unsigned char)(shade + 6), 255});
      }
      ImageDrawRectangle(&image, 0, 85, size, 3, (Color){104, 108, 114, 255});
      ImageDrawRectangle(&image, 0, 170, size, 3, (Color){104, 108, 114, 255});
      break;
    }
    default:
      image = GenImageColor(size, size, WHITE);
      break;
  }
  return image;
}

/* Builds the built-in textures and shaders once. Needs a
   window (GL context), so it runs lazily from the first
   model build inside APP_RUN. */
static void APP_GFXENSURE(APP *v)
{
  if(v->gfxready)
  {
    return;
  }
  for(int i = 1; i < WORLDMAPTEXTURE_COUNT; i++)
  {
    Image image = APP_MAKETEXTURE(i);
    v->gfxtextures[i] = LoadTextureFromImage(image);
    UnloadImage(image);
  }
  v->gfxmetal = LoadShaderFromMemory(APP_GLSLVERT, APP_GLSLMETAL);
  v->gfxemissive = LoadShaderFromMemory(APP_GLSLVERT, APP_GLSLEMISSIVE);
  v->gfxwater = LoadShaderFromMemory(APP_GLSLVERT, APP_GLSLWATER);
  v->gfxwatertime = GetShaderLocation(v->gfxwater, "time");
  v->gfxmetalcamera = GetShaderLocation(v->gfxmetal, "cameraPosition");
  v->gfxready = TRUE;
  E("step 5: ingebouwde textures en shaders klaar");
}

static void APP_GFXFREE(APP *v)
{
  if(!v->gfxready)
  {
    return;
  }
  for(int i = 1; i < WORLDMAPTEXTURE_COUNT; i++)
  {
    UnloadTexture(v->gfxtextures[i]);
    v->gfxtextures[i] = (Texture2D){0};
  }
  UnloadShader(v->gfxmetal);
  UnloadShader(v->gfxemissive);
  UnloadShader(v->gfxwater);
  v->gfxready = FALSE;
}

static void APP_FREEMODELS(APP *v)
{
  if(v->blockmodels)
  {
    for(int i = 0; i < v->blockmodelcount; i++)
    {
      if(v->blockmodelused && v->blockmodelused[i])
      {
        UnloadModel(v->blockmodels[i]);
      }
    }
    free(v->blockmodels);
    v->blockmodels = NULL;
  }
  free(v->blockmodelused);
  v->blockmodelused = NULL;
  v->blockmodelcount = 0;
}

/* Builds one raylib Model per block of the current map.
   The mesh arrays are COPIED into the model: the map keeps
   its own (worldmap frees them), the model frees its
   copies in UnloadModel, and neither side frees the
   other's. */
static void APP_BUILDMODELS(APP *v)
{
  APP_FREEMODELS(v);
  if(!v->map || v->map->count == 0)
  {
    return;
  }
  APP_GFXENSURE(v);
  v->blockmodels = (Model *)calloc((size_t)v->map->count, sizeof(Model));
  v->blockmodelused = (BOOL *)calloc((size_t)v->map->count, sizeof(BOOL));
  if(!v->blockmodels || !v->blockmodelused)
  {
    APP_FREEMODELS(v);
    return;
  }
  v->blockmodelcount = v->map->count;

  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used)
    {
      continue;
    }
    Mesh mesh = {0};
    BOOL built = FALSE;
    if(block->type == WORLDMAPTYPE_BOX)
    {
      mesh = GenMeshCube(block->sx, block->sy, block->sz);
      built = TRUE;
    }
    else if(block->type == WORLDMAPTYPE_SPHERE)
    {
      mesh = GenMeshSphere(block->sx, 16, 16);
      built = TRUE;
    }
    else if(block->type == WORLDMAPTYPE_MESH)
    {
      mesh.vertexCount = block->vertexcount;
      mesh.triangleCount = block->indexcount / 3;
      mesh.vertices = (float *)malloc((size_t)block->vertexcount * 3 * sizeof(float));
      mesh.texcoords = (float *)malloc((size_t)block->vertexcount * 2 * sizeof(float));
      mesh.normals = (float *)malloc((size_t)block->vertexcount * 3 * sizeof(float));
      mesh.indices = (unsigned short *)malloc((size_t)block->indexcount * sizeof(unsigned short));
      /* raylib's shaders multiply the vertex colour into
         every fragment; a hand-built mesh that leaves
         colors NULL reads that attribute as black and
         renders pitch black, whatever its texture and
         diffuse say (step 5.3, Dirk's black Flatiron).
         GenMeshCube/GenMeshSphere fill white colours
         themselves - a copied mesh must do it by hand.
         White, so the block's colour stays the only
         tint; UnloadModel frees it with the rest. */
      mesh.colors = COMMONS_MESHCOLOURS(block->vertexcount);
      if(mesh.vertices && mesh.texcoords && mesh.normals && mesh.colors && mesh.indices)
      {
        memcpy(mesh.vertices, block->vertices, (size_t)block->vertexcount * 3 * sizeof(float));
        memcpy(mesh.texcoords, block->uvs, (size_t)block->vertexcount * 2 * sizeof(float));
        memcpy(mesh.normals, block->normals, (size_t)block->vertexcount * 3 * sizeof(float));
        memcpy(mesh.indices, block->indices, (size_t)block->indexcount * sizeof(unsigned short));
        built = TRUE;
      }
      else
      {
        free(mesh.vertices);
        free(mesh.texcoords);
        free(mesh.normals);
        free(mesh.colors);
        free(mesh.indices);
        E("step 5: geen geheugen voor mesh '%s'", block->id);
      }
    }
    if(!built)
    {
      continue;
    }
    Model model = LoadModelFromMesh(mesh);
    if(block->texture != WORLDMAPTEXTURE_NONE)
    {
      SetMaterialTexture(&model.materials[0], MATERIAL_MAP_DIFFUSE, v->gfxtextures[block->texture]);
    }
    if(block->material == WORLDMAPMATERIAL_METAL)
    {
      model.materials[0].shader = v->gfxmetal;
    }
    else if(block->material == WORLDMAPMATERIAL_EMISSIVE)
    {
      model.materials[0].shader = v->gfxemissive;
    }
    else if(block->material == WORLDMAPMATERIAL_WATER)
    {
      model.materials[0].shader = v->gfxwater;
    }
    v->blockmodels[i] = model;
    v->blockmodelused[i] = TRUE;
  }
}

/* Step 3: fetch one world's map from the API and build
   the scene's data from it. World entry prefetches the
   configured world before the Axon connection; when the
   WELCOME then lands the player in another world, APP_RUN
   calls this again for that world. Runs on the API
   client's session when there is one (after login) or on
   the Api-Token alone (the config fallback - the API lets
   the token's maintainer read his own worlds' maps). Any
   failure leaves v->map NULL, and the world scene draws
   step 1's built-in house instead; mapstatus carries the
   outcome - and the world actually fetched - to the debug
   line. mapworldid records the attempt either way, so a
   failed refetch is not retried every frame. */
static void APP_FETCHMAP(APP *v, long long worldid)
{
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  v->mapfromapi = FALSE;
  v->mapworldid = worldid;

  if(!v->api)
  {
    v->api = APICLIENT_CREATE(v->config->apibaseurl, v->config->apikey);
  }
  char *mapjson = NULL;
  if(v->api && APICLIENT_MAPGET(v->api, worldid, &mapjson))
  {
    v->map = WORLDMAP_PARSE(mapjson);
    free(mapjson);
    mapjson = NULL;
    if(v->map)
    {
      v->mapfromapi = TRUE;
      v->scripts = SMARTSCRIPTS_CREATE(v->map);
      APP_BUILDMODELS(v);
      snprintf(v->mapstatus, sizeof(v->mapstatus),
               "kaart: API - %d blokken (wereld %lld, versie %lld)",
               v->map->count, worldid, v->api->mapversion);
      E("map: wereld %lld versie %lld geladen, %d blokken",
        worldid, v->api->mapversion, v->map->count);
      return;
    }
    E("map: wereld %lld gaf een kaart die niet te lezen was - ingebouwde kaart", worldid);
  }
  else if(v->api)
  {
    E("mapget wereld %lld: code %d (%s) - ingebouwde kaart",
      worldid, v->api->code, v->api->message);
  }
  snprintf(v->mapstatus, sizeof(v->mapstatus),
           "kaart: ingebouwd (API gaf geen kaart voor wereld %lld)", worldid);
}

static void APP_ENTERWORLD(APP *v)
{
  if(!v->config->apikey[0] || !v->hellouserid[0])
  {
    snprintf(v->status, sizeof(v->status),
             "Er zijn geen inloggegevens voor de hello - log eerst in, of zet apikey en userid in subworlds.conf.");
    return;
  }

  /* Prefetch the configured world (the fast path when the
     account lands there too); a WELCOME for another world
     flags a refetch for the landed world in APP_RUN. */
  v->maprefetchpending = FALSE;
  v->mapworldid = 0;
  APP_FETCHMAP(v, v->config->worldid);

  int port = 80;
  int usessl = 0;
  if(!APP_PARSEURL(v, &port, &usessl))
  {
    snprintf(v->status, sizeof(v->status), "axonurl '%.180s' kan ik niet lezen (ws:// of wss:// verwacht).", v->config->axonurl);
    return;
  }

  WEBSOCKETCLIENTCONFIG wsconfig;
  memset(&wsconfig, 0, sizeof(wsconfig));
  wsconfig.host = v->axonhost;
  wsconfig.port = port;
  wsconfig.path = v->axonpath;
  wsconfig.use_ssl = usessl;
  wsconfig.apikey = v->config->apikey;
  wsconfig.userid = v->hellouserid;
  wsconfig.user_data = v;
  wsconfig.onreceivefun = APP_ONRECEIVE;

  v->client = WEBSOCKETCLIENT_CREATE(&wsconfig);
  if(!v->client)
  {
    snprintf(v->status, sizeof(v->status), "Verbinden met Axon mislukt.");
    return;
  }

  /* Voice joins the world with the player. A machine
     without a usable microphone/output keeps the world,
     movement and chat; only talking is missing, and the
     status line in the world says so once we are in. */
  if(!v->audio)
  {
    v->audio = AUDIO_CREATE();
  }
  if(v->audio && !v->audiostarted)
  {
    v->audiostarted = AUDIO_START(v->audio);
  }

  v->welcomed = FALSE;
  v->participant = 0;
  v->name[0] = '\0';
  v->servicelastms = 0;
  v->servicemaxms = 0;
  v->countcontrol = 0;
  v->countmovement = 0;
  v->countchat = 0;
  v->countpcm = 0;
  v->countother = 0;
  v->showncontrol = 0;
  v->shownmovement = 0;
  v->shownchat = 0;
  v->shownpcm = 0;
  v->shownother = 0;
  v->countwindow = 0;
  v->disconnects = 0;
  v->wasconnected = FALSE;
  v->chatlinecount = 0;
  v->chatopen = FALSE;
  v->chatinput[0] = '\0';
  memset(v->peers, 0, sizeof(v->peers));
  snprintf(v->status, sizeof(v->status), "Verbinden met Axon op %.220s...", v->config->axonurl);
  v->scene = APP_SCENEWORLD;
  DisableCursor();
}

static void APP_LEAVEWORLD(APP *v)
{
  APP_STOPTALK(v, TRUE);
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  v->mapfromapi = FALSE;
  v->mapworldid = 0;
  v->maprefetchpending = FALSE;
  snprintf(v->mapstatus, sizeof(v->mapstatus), "kaart: ingebouwd (nog niet opgehaald)");
  if(v->audio)
  {
    AUDIO_CLEARPLAYBACK(v->audio);
  }
  if(v->client)
  {
    /* SENDBYE first in words; DESTROY says bye once more
       while flushing, which Axon tolerates - the socket is
       already on its way down by then. */
    WEBSOCKETCLIENT_SENDBYE(v->client);
    WEBSOCKETCLIENT_DESTROY(v->client);
    v->client = NULL;
  }
  v->welcomed = FALSE;
  v->chatopen = FALSE;
  memset(v->peers, 0, sizeof(v->peers));
  snprintf(v->status, sizeof(v->status), "Terug in de Upworld.");
  v->scene = APP_SCENEUPWORLD;
  EnableCursor();
}

APP *APP_CREATE(CONFIG *config)
{
  APP *v = (APP *)calloc(1, sizeof(APP));
  if(!v)
  {
    return NULL;
  }
  v->config = config;
  v->tickrate = 10;
  /* The step-1 fallback: a config carrying both credentials
     skips the login scene and behaves exactly as before.
     Anything else logs in first (step 2's normal path). */
  if(config->apikey[0] && config->userid[0])
  {
    snprintf(v->hellouserid, sizeof(v->hellouserid), "%s", config->userid);
    v->scene = APP_SCENEUPWORLD;
  }
  else
  {
    v->scene = APP_SCENELOGIN;
    snprintf(v->loginstatus, sizeof(v->loginstatus), "Log in met je gewone gebruikersaccount.");
  }
  snprintf(v->mapstatus, sizeof(v->mapstatus), "kaart: ingebouwd (nog niet opgehaald)");
  appcurrent = v;
  return v;
}

void APP_DESTROY(APP *v)
{
  if(!v)
  {
    return;
  }
  if(v->client)
  {
    WEBSOCKETCLIENT_DESTROY(v->client);
    v->client = NULL;
  }
  if(v->scripts)
  {
    SMARTSCRIPTS_DESTROY(v->scripts);
    v->scripts = NULL;
  }
  APP_FREEMODELS(v);
  APP_GFXFREE(v);
  if(v->map)
  {
    WORLDMAP_DESTROY(v->map);
    v->map = NULL;
  }
  if(v->api)
  {
    APICLIENT_DESTROY(v->api);
    v->api = NULL;
  }
  if(v->audio)
  {
    AUDIO_DESTROY(v->audio);
    v->audio = NULL;
  }
  memset(v->loginpassword, 0, sizeof(v->loginpassword));
  memset(v->hellouserid, 0, sizeof(v->hellouserid));
  if(appcurrent == v)
  {
    appcurrent = NULL;
  }
  free(v);
}

/* ---- the login scene (step 2) ---------------------------- */

/* Runs the login -> useridissue flow. Called from APP_RUN
   after the "Inloggen..." frame has been drawn, because the
   API call blocks while it waits for the answer. The
   password field is wiped whatever the outcome; nothing
   from the form is logged. */
static void APP_PERFORMLOGIN(APP *v)
{
  /* The client is kept on the app (v->api), not destroyed:
     its session is what world entry later mapgets with.
     APP_DESTROY wipes and frees it. */
  if(v->api)
  {
    APICLIENT_DESTROY(v->api);
    v->api = NULL;
  }
  APICLIENT *api = APICLIENT_CREATE(v->config->apibaseurl, v->config->apikey);
  v->api = api;
  if(!api)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus), "Inloggen mislukt: geen geheugen voor de API-client.");
    memset(v->loginpassword, 0, sizeof(v->loginpassword));
    return;
  }

  BOOL ok = APICLIENT_LOGIN(api, v->loginemail, v->loginpassword);
  memset(v->loginpassword, 0, sizeof(v->loginpassword));

  if(ok)
  {
    snprintf(v->hellouserid, sizeof(v->hellouserid), "%s", api->userid);
    snprintf(v->status, sizeof(v->status), "Ingelogd als %.230s.", api->name[0] ? api->name : api->email);
    v->scene = APP_SCENEUPWORLD;
  }
  else if(api->stage == APICLIENT_STAGEUSERIDISSUE && api->code == 1403)
  {
    /* The API source's own rule (token.c): a userid can
       only be issued for a user or clone row, never for a
       maintainer row. Said plainly, in Dutch: */
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Een maintaineraccount kan geen userid krijgen (1403). Log in met je gewone gebruikersaccount.");
  }
  else if(api->stage == APICLIENT_STAGELOGIN && api->code == 1401 && !v->config->apikey[0])
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "De API weigert de login (1401): er staat geen apikey (app-token) in subworlds.conf.");
  }
  else if(api->stage == APICLIENT_STAGELOGIN && api->code == 1401)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Inloggen mislukt: e-mailadres of wachtwoord klopt niet (1401).");
  }
  else if(api->code == -1)
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Kan de API niet bereiken op %.150s - draait hij daar?", v->config->apibaseurl);
  }
  else
  {
    snprintf(v->loginstatus, sizeof(v->loginstatus),
             "Inloggen mislukt: %.170s (code %d).", api->message, api->code);
  }
}

static void APP_UPDATELOGIN(APP *v)
{
  if(v->loginpending)
  {
    return;
  }

  int width = GetScreenWidth();
  int panelx = width / 2 - 260;
  Vector2 mouse = GetMousePosition();
  if(IsMouseButtonPressed(0))
  {
    if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 250 && mouse.y <= 294)
    {
      v->loginfield = 0;
    }
    else if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 330 && mouse.y <= 374)
    {
      v->loginfield = 1;
    }
    else if(mouse.x >= panelx && mouse.x <= panelx + 520 && mouse.y >= 410 && mouse.y <= 456)
    {
      v->loginpending = TRUE;
      snprintf(v->loginstatus, sizeof(v->loginstatus), "Inloggen...");
    }
  }

  char *field = v->loginfield == 0 ? v->loginemail : v->loginpassword;
  size_t fieldsize = v->loginfield == 0 ? sizeof(v->loginemail) : sizeof(v->loginpassword);
  int key = GetCharPressed();
  while(key > 0)
  {
    size_t len = strlen(field);
    if(key >= 32 && key < 127 && len < fieldsize - 1)
    {
      field[len] = (char)key;
      field[len + 1] = '\0';
    }
    key = GetCharPressed();
  }
  if(IsKeyPressed(KEY_BACKSPACE))
  {
    size_t len = strlen(field);
    if(len > 0)
    {
      field[len - 1] = '\0';
    }
  }
  if(IsKeyPressed(KEY_TAB))
  {
    v->loginfield = v->loginfield == 0 ? 1 : 0;
  }
  if(IsKeyPressed(KEY_ENTER))
  {
    if(v->loginfield == 0)
    {
      v->loginfield = 1;
    }
    else
    {
      v->loginpending = TRUE;
      snprintf(v->loginstatus, sizeof(v->loginstatus), "Inloggen...");
    }
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->quit = TRUE;
  }
}

static void APP_DRAWLOGIN(APP *v)
{
  int width = GetScreenWidth();
  int height = GetScreenHeight();
  int panelx = width / 2 - 260;

  ClearBackground((Color){14, 18, 38, 255});

  const char *title = "SUBWORLDS";
  DrawText(title, width / 2 - MeasureText(title, 42) / 2, 70, 42, RAYWHITE);
  const char *sub = "Inloggen op de Yvonta API";
  DrawText(sub, width / 2 - MeasureText(sub, 22) / 2, 126, 22, LIGHTGRAY);

  DrawText("E-mail", panelx, 222, 20, RAYWHITE);
  DrawRectangle(panelx, 250, 520, 44, v->loginfield == 0 ? (Color){52, 64, 110, 255} : (Color){34, 42, 78, 255});
  char emailline[160];
  snprintf(emailline, sizeof(emailline), "%s%s", v->loginemail, v->loginfield == 0 ? "_" : "");
  DrawText(emailline, panelx + 12, 262, 20, RAYWHITE);

  DrawText("Wachtwoord", panelx, 302, 20, RAYWHITE);
  DrawRectangle(panelx, 330, 520, 44, v->loginfield == 1 ? (Color){52, 64, 110, 255} : (Color){34, 42, 78, 255});
  char stars[160];
  size_t passwordlen = strlen(v->loginpassword);
  if(passwordlen >= sizeof(stars))
  {
    passwordlen = sizeof(stars) - 1;
  }
  memset(stars, '*', passwordlen);
  stars[passwordlen] = '\0';
  if(v->loginfield == 1)
  {
    size_t len = strlen(stars);
    if(len < sizeof(stars) - 1)
    {
      stars[len] = '_';
      stars[len + 1] = '\0';
    }
  }
  DrawText(stars, panelx + 12, 342, 20, RAYWHITE);

  DrawRectangle(panelx, 410, 520, 46, GOLD);
  const char *button = "Inloggen";
  DrawText(button, width / 2 - MeasureText(button, 22) / 2, 422, 22, BLACK);

  if(v->loginstatus[0])
  {
    DrawText(v->loginstatus, width / 2 - MeasureText(v->loginstatus, 17) / 2, 486, 17, GOLD);
  }
  const char *hint = "Tab wisselt veld - Enter logt in - Esc sluit";
  DrawText(hint, width / 2 - MeasureText(hint, 16) / 2, height - 64, 16, GRAY);
  const char *hint2 = "Gebruik je gewone gebruikersaccount; een maintaineraccount kan geen userid krijgen.";
  DrawText(hint2, width / 2 - MeasureText(hint2, 16) / 2, height - 38, 16, GRAY);
}

/* ---- the Upworld scene ---------------------------------- */

static void APP_UPDATEUPWORLD(APP *v, float dt)
{
  Vector2 delta = GetMouseDelta();
  v->upworldyaw += delta.x * 0.003f + dt * 0.05f;

  if(IsKeyPressed(KEY_ENTER))
  {
    APP_ENTERWORLD(v);
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->quit = TRUE;
  }
}

static void APP_DRAWUPWORLD(APP *v)
{
  Vector3 self = {0.0f, 0.0f, 3.0f};
  Camera3D camera = {0};
  camera.position = (Vector3){self.x + sinf(v->upworldyaw) * 6.5f, 2.4f, self.z + cosf(v->upworldyaw) * 6.5f};
  camera.target = (Vector3){self.x, 1.2f, self.z};
  camera.up = (Vector3){0.0f, 1.0f, 0.0f};
  camera.fovy = 55.0f;
  camera.projection = CAMERA_PERSPECTIVE;

  ClearBackground((Color){14, 18, 38, 255});
  BeginMode3D(camera);

  DrawPlane((Vector3){0.0f, 0.0f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){24, 30, 58, 255});

  /* the player's own capsule, waiting with him */
  DrawCapsule((Vector3){self.x, self.y + 0.25f, self.z}, (Vector3){self.x, self.y + 1.45f, self.z},
              0.35f, 8, 4, SKYBLUE);

  /* the one floating choice of step 1: a lit doorway for the
     family home, with its world number from the config */
  DrawCube((Vector3){-1.4f, 1.6f, -3.0f}, 0.3f, 3.2f, 0.3f, GOLD);
  DrawCube((Vector3){1.4f, 1.6f, -3.0f}, 0.3f, 3.2f, 0.3f, GOLD);
  DrawCube((Vector3){0.0f, 3.3f, -3.0f}, 3.1f, 0.3f, 0.3f, GOLD);
  DrawCube((Vector3){0.0f, 1.5f, -3.0f}, 2.5f, 3.0f, 0.05f, (Color){70, 110, 190, 255});
  DrawSphere((Vector3){0.0f, 4.3f, -3.0f}, 0.35f, GOLD);

  /* quiet far-off spheres: worlds not yet reachable */
  DrawSphere((Vector3){-14.0f, 5.0f, -18.0f}, 1.2f, (Color){90, 100, 150, 255});
  DrawSphere((Vector3){16.0f, 7.0f, -22.0f}, 1.8f, (Color){70, 85, 130, 255});
  DrawSphere((Vector3){8.0f, 3.5f, -30.0f}, 0.9f, (Color){110, 120, 170, 255});

  EndMode3D();

  /* the choice's name floats over the doorway - only
     while the doorway is in front of the camera; behind
     it the projection folds back onto the screen and
     the label would show mirrored (step 5.2) */
  char label[128];
  Vector3 doorlabel = {0.0f, 5.2f, -3.0f};
  snprintf(label, sizeof(label), "Familiehuis - wereld %lld", v->config->worldid);
  if(COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                          camera.target.x, camera.target.y, camera.target.z,
                          doorlabel.x, doorlabel.y, doorlabel.z))
  {
    Vector2 labelpos = GetWorldToScreen(doorlabel, camera);
    DrawText(label, (int)labelpos.x - MeasureText(label, 24) / 2, (int)labelpos.y, 24, RAYWHITE);
  }

  const char *title = "UPWORLD";
  DrawText(title, GetScreenWidth() / 2 - MeasureText(title, 42) / 2, 28, 42, RAYWHITE);
  const char *line1 = "Dit is de Upworld: jouw eigen lokale menu in 3D. Geen netwerk, geen andere mensen -";
  const char *line2 = "alleen jij, je eigen capsule, en de werelden onder je.";
  DrawText(line1, GetScreenWidth() / 2 - MeasureText(line1, 20) / 2, 84, 20, LIGHTGRAY);
  DrawText(line2, GetScreenWidth() / 2 - MeasureText(line2, 20) / 2, 108, 20, LIGHTGRAY);

  const char *enter = "Enter - ga het familiehuis binnen";
  DrawText(enter, GetScreenWidth() / 2 - MeasureText(enter, 22) / 2, GetScreenHeight() - 64, 22, GOLD);
  const char *esc = "Esc - sluiten";
  DrawText(esc, GetScreenWidth() / 2 - MeasureText(esc, 16) / 2, GetScreenHeight() - 34, 16, GRAY);

  if(v->status[0])
  {
    DrawText(v->status, GetScreenWidth() / 2 - MeasureText(v->status, 18) / 2, GetScreenHeight() - 100, 18, GOLD);
  }
}

/* ---- the world scene ------------------------------------ */

static void APP_UPDATEWORLDINPUT(APP *v, float dt)
{
  Vector2 delta = GetMouseDelta();
  v->heading += delta.x * 0.0025f;
  v->pitch -= delta.y * 0.0025f;
  if(v->pitch > 1.2f) v->pitch = 1.2f;
  if(v->pitch < -1.2f) v->pitch = -1.2f;

  /* Push-to-talk: hold V to stream the microphone as PCM;
     release sends the tail and one ENDSTREAM, which is
     what ends the utterance for Axon's STT. */
  if(IsKeyDown(KEY_V))
  {
    APP_STARTTALK(v);
    if(v->talking)
    {
      APP_SENDCAPTURED(v, TRUE);
    }
  }
  else if(v->talking)
  {
    APP_STOPTALK(v, TRUE);
  }

  /* Step 4: E uses the nearest smart block - the front
     door toggles on it, next to opening on approach. */
  if(v->scripts && IsKeyPressed(KEY_E))
  {
    SMARTSCRIPTS_USE(v->scripts, v->px, v->py, v->pz);
  }

  v->inputx = 0;
  v->inputz = 0;
  if(IsKeyDown(KEY_W)) v->inputz += 1;
  if(IsKeyDown(KEY_S)) v->inputz -= 1;
  if(IsKeyDown(KEY_D)) v->inputx += 1;
  if(IsKeyDown(KEY_A)) v->inputx -= 1;

  BOOL moving = (v->inputx != 0 || v->inputz != 0);
  v->inputstate = !moving ? BUSPACKAGESTATE_IDLE
                  : IsKeyDown(KEY_LEFT_SHIFT) ? BUSPACKAGESTATE_RUN : BUSPACKAGESTATE_WALK;

  /* local prediction with Axon's own integration shape
     (reality.c): the intent is normalised, the heading turns
     it into a direction, walk 1.6 m/s and run 4.5 m/s */
  if(v->welcomed && v->canmove && moving)
  {
    float inputx = (float)v->inputx;
    float inputz = (float)v->inputz;
    float magnitude = sqrtf(inputx * inputx + inputz * inputz);
    if(magnitude > 1.0f)
    {
      inputx /= magnitude;
      inputz /= magnitude;
      magnitude = 1.0f;
    }
    float maxspeed = (v->inputstate == BUSPACKAGESTATE_RUN) ? 4.5f : 1.6f;
    float forwardx = sinf(v->heading);
    float forwardz = -cosf(v->heading);
    float rightx = cosf(v->heading);
    float rightz = sinf(v->heading);
    float dirx = rightx * inputx + forwardx * inputz;
    float dirz = rightz * inputx + forwardz * inputz;
    v->px += dirx * magnitude * maxspeed * dt;
    v->pz += dirz * magnitude * maxspeed * dt;
  }

  /* movement intent goes out on Axon's tick, not per frame */
  if(v->welcomed && v->canmove && v->client)
  {
    v->sendtimer += dt;
    float interval = 1.0f / (float)(v->tickrate > 0 ? v->tickrate : 10);
    if(v->sendtimer >= interval)
    {
      v->sendtimer = 0;
      WEBSOCKETCLIENT_SENDMOVEMENT(v->client, (float)v->inputx, (float)v->inputz,
                                   v->heading, v->inputstate);
    }
  }
}

static void APP_UPDATEWORLDCHAT(APP *v)
{
  int key = GetCharPressed();
  while(key > 0)
  {
    size_t len = strlen(v->chatinput);
    if(key >= 32 && key < 127 && len < sizeof(v->chatinput) - 1)
    {
      v->chatinput[len] = (char)key;
      v->chatinput[len + 1] = '\0';
    }
    key = GetCharPressed();
  }
  if(IsKeyPressed(KEY_BACKSPACE))
  {
    size_t len = strlen(v->chatinput);
    if(len > 0)
    {
      v->chatinput[len - 1] = '\0';
    }
  }
  if(IsKeyPressed(KEY_ENTER))
  {
    if(v->chatinput[0] && v->client && v->canspeak)
    {
      char line[256];
      char fallback[64];
      snprintf(line, sizeof(line), "%s", v->chatinput);
      WEBSOCKETCLIENT_SENDCHAT(v->client, line);
      APP_ADDCHATLINE(v, APP_PEERNAME(v, v->participant, fallback, (int)sizeof(fallback)), v->chatinput);
    }
    v->chatinput[0] = '\0';
    v->chatopen = FALSE;
  }
  if(IsKeyPressed(KEY_ESCAPE))
  {
    v->chatinput[0] = '\0';
    v->chatopen = FALSE;
  }
}

static void APP_DRAWHOME(void)
{
  /* step 1's family home: a hardcoded outline of wall boxes
     around (0, -8) - floor slab, three walls, and a front
     wall with a door gap and a lintel. Real maps arrive
     through the API in a later step; this only gives the
     first world a shape to stand in. */
  Color wall = (Color){196, 178, 150, 255};
  Color roof = (Color){140, 70, 50, 255};

  DrawCube((Vector3){0.0f, -0.05f, -8.0f}, 11.0f, 0.1f, 9.0f, (Color){150, 138, 120, 255});
  /* back wall (z = -12.5) and side walls */
  DrawCube((Vector3){0.0f, 1.5f, -12.5f}, 11.0f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){-5.5f, 1.5f, -8.0f}, 0.3f, 3.0f, 9.0f, wall);
  DrawCube((Vector3){5.5f, 1.5f, -8.0f}, 0.3f, 3.0f, 9.0f, wall);
  /* front wall (z = -3.5) with a door gap between x -0.6..0.6 */
  DrawCube((Vector3){-3.05f, 1.5f, -3.5f}, 4.9f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){3.05f, 1.5f, -3.5f}, 4.9f, 3.0f, 0.3f, wall);
  DrawCube((Vector3){0.0f, 2.6f, -3.5f}, 1.2f, 0.8f, 0.3f, wall);
  /* a flat roof slab, slightly overhanging */
  DrawCube((Vector3){0.0f, 3.25f, -8.0f}, 12.0f, 0.25f, 10.0f, roof);

  /* two low-poly trees on the lawn */
  DrawCube((Vector3){-9.0f, 1.0f, -2.0f}, 0.4f, 2.0f, 0.4f, BROWN);
  DrawSphere((Vector3){-9.0f, 3.0f, -2.0f}, 1.4f, DARKGREEN);
  DrawCube((Vector3){10.0f, 1.0f, -14.0f}, 0.4f, 2.0f, 0.4f, BROWN);
  DrawSphere((Vector3){10.0f, 3.2f, -14.0f}, 1.6f, DARKGREEN);
}

/* Step 3: the world as data. Every block of the API map
   is drawn at its map position plus the offset its script
   drives (the front door slides on its offset); colour is
   the block's current colour, which a script may have
   changed. Labels are drawn with the name labels after
   EndMode3D, in APP_DRAWWORLD.
   Step 5: each block draws through its own Model (built
   in APP_BUILDMODELS), with the block's rotation around
   its centre, its named texture as the material's
   diffuse map and its named material's shader; the
   block's colour tints the material, exactly the way
   DrawModel's tint works - set as the diffuse colour,
   then DrawMesh under the block's transform. Glass and
   water draw with their own alpha (about 0.35 and 0.8),
   whatever the map's colour alpha says. A block whose
   model could not be built falls back to the plain
   DrawCube/DrawSphere of steps 1-4; a mesh without a
   model draws nothing. */
static void APP_DRAWMAP(APP *v)
{
  if(v->gfxready)
  {
    float time = (float)GetTime();
    if(v->gfxwatertime >= 0)
    {
      SetShaderValue(v->gfxwater, v->gfxwatertime, &time, SHADER_UNIFORM_FLOAT);
    }
    if(v->gfxmetalcamera >= 0)
    {
      float camera[3] = {v->px, v->py + 1.62f, v->pz};
      SetShaderValue(v->gfxmetal, v->gfxmetalcamera, camera, SHADER_UNIFORM_VEC3);
    }
  }

  for(int i = 0; i < v->map->count; i++)
  {
    WORLDMAPBLOCK *block = &v->map->blocks[i];
    if(!block->used)
    {
      continue;
    }
    Vector3 position = (Vector3){block->px + block->offx, block->py + block->offy, block->pz + block->offz};
    Color colour = (Color){(unsigned char)block->r, (unsigned char)block->g,
                           (unsigned char)block->b, (unsigned char)block->a};
    if(block->material == WORLDMAPMATERIAL_GLASS)
    {
      colour.a = 89; /* about 0.35, the glass look */
    }
    else if(block->material == WORLDMAPMATERIAL_WATER && colour.a > 204)
    {
      colour.a = 204; /* about 0.8, the water look */
    }

    if(v->blockmodels && i < v->blockmodelcount && v->blockmodelused && v->blockmodelused[i])
    {
      Model *model = &v->blockmodels[i];
      Matrix transform = MatrixMultiply(
        MatrixTranslate(position.x, position.y, position.z),
        MatrixRotateXYZ((Vector3){block->rotx * DEG2RAD, block->roty * DEG2RAD, block->rotz * DEG2RAD}));
      for(int j = 0; j < model->meshCount; j++)
      {
        Material *material = &model->materials[model->meshMaterial[j]];
        material->maps[MATERIAL_MAP_DIFFUSE].color = colour;
        DrawMesh(model->meshes[j], *material, transform);
      }
      continue;
    }

    if(block->type == WORLDMAPTYPE_SPHERE)
    {
      DrawSphere(position, block->sx, colour);
    }
    else if(block->type == WORLDMAPTYPE_BOX)
    {
      DrawCube(position, block->sx, block->sy, block->sz, colour);
    }
  }
}

/* The DrawGrid(80, 1.0f) grid at a chosen height.
   raylib's own DrawGrid is nailed to y=0 - it takes no
   centre or height - so the lowered ground of step 5.4
   draws the same lines by hand: one line per metre
   over the same 80x80 field, the same greys (the
   centre lines at 0.5, the rest at 0.75). */
static void APP_DRAWGRIDAT(float y)
{
  for(int i = -40; i <= 40; i++)
  {
    Color colour = (i == 0) ? (Color){128, 128, 128, 255} : (Color){191, 191, 191, 255};
    DrawLine3D((Vector3){(float)i, y, -40.0f}, (Vector3){(float)i, y, 40.0f}, colour);
    DrawLine3D((Vector3){-40.0f, y, (float)i}, (Vector3){40.0f, y, (float)i}, colour);
  }
}

static void APP_DRAWWORLD(APP *v)
{
  float cosheading = cosf(v->pitch);
  Vector3 forward = {sinf(v->heading) * cosheading, sinf(v->pitch), -cosf(v->heading) * cosheading};
  Camera3D camera = {0};
  camera.position = (Vector3){v->px, v->py + 1.62f, v->pz};
  camera.target = (Vector3){v->px + forward.x, v->py + 1.62f + forward.y, v->pz + forward.z};
  camera.up = (Vector3){0.0f, 1.0f, 0.0f};
  camera.fovy = 65.0f;
  camera.projection = CAMERA_PERSPECTIVE;

  ClearBackground(SKYBLUE);
  BeginMode3D(camera);

  /* While a map is loaded the built-in ground drops
     5 cm: a map's own ground ends at y=0 (the New York
     ground box, the family home's floor slab), and two
     opaque surfaces at exactly one height fight for
     the depth buffer - the floor flickers while you
     walk (z-fighting, step 5.4). At -0.05 the map's
     ground wins cleanly, and a map with no full ground
     of its own (the family home, whose garden has no
     ground block) keeps this plane as its lawn, 5 cm
     lower and visually unchanged. With no map loaded
     the built-in home keeps plane and grid at y=0,
     exactly as before. */
  if(v->map)
  {
    DrawPlane((Vector3){0.0f, -0.05f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){110, 170, 90, 255});
    APP_DRAWGRIDAT(-0.05f);
  }
  else
  {
    DrawPlane((Vector3){0.0f, 0.0f, 0.0f}, (Vector2){80.0f, 80.0f}, (Color){110, 170, 90, 255});
    DrawGrid(80, 1.0f);
  }
  if(v->map)
  {
    APP_DRAWMAP(v);
  }
  else
  {
    APP_DRAWHOME();
  }

  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    APPPEER *peer = &v->peers[i];
    if(!peer->used || peer->participant == v->participant)
    {
      continue;
    }
    Color color = GRAY;
    if(strcmp(peer->type, "clone") == 0)
    {
      color = GOLD;
    }
    else if(strcmp(peer->type, "user") == 0)
    {
      color = SKYBLUE;
    }
    DrawCapsule((Vector3){peer->px, peer->py + 0.25f, peer->pz},
                (Vector3){peer->px, peer->py + 1.45f, peer->pz},
                0.35f, 8, 4, color);
  }

  EndMode3D();

  /* name labels over the capsules - skipped while the
     peer is behind the camera, where the projection
     would fold the label back onto the screen (5.2) */
  for(int i = 0; i < APP_MAXPEERS; i++)
  {
    APPPEER *peer = &v->peers[i];
    char fallback[64];
    if(!peer->used || peer->participant == v->participant)
    {
      continue;
    }
    Vector3 anchor = {peer->px, peer->py + 2.05f, peer->pz};
    if(!COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                             camera.target.x, camera.target.y, camera.target.z,
                             anchor.x, anchor.y, anchor.z))
    {
      continue;
    }
    const char *name = APP_PEERNAME(v, peer->participant, fallback, (int)sizeof(fallback));
    Vector2 pos = GetWorldToScreen(anchor, camera);
    DrawText(name, (int)pos.x - MeasureText(name, 18) / 2, (int)pos.y, 18,
             peer->speaking ? GOLD : RAYWHITE);
  }

  /* block labels (step 3/4): a clock's ticking time, a
     door's name - whatever the map or the block's script
     last set, floating over the block. A block behind
     the camera gets no label: GetWorldToScreen folds
     its position back onto the screen, so its label
     used to show up mirrored in front (step 5.2, found
     live by Dirk) */
  if(v->map)
  {
    for(int i = 0; i < v->map->count; i++)
    {
      WORLDMAPBLOCK *block = &v->map->blocks[i];
      if(!block->used || !block->haslabel || !block->label[0])
      {
        continue;
      }
      Vector3 top = (Vector3){block->px + block->offx,
                              block->py + block->offy + block->sy / 2.0f + 0.35f,
                              block->pz + block->offz};
      if(!COMMONS_POINTINFRONT(camera.position.x, camera.position.y, camera.position.z,
                               camera.target.x, camera.target.y, camera.target.z,
                               top.x, top.y, top.z))
      {
        continue;
      }
      Vector2 pos = GetWorldToScreen(top, camera);
      DrawText(block->label, (int)pos.x - MeasureText(block->label, 18) / 2, (int)pos.y, 18, RAYWHITE);
    }
  }

  /* status line, top-left */
  if(!v->welcomed)
  {
    DrawText(v->status, 16, 14, 20, MAROON);
  }
  else
  {
    char line[320];
    snprintf(line, sizeof(line), "Wereld %lld - %s (deelnemer %u)%s%s",
             v->worldid, v->name, v->participant,
             v->canspeak ? "" : " - je mag hier niet spreken",
             v->canmove ? "" : " - je mag hier niet bewegen");
    DrawText(line, 16, 14, 20, DARKGRAY);
  }

  /* step 1.1 debug line: frame rate, what the network
     service cost this frame and at its worst, what Axon
     sent in the last full second, and how often the
     connection has dropped since entering. Step 3 adds
     where the map came from; step 4 adds a paused script
     and its reason, when one tripped its budget. */
  {
    char debug[1024];
    char paused[300] = "";
    if(v->scripts && v->scripts->pausedcount > 0)
    {
      snprintf(paused, sizeof(paused), " - script gepauzeerd: %.240s", v->scripts->lasterror);
    }
    snprintf(debug, sizeof(debug),
             "FPS %d - service %.1f ms (max %.1f ms) - pakketten/s: controle %d, beweging %d, chat %d, pcm %d, overig %d - verbinding verbroken: %dx - %.200s%s",
             GetFPS(), v->servicelastms, v->servicemaxms,
             v->showncontrol, v->shownmovement, v->shownchat, v->shownpcm, v->shownother,
             v->disconnects, v->mapstatus, paused);
    DrawText(debug, 16, 42, 16, DARKGRAY);
    if(v->client && !WEBSOCKETCLIENT_ISCONNECTED(v->client))
    {
      DrawText("Verbinding met Axon verbroken.", 16, 66, 18, MAROON);
    }
  }

  /* chat lines, bottom-left, newest at the bottom */
  int basey = GetScreenHeight() - 120;
  DrawRectangle(8, basey - 8, 620, v->chatlinecount * 22 + 16, Fade(BLACK, 0.45f));
  for(int i = 0; i < v->chatlinecount; i++)
  {
    DrawText(v->chatlines[i], 16, basey + i * 22, 18, RAYWHITE);
  }

  if(v->talking)
  {
    DrawRectangle(GetScreenWidth() - 316, GetScreenHeight() - 68, 300, 30, Fade(MAROON, 0.75f));
    DrawText("JE SPREEKT - V ingedrukt", GetScreenWidth() - 300, GetScreenHeight() - 62, 18, RAYWHITE);
  }
  else if(v->welcomed && !v->audiostarted)
  {
    DrawText("Geen audioapparaat gevonden - praten kan niet, chatten wel.",
             GetScreenWidth() - 560, GetScreenHeight() - 62, 16, MAROON);
  }

  if(v->chatopen)
  {
    char line[300];
    snprintf(line, sizeof(line), "> %s_", v->chatinput);
    DrawText(line, 16, GetScreenHeight() - 34, 20, GOLD);
  }
  else
  {
    DrawText("WASD bewegen - muis kijken - Shift rennen - V praten (houden) - E gebruiken - T chatten - Esc terug",
             16, GetScreenHeight() - 30, 16, DARKGRAY);
  }
}

void APP_RUN(APP *v)
{
  InitWindow(1280, 720, "Yvonta Subworlds");
  SetExitKey(0);
  SetTargetFPS(60);

  while(!v->quit && !WindowShouldClose())
  {
    float dt = GetFrameTime();
    if(dt > 0.1f)
    {
      dt = 0.1f;
    }

    if(v->scene == APP_SCENEWORLD && v->client)
    {
      /* Step 1.1 diagnostics: time the service call, watch
         for connection drops, and roll the per-second
         package counts, so the debug line in the world
         scene measures the network path instead of the
         player having to describe a stutter. */
      double servicestart = GetTime();
      /* Timeout -1, not 0: with 0 a single lws_service call
         blocked for many seconds at a time on Dirk's system
         (max 24,985 ms measured in step 1.1, window hung);
         -1 lets the event loop use its own next-event
         timeout and returns promptly. Found and proven live
         by Dirk on 2026-12-24. */
      WEBSOCKETCLIENT_SERVICE(v->client, -1);
      v->servicelastms = (GetTime() - servicestart) * 1000.0;
      if(v->servicelastms > v->servicemaxms)
      {
        v->servicemaxms = v->servicelastms;
      }
      if(v->servicelastms > 250.0)
      {
        /* Step 1.2: a single service call once blocked the
           frame loop for ~25 seconds at ~2 packages/s with
           no disconnect, so the total alone names nothing.
           When a call crosses 250 ms, log where its time
           went - the client's own callback counters since
           the previous take: our receive dispatch, our send
           path, or neither (libwebsockets waiting itself). */
        WEBSOCKETCLIENTSTATS stats;
        WEBSOCKETCLIENT_TAKESTATS(v->client, &stats);
        E("trage service: %.1f ms - ontvangst %d oproepen, %lld bytes, %.1f ms - verzenden %d oproepen, %.1f ms - verbinding %d geopend, %d gesloten, %d fouten",
          v->servicelastms,
          stats.receivecalls, stats.receivebytes, stats.receivems,
          stats.writablecalls, stats.writablems,
          stats.established, stats.closed, stats.connerrors);
      }

      BOOL connected = WEBSOCKETCLIENT_ISCONNECTED(v->client) ? TRUE : FALSE;
      if(v->wasconnected && !connected)
      {
        v->disconnects++;
      }
      v->wasconnected = connected;

      v->countwindow += dt;
      if(v->countwindow >= 1.0)
      {
        v->showncontrol = v->countcontrol;
        v->shownmovement = v->countmovement;
        v->shownchat = v->countchat;
        v->shownpcm = v->countpcm;
        v->shownother = v->countother;
        v->countcontrol = 0;
        v->countmovement = 0;
        v->countchat = 0;
        v->countpcm = 0;
        v->countother = 0;
        v->countwindow = 0;
      }
    }

    /* The landed world's map, when the prefetch guessed
       wrong: WELCOME only set the flag (inside the receive
       callback, where a blocking HTTP call does not
       belong); the refetch itself runs here, once, outside
       WEBSOCKETCLIENT_SERVICE and before anything draws. */
    if(v->scene == APP_SCENEWORLD && v->maprefetchpending)
    {
      v->maprefetchpending = FALSE;
      if(v->worldid > 0 && v->worldid != v->mapworldid)
      {
        E("map: kaart was opgehaald voor wereld %lld, maar Axon zette je in wereld %lld - kaart opnieuw ophalen voor wereld %lld",
          v->mapworldid, v->worldid, v->worldid);
        APP_FETCHMAP(v, v->worldid);
      }
    }

    /* Step 4: the world's scripts tick with the world -
       the clock keeps its time and the door its slide even
       while the chat is open, so this sits outside the
       input/chat split below. */
    if(v->scene == APP_SCENEWORLD && v->scripts)
    {
      SMARTSCRIPTS_TICK(v->scripts, dt, v->px, v->py, v->pz);
    }

    if(v->scene == APP_SCENELOGIN)
    {
      APP_UPDATELOGIN(v);
    }
    else if(v->scene == APP_SCENEUPWORLD)
    {
      APP_UPDATEUPWORLD(v, dt);
    }
    else
    {
      if(v->chatopen)
      {
        APP_UPDATEWORLDCHAT(v);
      }
      else
      {
        APP_UPDATEWORLDINPUT(v, dt);
        if(IsKeyPressed(KEY_T))
        {
          APP_STOPTALK(v, TRUE);
          v->chatopen = TRUE;
        }
        else if(IsKeyPressed(KEY_ESCAPE))
        {
          APP_LEAVEWORLD(v);
        }
      }
    }

    BeginDrawing();
    if(v->scene == APP_SCENELOGIN)
    {
      APP_DRAWLOGIN(v);
    }
    else if(v->scene == APP_SCENEUPWORLD)
    {
      APP_DRAWUPWORLD(v);
    }
    else
    {
      APP_DRAWWORLD(v);
    }
    EndDrawing();

    /* The login call blocks on the API's answer, so it
       runs here - after the "Inloggen..." frame is on
       screen - instead of inside the update. */
    if(v->scene == APP_SCENELOGIN && v->loginpending)
    {
      v->loginpending = FALSE;
      APP_PERFORMLOGIN(v);
    }
  }

  /* Step 5's GL state goes down while the context is
     still alive; APP_DESTROY's calls are only a backstop. */
  APP_FREEMODELS(v);
  APP_GFXFREE(v);

  CloseWindow();
}
